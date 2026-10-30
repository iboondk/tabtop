/*
 * hci_transport_smd.c - BTstack HCI transport for Qualcomm WCNSS (pronto/riva)
 * over shared-memory-driver char devices:
 *   /dev/smd3 : HCI commands (host->ctrl) and events (ctrl->host), no H4 type byte
 *   /dev/smd2 : ACL data both directions, no H4 type byte
 * A read() may return several packets or a partial packet -> per-channel reassembly.
 * On open(), the controller is reset and the BD_ADDR is programmed with the
 * Qualcomm NVM vendor command 0xFC0B (tag 2), as mainline btqcomsmd does.
 */
#define BTSTACK_FILE__ "hci_transport_smd.c"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <termios.h>
#include <unistd.h>

#include "btstack_config.h"
#include "btstack_debug.h"
#include "btstack_run_loop.h"
#include "btstack_util.h"
#include "hci.h"
#include "hci_transport.h"
#include "hci_transport_smd.h"

#define SMD_CMD_DEV "/dev/smd3"
#define SMD_ACL_DEV "/dev/smd2"

typedef struct {
    int fd;
    uint8_t type;           // HCI_EVENT_PACKET or HCI_ACL_DATA_PACKET
    btstack_data_source_t ds;
    uint8_t buf[HCI_INCOMING_PRE_BUFFER_SIZE + 4096 + HCI_INCOMING_PACKET_BUFFER_SIZE];
    int len;                // bytes in buf after pre-buffer
} smd_chan_t;

static smd_chan_t chan_cmd = { .fd = -1, .type = HCI_EVENT_PACKET };
static smd_chan_t chan_acl = { .fd = -1, .type = HCI_ACL_DATA_PACKET };
static void (*packet_handler)(uint8_t packet_type, uint8_t *packet, uint16_t size);
static bd_addr_t smd_bd_addr;
static int smd_bd_addr_set;

void hci_transport_smd_set_bd_addr(const bd_addr_t addr){
    memcpy(smd_bd_addr, addr, 6);
    smd_bd_addr_set = 1;
}

static int open_raw(const char *dev){
    // smd_tty: open blocks/EAGAINs until the WCNSS side has (re)opened the channel,
    // e.g. right after a previous user closed it -> blocking open with retries.
    int fd = -1;
    for (int tries = 0; tries < 20 && fd < 0; tries++){
        fd = open(dev, O_RDWR | O_NOCTTY | O_CLOEXEC);
        if (fd < 0){ log_error("open %s: %s (try %d)", dev, strerror(errno), tries); usleep(500000); }
    }
    if (fd < 0) { printf("smd: cannot open %s: %s\n", dev, strerror(errno)); return -1; }
    fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) | O_NONBLOCK);
    struct termios t;
    if (tcgetattr(fd, &t) == 0){ cfmakeraw(&t); tcsetattr(fd, TCSANOW, &t); }
    tcflush(fd, TCIOFLUSH);
    return fd;
}

static int write_all(int fd, const uint8_t *p, int n){
    while (n > 0){
        int w = write(fd, p, n);
        if (w < 0){
            if (errno == EAGAIN || errno == EINTR){
                struct pollfd pfd = { fd, POLLOUT, 0 };
                poll(&pfd, 1, 100);
                continue;
            }
            log_error("smd write: %s", strerror(errno));
            return -1;
        }
        p += w; n -= w;
    }
    return 0;
}

// synchronous command for pre-init: send cmd, wait for command complete with matching opcode
static int sync_cmd(const uint8_t *cmd, int len, int timeout_ms){
    uint16_t opcode = little_endian_read_16(cmd, 0);
    if (write_all(chan_cmd.fd, cmd, len) < 0) return -1;
    uint8_t b[512]; int have = 0;
    while (1){
        struct pollfd pfd = { chan_cmd.fd, POLLIN, 0 };
        if (poll(&pfd, 1, timeout_ms) <= 0) return -1;
        int r = read(chan_cmd.fd, b + have, sizeof(b) - have);
        if (r <= 0) continue;
        have += r;
        while (have >= 2 && have >= 2 + b[1]){
            int plen = 2 + b[1];
            int ok = (b[0] == HCI_EVENT_COMMAND_COMPLETE && plen >= 6 && little_endian_read_16(b, 3) == opcode) ? b[5] : -1;
            if (b[0] == HCI_EVENT_COMMAND_STATUS && plen >= 6 && little_endian_read_16(b, 4) == opcode) ok = b[2];
            // WCNSS acks NVM vendor cmds (0xFC0B) with a vendor event echoing the payload (+ CC opcode 0)
            if (b[0] == 0xff && (opcode >> 8) == 0xfc && plen >= 3 && b[2] == (opcode & 0xff)) ok = 0;
            memmove(b, b + plen, have - plen); have -= plen;
            if (ok >= 0) return ok;
        }
    }
}

static void deliver(smd_chan_t *c){
    uint8_t *p = c->buf + HCI_INCOMING_PRE_BUFFER_SIZE;
    while (1){
        int need;
        if (c->type == HCI_EVENT_PACKET){
            if (c->len < 2) return;
            need = 2 + p[1];
        } else {
            if (c->len < 4) return;
            need = 4 + little_endian_read_16(p, 2);
        }
        if (need > HCI_INCOMING_PACKET_BUFFER_SIZE){
            log_error("smd: oversized packet type %u len %d, dropping buffer", c->type, need);
            c->len = 0; return;
        }
        if (c->len < need) return;
        packet_handler(c->type, p, need);
        // packet_handler may write into pre-buffer area only; remaining data follows packet
        memmove(p, p + need, c->len - need);
        c->len -= need;
    }
}

static void smd_process(btstack_data_source_t *ds, btstack_data_source_callback_type_t type){
    if (type != DATA_SOURCE_CALLBACK_READ) return;
    smd_chan_t *c = (ds == &chan_cmd.ds) ? &chan_cmd : &chan_acl;
    uint8_t *p = c->buf + HCI_INCOMING_PRE_BUFFER_SIZE;
    int space = (int)sizeof(c->buf) - HCI_INCOMING_PRE_BUFFER_SIZE - c->len;
    int r = read(c->fd, p + c->len, space);
    if (r <= 0){
        if (r < 0 && (errno == EAGAIN || errno == EINTR)) return;
        log_error("smd read %d: %s", r, strerror(errno));
        return;
    }
    c->len += r;
    deliver(c);
}

static void smd_init(const void *config){ UNUSED(config); }

static int smd_open(void){
    chan_cmd.fd = open_raw(SMD_CMD_DEV);
    chan_acl.fd = open_raw(SMD_ACL_DEV);
    if (chan_cmd.fd < 0 || chan_acl.fd < 0) return -1;
    chan_cmd.len = chan_acl.len = 0;
    // drain stale data
    uint8_t junk[512];
    while (read(chan_cmd.fd, junk, sizeof junk) > 0);
    while (read(chan_acl.fd, junk, sizeof junk) > 0);
    static const uint8_t reset[] = { 0x03, 0x0c, 0x00 };
    int st = sync_cmd(reset, sizeof reset, 3000);
    printf("smd: HCI_Reset status %d\n", st);
    if (smd_bd_addr_set){
        uint8_t nv[12] = { 0x0b, 0xfc, 0x09, 0x01, 0x02, 0x06 };
        reverse_bd_addr(smd_bd_addr, &nv[6]);
        st = sync_cmd(nv, sizeof nv, 2000);
        printf("smd: set BD_ADDR %s status %d\n", bd_addr_to_str(smd_bd_addr), st);
    }
    // drain vendor events
    struct pollfd pfd = { chan_cmd.fd, POLLIN, 0 };
    while (poll(&pfd, 1, 100) > 0 && read(chan_cmd.fd, junk, sizeof junk) > 0);

    btstack_run_loop_set_data_source_fd(&chan_cmd.ds, chan_cmd.fd);
    btstack_run_loop_set_data_source_handler(&chan_cmd.ds, &smd_process);
    btstack_run_loop_add_data_source(&chan_cmd.ds);
    btstack_run_loop_enable_data_source_callbacks(&chan_cmd.ds, DATA_SOURCE_CALLBACK_READ);
    btstack_run_loop_set_data_source_fd(&chan_acl.ds, chan_acl.fd);
    btstack_run_loop_set_data_source_handler(&chan_acl.ds, &smd_process);
    btstack_run_loop_add_data_source(&chan_acl.ds);
    btstack_run_loop_enable_data_source_callbacks(&chan_acl.ds, DATA_SOURCE_CALLBACK_READ);
    return 0;
}

static int smd_close(void){
    if (chan_cmd.fd >= 0){ btstack_run_loop_remove_data_source(&chan_cmd.ds); close(chan_cmd.fd); chan_cmd.fd = -1; }
    if (chan_acl.fd >= 0){ btstack_run_loop_remove_data_source(&chan_acl.ds); close(chan_acl.fd); chan_acl.fd = -1; }
    return 0;
}

static void smd_register_packet_handler(void (*handler)(uint8_t, uint8_t *, uint16_t)){
    packet_handler = handler;
}



static int smd_send_packet(uint8_t packet_type, uint8_t *packet, int size){
    switch (packet_type){
        case HCI_COMMAND_DATA_PACKET: return write_all(chan_cmd.fd, packet, size);
        case HCI_ACL_DATA_PACKET:     return write_all(chan_acl.fd, packet, size);
        default: log_error("smd: unsupported packet type %u", packet_type); return -1;
    }
}

static const hci_transport_t hci_transport_smd = {
    .name = "WCNSS-SMD",
    .init = &smd_init,
    .open = &smd_open,
    .close = &smd_close,
    .register_packet_handler = &smd_register_packet_handler,
    .send_packet = &smd_send_packet,
};

const hci_transport_t * hci_transport_smd_instance(void){ return &hci_transport_smd; }
