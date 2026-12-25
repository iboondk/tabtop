/*
 * btd - minimal Bluetooth daemon for Lenovo YT3-X50M (WCN3620 over SMD) using BTstack.
 *
 * Control socket (unix stream): <datadir>/btd.sock, one text command per connection:
 *   status | scan [secs] | list | pair <addr> [pin] | connect <addr> [hid|audio]
 *   disconnect <addr> | remove <addr> | power on|off | discoverable on|off | name <str>
 * Replies are text lines; async commands end with "ok ..." or "error ...".
 *
 * HID: reports are handed to the kernel via /dev/uhid (hid-generic does parsing).
 * Audio: A2DP source, SBC 44.1 kHz; PCM S16LE stereo 44100 is read from <datadir>/a2dp.fifo.
 */
#define BTSTACK_FILE__ "btd.c"

#include <errno.h>
#include <fcntl.h>
#include <getopt.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>

#include "btstack_config.h"
#include "btstack.h"
#include "btstack_run_loop_posix.h"
#include "btstack_tlv_posix.h"
#include "classic/btstack_link_key_db_tlv.h"
#include "btstack_sbc_bluedroid.h"
#include "hci_dump_posix_fs.h"
#include "hci_transport_smd.h"

/* ---------- small helpers ---------- */
static char datadir[256] = "/root/bt";
static char path_buf[512];
static const char *dpath(const char *f){ snprintf(path_buf, sizeof path_buf, "%s/%s", datadir, f); return path_buf; }

static void logf_(const char *fmt, ...){
    va_list ap; va_start(ap, fmt); vprintf(fmt, ap); va_end(ap); printf("\n"); fflush(stdout);
}

/* ---------- clients ---------- */
static int scan_fd = -1, pair_fd = -1, conn_fd = -1, info_fd = -1;
static bd_addr_t info_addr;
static bd_addr_t pair_addr, conn_addr;
static btstack_timer_source_t pair_timer, conn_timer;

static void cprintf(int fd, const char *fmt, ...){
    if (fd < 0) return;
    char b[512]; va_list ap; va_start(ap, fmt); int n = vsnprintf(b, sizeof b - 1, fmt, ap); va_end(ap);
    if (n < 0) return;
    if (n > (int)sizeof b - 2) n = sizeof b - 2;
    b[n++] = '\n';
    if (write(fd, b, n) < 0) {}
}
static void cfinish(int *fd, const char *fmt, ...){
    if (*fd < 0) return;
    char b[512]; va_list ap; va_start(ap, fmt); vsnprintf(b, sizeof b, fmt, ap); va_end(ap);
    cprintf(*fd, "%s", b); close(*fd); *fd = -1;
}

/* ---------- device name cache: "ADDR COD NAME" ---------- */
#define MAX_DEVS 64
typedef struct { bd_addr_t addr; uint32_t cod; char name[64]; uint8_t psrm; uint16_t clock_offset; int seen; } dev_t_;
static dev_t_ devs[MAX_DEVS]; static int ndevs;

static dev_t_ *dev_get(const bd_addr_t a, int create){
    for (int i = 0; i < ndevs; i++) if (bd_addr_cmp(devs[i].addr, a) == 0) return &devs[i];
    if (!create || ndevs >= MAX_DEVS) return NULL;
    dev_t_ *d = &devs[ndevs++]; memset(d, 0, sizeof *d); memcpy(d->addr, a, 6); return d;
}
static void devs_save(void){
    FILE *f = fopen(dpath("devices"), "w"); if (!f) return;
    for (int i = 0; i < ndevs; i++) fprintf(f, "%s %06x %s\n", bd_addr_to_str(devs[i].addr), (unsigned)devs[i].cod, devs[i].name);
    fclose(f);
}
static void devs_load(void){
    FILE *f = fopen(dpath("devices"), "r"); if (!f) return;
    char line[256];
    while (fgets(line, sizeof line, f)){
        char a[32]; unsigned cod; int off = 0; bd_addr_t addr;
        if (sscanf(line, "%31s %x %n", a, &cod, &off) < 2) continue;
        if (!sscanf_bd_addr(a, addr)) continue;
        dev_t_ *d = dev_get(addr, 1); if (!d) break;
        d->cod = cod; line[strcspn(line, "\n")] = 0;
        btstack_strcpy(d->name, sizeof d->name, line + off);
    }
    fclose(f);
}
static const char *cod_kind(uint32_t cod){
    switch ((cod >> 8) & 0x1f){
        case 1: return "computer"; case 2: return "phone"; case 3: return "network";
        case 4: return "audio"; case 5: return "input"; case 6: return "imaging"; case 7: return "wearable";
        default: return "other";
    }
}

/* ---------- uhid (kernel 3.10 legacy ABI) ---------- */
#define UHID_LEGACY_CREATE 0
#define UHID_DESTROY_ 1
#define UHID_LEGACY_INPUT 8
struct uhid_create_req_ { uint8_t name[128]; uint8_t phys[64]; uint8_t uniq[64]; uint8_t *rd_data; uint16_t rd_size;
    uint16_t bus; uint32_t vendor; uint32_t product; uint32_t version; uint32_t country; } __attribute__((packed));
struct uhid_input_req_ { uint8_t data[4096]; uint16_t size; } __attribute__((packed));
struct uhid_event_ { uint32_t type; union { struct uhid_create_req_ create; struct uhid_input_req_ input; uint8_t pad[4380]; } u; } __attribute__((packed));

#define MAX_HID 4
typedef struct { uint16_t cid; int fd; bd_addr_t addr; btstack_data_source_t ds; } hid_dev_t;
static hid_dev_t hids[MAX_HID];
static uint8_t hid_descriptor_storage[MAX_HID * 512];

static hid_dev_t *hid_by_cid(uint16_t cid){ for (int i=0;i<MAX_HID;i++) if (hids[i].cid == cid) return &hids[i]; return NULL; }
static hid_dev_t *hid_by_addr(const bd_addr_t a){ for (int i=0;i<MAX_HID;i++) if (hids[i].cid && bd_addr_cmp(hids[i].addr, a)==0) return &hids[i]; return NULL; }

static void uhid_drain(btstack_data_source_t *ds, btstack_data_source_callback_type_t t){
    UNUSED(t); static struct uhid_event_ ev; if (read(ds->source.fd, &ev, sizeof ev) < 0) {}
}
static void spawn_hid_bridge(void){
    pid_t p = fork();
    if (p == 0){
        if (fork() == 0){
            setenv("DISPLAY", ":0", 0);
            execl(dpath("bthid-x11"), "bthid-x11", (char*)NULL);
            _exit(127);
        }
        _exit(0);
    } else if (p > 0){
        int st; waitpid(p, &st, 0);
    }
}
static void uhid_create(hid_dev_t *h){
    const uint8_t *desc = hid_descriptor_storage_get_descriptor_data(h->cid);
    uint16_t len = hid_descriptor_storage_get_descriptor_len(h->cid);
    int fd = open("/dev/uhid", O_RDWR | O_CLOEXEC | O_NONBLOCK);
    if (fd < 0){ logf_("uhid open: %s", strerror(errno)); return; }
    static struct uhid_event_ ev; memset(&ev, 0, sizeof ev);
    ev.type = UHID_LEGACY_CREATE;
    dev_t_ *d = dev_get(h->addr, 0);
    snprintf((char*)ev.u.create.name, 128, "%s", (d && d->name[0]) ? d->name : "Bluetooth HID");
    snprintf((char*)ev.u.create.uniq, 64, "%s", bd_addr_to_str(h->addr));
    snprintf((char*)ev.u.create.phys, 64, "btd-wcnss");
    ev.u.create.rd_data = (uint8_t*)desc; ev.u.create.rd_size = len;
    ev.u.create.bus = 0x05; /* BUS_BLUETOOTH */
    if (write(fd, &ev, sizeof ev) < 0){ logf_("uhid create: %s", strerror(errno)); close(fd); return; }
    h->fd = fd;
    btstack_run_loop_set_data_source_fd(&h->ds, fd);
    btstack_run_loop_set_data_source_handler(&h->ds, &uhid_drain);
    btstack_run_loop_add_data_source(&h->ds);
    btstack_run_loop_enable_data_source_callbacks(&h->ds, DATA_SOURCE_CALLBACK_READ);
    spawn_hid_bridge();
    logf_("hid: uhid device created for %s (descriptor %u bytes)", bd_addr_to_str(h->addr), len);
}
static void uhid_destroy(hid_dev_t *h){
    if (h->fd >= 0){
        btstack_run_loop_remove_data_source(&h->ds);
        static struct uhid_event_ ev; memset(&ev, 0, sizeof ev); ev.type = UHID_DESTROY_;
        if (write(h->fd, &ev, sizeof ev) < 0) {}
        close(h->fd);
    }
    h->fd = -1; h->cid = 0;
}
static void uhid_input(hid_dev_t *h, const uint8_t *r, uint16_t len){
    if (h->fd < 0 || len < 2 || r[0] != 0xa1) return;
    static struct uhid_event_ ev; memset(&ev, 0, 8);
    ev.type = UHID_LEGACY_INPUT; ev.u.input.size = len - 1; memcpy(ev.u.input.data, r + 1, len - 1);
    if (write(h->fd, &ev, sizeof ev) < 0) logf_("uhid input: %s", strerror(errno));
}

/* ---------- A2DP source ---------- */
#define SBC_STORAGE_SIZE 1030
#define AUDIO_TIMEOUT_MS 10
static uint8_t media_sbc_codec_capabilities[] = {
    (AVDTP_SBC_44100 << 4) | AVDTP_SBC_STEREO | AVDTP_SBC_JOINT_STEREO,
    0xFF, 2, 53 };
static uint8_t media_sbc_codec_configuration[4];
static const btstack_sbc_encoder_t *sbc_enc; static btstack_sbc_encoder_bluedroid_t sbc_enc_state;
static uint8_t sdp_a2dp_source_buffer[150];
static uint8_t sdp_did_buffer[100];
static struct {
    uint16_t a2dp_cid; uint8_t local_seid; int sample_rate; int channels;
    uint32_t time_sent, acc_missed, samples_ready; btstack_timer_source_t timer; int max_payload; uint32_t rtp_ts;
    uint8_t storage[SBC_STORAGE_SIZE]; uint16_t storage_count; uint8_t ready; int streaming; bd_addr_t addr;
} mt;
static int fifo_rd = -1, fifo_wr = -1;
static uint8_t pcm_carry[4]; static int pcm_carry_len;

static void produce_audio(int16_t *pcm, int frames){
    int need = frames * 2 * mt.channels, have = 0; uint8_t *p = (uint8_t*)pcm;
    if (pcm_carry_len){ memcpy(p, pcm_carry, pcm_carry_len); have = pcm_carry_len; pcm_carry_len = 0; }
    if (fifo_rd >= 0){ int r = read(fifo_rd, p + have, need - have); if (r > 0) have += r; }
    if (have < need){
        int whole = have & ~(2 * mt.channels - 1);         // keep frame alignment
        pcm_carry_len = have - whole; memcpy(pcm_carry, p + whole, pcm_carry_len);
        memset(p + whole, 0, need - whole);
    }
}
static void a2dp_send_media(void){
    int fl = sbc_enc->sbc_buffer_length(&sbc_enc_state);
    uint8_t nframes = mt.storage_count / fl;
    mt.storage[0] = nframes;
    a2dp_source_stream_send_media_payload_rtp(mt.a2dp_cid, mt.local_seid, 0, mt.rtp_ts, mt.storage, mt.storage_count + 1);
    mt.rtp_ts += nframes * sbc_enc->num_audio_frames(&sbc_enc_state);
    mt.storage_count = 0; mt.ready = 0;
}
static void a2dp_fill(void){
    unsigned spf = sbc_enc->num_audio_frames(&sbc_enc_state);
    uint16_t fl = sbc_enc->sbc_buffer_length(&sbc_enc_state);
    while (mt.samples_ready >= spf && (mt.max_payload - mt.storage_count) >= fl){
        int16_t pcm[256 * 2];
        produce_audio(pcm, spf);
        sbc_enc->encode_signed_16(&sbc_enc_state, pcm, &mt.storage[1 + mt.storage_count]);
        mt.storage_count += fl; mt.samples_ready -= spf;
    }
}
static void a2dp_timer(btstack_timer_source_t *t){
    btstack_run_loop_set_timer(t, AUDIO_TIMEOUT_MS); btstack_run_loop_add_timer(t);
    uint32_t now = btstack_run_loop_get_time_ms();
    uint32_t period = mt.time_sent ? now - mt.time_sent : AUDIO_TIMEOUT_MS;
    uint32_t n = (period * mt.sample_rate) / 1000;
    mt.acc_missed += (period * mt.sample_rate) % 1000;
    while (mt.acc_missed >= 1000){ n++; mt.acc_missed -= 1000; }
    mt.time_sent = now; mt.samples_ready += n;
    if (mt.ready) return;
    a2dp_fill();
    if ((mt.storage_count + sbc_enc->sbc_buffer_length(&sbc_enc_state)) > mt.max_payload){
        mt.ready = 1; a2dp_source_stream_endpoint_request_can_send_now(mt.a2dp_cid, mt.local_seid);
    }
}
static void a2dp_timer_stop(void){
    mt.time_sent = mt.acc_missed = mt.samples_ready = 0; mt.storage_count = 0; mt.ready = 0; mt.streaming = 0;
    btstack_run_loop_remove_timer(&mt.timer);
    unlink(dpath("a2dp.active"));
}
static void a2dp_timer_start(void){
    mt.max_payload = btstack_min(a2dp_max_media_payload_size(mt.a2dp_cid, mt.local_seid), SBC_STORAGE_SIZE);
    mt.storage_count = 0; mt.ready = 0; mt.streaming = 1;
    FILE *af = fopen(dpath("a2dp.active"), "w");
    if (af){ fprintf(af, "%d\n", mt.sample_rate ? mt.sample_rate : 44100); fclose(af); }
    btstack_run_loop_remove_timer(&mt.timer);
    btstack_run_loop_set_timer_handler(&mt.timer, a2dp_timer);
    btstack_run_loop_set_timer(&mt.timer, AUDIO_TIMEOUT_MS); btstack_run_loop_add_timer(&mt.timer);
}
static void fifo_open(void){
    const char *p = dpath("a2dp.fifo");
    struct stat st; if (stat(p, &st) != 0 || !S_ISFIFO(st.st_mode)){ unlink(p); mkfifo(p, 0666); }
    fifo_rd = open(p, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    fifo_wr = open(p, O_WRONLY | O_NONBLOCK | O_CLOEXEC);   // keep a writer so reads never see EOF
}

static void a2dp_handler(uint8_t packet_type, uint16_t channel, uint8_t *packet, uint16_t size){
    UNUSED(channel); UNUSED(size);
    if (packet_type != HCI_EVENT_PACKET || hci_event_packet_get_type(packet) != HCI_EVENT_A2DP_META) return;
    uint8_t status; bd_addr_t a;
    switch (hci_event_a2dp_meta_get_subevent_code(packet)){
        case A2DP_SUBEVENT_SIGNALING_CONNECTION_ESTABLISHED:
            a2dp_subevent_signaling_connection_established_get_bd_addr(packet, a);
            status = a2dp_subevent_signaling_connection_established_get_status(packet);
            if (status){ logf_("a2dp: signaling to %s failed 0x%02x", bd_addr_to_str(a), status);
                if (conn_fd >= 0 && bd_addr_cmp(a, conn_addr)==0) cfinish(&conn_fd, "error a2dp signaling 0x%02x", status);
                mt.a2dp_cid = 0; break; }
            mt.a2dp_cid = a2dp_subevent_signaling_connection_established_get_a2dp_cid(packet);
            memcpy(mt.addr, a, 6);
            logf_("a2dp: signaling connected %s cid 0x%02x", bd_addr_to_str(a), mt.a2dp_cid);
            break;
        case A2DP_SUBEVENT_SIGNALING_MEDIA_CODEC_SBC_CONFIGURATION: {
            int chm = a2dp_subevent_signaling_media_codec_sbc_configuration_get_channel_mode(packet);
            btstack_sbc_channel_mode_t m = SBC_CHANNEL_MODE_JOINT_STEREO;
            if (chm == AVDTP_CHANNEL_MODE_STEREO) m = SBC_CHANNEL_MODE_STEREO;
            else if (chm == AVDTP_CHANNEL_MODE_DUAL_CHANNEL) m = SBC_CHANNEL_MODE_DUAL_CHANNEL;
            else if (chm == AVDTP_CHANNEL_MODE_MONO) m = SBC_CHANNEL_MODE_MONO;
            mt.sample_rate = a2dp_subevent_signaling_media_codec_sbc_configuration_get_sampling_frequency(packet);
            mt.channels = a2dp_subevent_signaling_media_codec_sbc_configuration_get_num_channels(packet);
            int alloc = a2dp_subevent_signaling_media_codec_sbc_configuration_get_allocation_method(packet);
            sbc_enc = btstack_sbc_encoder_bluedroid_init_instance(&sbc_enc_state);
            sbc_enc->configure(&sbc_enc_state, SBC_MODE_STANDARD,
                a2dp_subevent_signaling_media_codec_sbc_configuration_get_block_length(packet),
                a2dp_subevent_signaling_media_codec_sbc_configuration_get_subbands(packet),
                (btstack_sbc_allocation_method_t)(alloc - 1), mt.sample_rate,
                a2dp_subevent_signaling_media_codec_sbc_configuration_get_max_bitpool_value(packet), m);
            logf_("a2dp: SBC %d Hz, %d ch, bitpool %d", mt.sample_rate, mt.channels,
                a2dp_subevent_signaling_media_codec_sbc_configuration_get_max_bitpool_value(packet));
            break; }
        case A2DP_SUBEVENT_STREAM_ESTABLISHED:
            status = a2dp_subevent_stream_established_get_status(packet);
            a2dp_subevent_stream_established_get_bd_addr(packet, a);
            if (status){ logf_("a2dp: stream failed 0x%02x", status);
                if (conn_fd >= 0) { cfinish(&conn_fd, "error a2dp stream 0x%02x", status); }
                break; }
            mt.local_seid = a2dp_subevent_stream_established_get_local_seid(packet);
            logf_("a2dp: stream established with %s", bd_addr_to_str(a));
            if (conn_fd >= 0 && bd_addr_cmp(a, conn_addr)==0){
                btstack_run_loop_remove_timer(&conn_timer);
                cfinish(&conn_fd, "ok audio %s (write S16LE stereo %d Hz PCM to %s)", bd_addr_to_str(a), mt.sample_rate, dpath("a2dp.fifo"));
            }
            a2dp_source_start_stream(mt.a2dp_cid, mt.local_seid);
            break;
        case A2DP_SUBEVENT_STREAM_RECONFIGURED:
            a2dp_source_start_stream(mt.a2dp_cid, mt.local_seid); break;
        case A2DP_SUBEVENT_STREAM_STARTED:
            logf_("a2dp: stream started"); a2dp_timer_start(); break;
        case A2DP_SUBEVENT_STREAMING_CAN_SEND_MEDIA_PACKET_NOW:
            a2dp_send_media(); break;
        case A2DP_SUBEVENT_STREAM_SUSPENDED:
            logf_("a2dp: stream suspended"); a2dp_timer_stop(); break;
        case A2DP_SUBEVENT_STREAM_RELEASED:
            logf_("a2dp: stream released"); a2dp_timer_stop(); break;
        case A2DP_SUBEVENT_SIGNALING_CONNECTION_RELEASED:
            logf_("a2dp: disconnected"); a2dp_timer_stop(); mt.a2dp_cid = 0; break;
        default: break;
    }
}

/* ---------- HID host ---------- */
static void hid_handler(uint8_t packet_type, uint16_t channel, uint8_t *packet, uint16_t size){
    UNUSED(channel); UNUSED(size);
    if (packet_type != HCI_EVENT_PACKET || hci_event_packet_get_type(packet) != HCI_EVENT_HID_META) return;
    uint16_t cid; uint8_t status; hid_dev_t *h; bd_addr_t a;
    switch (hci_event_hid_meta_get_subevent_code(packet)){
        case HID_SUBEVENT_INCOMING_CONNECTION:
            cid = hid_subevent_incoming_connection_get_hid_cid(packet);
            hid_subevent_incoming_connection_get_address(packet, a);
            logf_("hid: incoming connection from %s, accepting", bd_addr_to_str(a));
            hid_host_accept_connection(cid, HID_PROTOCOL_MODE_REPORT);
            break;
        case HID_SUBEVENT_CONNECTION_OPENED:
            status = hid_subevent_connection_opened_get_status(packet);
            hid_subevent_connection_opened_get_bd_addr(packet, a);
            cid = hid_subevent_connection_opened_get_hid_cid(packet);
            if (status){
                logf_("hid: connection to %s failed 0x%02x", bd_addr_to_str(a), status);
                if (conn_fd >= 0 && bd_addr_cmp(a, conn_addr)==0){ btstack_run_loop_remove_timer(&conn_timer); cfinish(&conn_fd, "error hid connect 0x%02x", status); }
                break;
            }
            h = hid_by_cid(0);
            if (!h){ logf_("hid: too many devices"); hid_host_disconnect(cid); break; }
            h->cid = cid; h->fd = -1; memcpy(h->addr, a, 6);
            logf_("hid: connected %s cid 0x%04x", bd_addr_to_str(a), cid);
            break;
        case HID_SUBEVENT_DESCRIPTOR_AVAILABLE:
            cid = hid_subevent_descriptor_available_get_hid_cid(packet);
            h = hid_by_cid(cid); if (!h) break;
            if (hid_subevent_descriptor_available_get_status(packet) == ERROR_CODE_SUCCESS) uhid_create(h);
            else logf_("hid: no descriptor (0x%02x)", hid_subevent_descriptor_available_get_status(packet));
            if (conn_fd >= 0 && bd_addr_cmp(h->addr, conn_addr)==0){ btstack_run_loop_remove_timer(&conn_timer); cfinish(&conn_fd, h->fd >= 0 ? "ok hid %s" : "error hid descriptor %s", bd_addr_to_str(h->addr)); }
            break;
        case HID_SUBEVENT_REPORT:
            h = hid_by_cid(hid_subevent_report_get_hid_cid(packet));
            if (h) uhid_input(h, hid_subevent_report_get_report(packet), hid_subevent_report_get_report_len(packet));
            break;
        case HID_SUBEVENT_CONNECTION_CLOSED:
            h = hid_by_cid(hid_subevent_connection_closed_get_hid_cid(packet));
            if (h){ logf_("hid: disconnected %s", bd_addr_to_str(h->addr)); uhid_destroy(h); }
            break;
        default: break;
    }
}

/* ---------- connect logic (with SDP probe for HID) ---------- */
static int sdp_hid_found;
static void connect_hid(bd_addr_t a){
    uint16_t cid; uint8_t st = hid_host_connect(a, HID_PROTOCOL_MODE_REPORT, &cid);
    cprintf(conn_fd, "connecting hid");
    if (st) cfinish(&conn_fd, "error hid_host_connect 0x%02x", st);
}
static void connect_audio(bd_addr_t a){
    uint16_t cid; uint8_t st = a2dp_source_establish_stream(a, &cid);
    cprintf(conn_fd, "connecting audio");
    if (st) cfinish(&conn_fd, "error a2dp_source_establish_stream 0x%02x", st);
}
static void sdp_handler(uint8_t packet_type, uint16_t channel, uint8_t *packet, uint16_t size){
    UNUSED(channel); UNUSED(size);
    if (packet_type != HCI_EVENT_PACKET) return;
    switch (hci_event_packet_get_type(packet)){
        case SDP_EVENT_QUERY_ATTRIBUTE_VALUE: sdp_hid_found = 1; break;
        case SDP_EVENT_QUERY_COMPLETE:
            if (conn_fd < 0) break;
            if (sdp_hid_found) connect_hid(conn_addr); else connect_audio(conn_addr);
            break;
        default: break;
    }
}
static void op_timeout(btstack_timer_source_t *t){
    if (t == &conn_timer) cfinish(&conn_fd, "error timeout");
    else cfinish(&pair_fd, "error timeout");
}
static void arm(btstack_timer_source_t *t, int ms){
    btstack_run_loop_remove_timer(t); btstack_run_loop_set_timer_handler(t, op_timeout);
    btstack_run_loop_set_timer(t, ms); btstack_run_loop_add_timer(t);
}

/* ---------- scan ---------- */
static int name_pending = -1;
static void scan_next_name(void){
    for (int i = 0; i < ndevs; i++){
        if (devs[i].seen == 1 && !devs[i].name[0]){
            devs[i].seen = 2; name_pending = i;
            gap_remote_name_request(devs[i].addr, devs[i].psrm, devs[i].clock_offset | 0x8000);
            return;
        }
    }
    name_pending = -1; devs_save();
    for (int i = 0; i < ndevs; i++) if (devs[i].seen) cprintf(scan_fd, "device %s %s %s", bd_addr_to_str(devs[i].addr), cod_kind(devs[i].cod), devs[i].name[0] ? devs[i].name : "(unknown)");
    cfinish(&scan_fd, "ok scan done");
}

/* ---------- main HCI event handler ---------- */
static btstack_packet_callback_registration_t hci_cb;
static char pin_code[17] = "0000";
static int powered, discoverable_on;

static void hci_handler(uint8_t packet_type, uint16_t channel, uint8_t *packet, uint16_t size){
    UNUSED(channel); UNUSED(size);
    if (packet_type != HCI_EVENT_PACKET) return;
    bd_addr_t a; dev_t_ *d;
    switch (hci_event_packet_get_type(packet)){
        case BTSTACK_EVENT_STATE:
            powered = btstack_event_state_get_state(packet) == HCI_STATE_WORKING;
            if (powered){ gap_local_bd_addr(a); logf_("btd: controller up, %s", bd_addr_to_str(a)); }
            else logf_("btd: state %u", btstack_event_state_get_state(packet));
            break;
        case GAP_EVENT_INQUIRY_RESULT:
            gap_event_inquiry_result_get_bd_addr(packet, a);
            d = dev_get(a, 1); if (!d) break;
            d->cod = gap_event_inquiry_result_get_class_of_device(packet);
            d->psrm = gap_event_inquiry_result_get_page_scan_repetition_mode(packet);
            d->clock_offset = gap_event_inquiry_result_get_clock_offset(packet);
            if (gap_event_inquiry_result_get_name_available(packet)){
                int n = btstack_min(gap_event_inquiry_result_get_name_len(packet), sizeof d->name - 1);
                memcpy(d->name, gap_event_inquiry_result_get_name(packet), n); d->name[n] = 0;
            }
            if (!d->seen){
                d->seen = 1;
                cprintf(scan_fd, "found %s %s rssi %d %s", bd_addr_to_str(a), cod_kind(d->cod),
                    gap_event_inquiry_result_get_rssi_available(packet) ? gap_event_inquiry_result_get_rssi(packet) : 0,
                    d->name[0] ? d->name : "");
            }
            break;
        case GAP_EVENT_INQUIRY_COMPLETE:
            logf_("btd: inquiry complete");
            if (scan_fd >= 0) scan_next_name(); else devs_save();
            break;
        case HCI_EVENT_REMOTE_NAME_REQUEST_COMPLETE:
            hci_event_remote_name_request_complete_get_bd_addr(packet, a);
            d = dev_get(a, 0);
            if (d && hci_event_remote_name_request_complete_get_status(packet) == 0){
                btstack_strcpy(d->name, sizeof d->name, hci_event_remote_name_request_complete_get_remote_name(packet));
                cprintf(scan_fd, "name %s %s", bd_addr_to_str(a), d->name);
            }
            if (info_fd >= 0 && bd_addr_cmp(a, info_addr) == 0){
                uint8_t st = hci_event_remote_name_request_complete_get_status(packet);
                if (st) cfinish(&info_fd, "error name request 0x%02x", st);
                else { if (!d && (d = dev_get(a, 1))) btstack_strcpy(d->name, sizeof d->name, hci_event_remote_name_request_complete_get_remote_name(packet));
                       devs_save(); cfinish(&info_fd, "ok name %s %s", bd_addr_to_str(a), hci_event_remote_name_request_complete_get_remote_name(packet)); }
            }
            if (name_pending >= 0 && d == &devs[name_pending]) scan_next_name();
            break;
        case HCI_EVENT_PIN_CODE_REQUEST:
            hci_event_pin_code_request_get_bd_addr(packet, a);
            logf_("btd: legacy PIN request from %s, answering %s", bd_addr_to_str(a), pin_code);
            cprintf(pair_fd, "pin %s", pin_code);
            gap_pin_code_response(a, pin_code);
            break;
        case HCI_EVENT_USER_CONFIRMATION_REQUEST:
            hci_event_user_confirmation_request_get_bd_addr(packet, a);
            logf_("btd: SSP confirm %06u from %s, accepting", (unsigned)little_endian_read_32(packet, 8), bd_addr_to_str(a));
            cprintf(pair_fd, "confirm %06u (auto-accepted)", (unsigned)little_endian_read_32(packet, 8));
            gap_ssp_confirmation_response(a);
            break;
        case HCI_EVENT_USER_PASSKEY_NOTIFICATION:
            hci_event_user_passkey_notification_get_bd_addr(packet, a);
            logf_("btd: passkey %06u for %s", (unsigned)hci_event_user_passkey_notification_get_numeric_value(packet), bd_addr_to_str(a));
            cprintf(pair_fd, "passkey %06u (type it on the device, then Enter)", (unsigned)hci_event_user_passkey_notification_get_numeric_value(packet));
            cprintf(conn_fd, "passkey %06u (type it on the device, then Enter)", (unsigned)hci_event_user_passkey_notification_get_numeric_value(packet));
            break;
        case GAP_EVENT_DEDICATED_BONDING_COMPLETED: {
            uint8_t st = gap_event_dedicated_bonding_completed_get_status(packet);
            gap_event_dedicated_bonding_completed_get_address(packet, a);
            logf_("btd: bonding with %s status 0x%02x", bd_addr_to_str(a), st);
            if (pair_fd >= 0){ btstack_run_loop_remove_timer(&pair_timer);
                if (st) cfinish(&pair_fd, "error bonding 0x%02x", st); else cfinish(&pair_fd, "ok paired %s", bd_addr_to_str(a)); }
            break; }
        case HCI_EVENT_DISCONNECTION_COMPLETE:
            logf_("btd: disconnected handle 0x%04x reason 0x%02x", hci_event_disconnection_complete_get_connection_handle(packet), hci_event_disconnection_complete_get_reason(packet));
            break;
        default: break;
    }
}

/* ---------- control socket ---------- */
static btstack_data_source_t ctl_ds;

static void cmd_status(int fd){
    bd_addr_t a; gap_local_bd_addr(a);
    cprintf(fd, "power %s", powered ? "on" : "off");
    cprintf(fd, "discoverable %s", discoverable_on ? "on" : "off");
    cprintf(fd, "address %s", bd_addr_to_str(a));
    for (int i=0;i<MAX_HID;i++) if (hids[i].cid) cprintf(fd, "connected %s hid %s", bd_addr_to_str(hids[i].addr), hids[i].fd >= 0 ? "active" : "pending");
    if (mt.a2dp_cid) cprintf(fd, "connected %s audio %s", bd_addr_to_str(mt.addr), mt.streaming ? "streaming" : "idle");
}
static void cmd_list(int fd){
    btstack_link_key_iterator_t it; bd_addr_t a; link_key_t k; link_key_type_t t;
    if (!gap_link_key_iterator_init(&it)){ cprintf(fd, "error no link key db"); return; }
    while (gap_link_key_iterator_get_next(&it, a, k, &t)){
        dev_t_ *d = dev_get(a, 0);
        int con = hid_by_addr(a) || (mt.a2dp_cid && bd_addr_cmp(mt.addr, a)==0);
        cprintf(fd, "paired %s %s %s %s", bd_addr_to_str(a), d ? cod_kind(d->cod) : "other", con ? "connected" : "-", d && d->name[0] ? d->name : "(unknown)");
    }
    gap_link_key_iterator_done(&it);
}

static void handle_cmd(int fd, char *line){
    char *argv[4] = {0}; int argc = 0; char *save;
    for (char *t = strtok_r(line, " \t\r\n", &save); t && argc < 4; t = strtok_r(NULL, " \t\r\n", &save)) argv[argc++] = t;
    if (!argc){ cfinish(&fd, "error empty"); return; }
    bd_addr_t a; int have_addr = argc > 1 && sscanf_bd_addr(argv[1], a);
    const char *c = argv[0];
    if (!strcmp(c, "status")){ cmd_status(fd); cfinish(&fd, "ok"); return; }
    if (!strcmp(c, "list")){ cmd_list(fd); cfinish(&fd, "ok"); return; }
    if (!strcmp(c, "power") && argc > 1){ hci_power_control(strcmp(argv[1], "off") ? HCI_POWER_ON : HCI_POWER_OFF); cfinish(&fd, "ok"); return; }
    if (!strcmp(c, "discoverable") && argc > 1){ discoverable_on = strcmp(argv[1], "off") != 0; gap_discoverable_control(discoverable_on); cfinish(&fd, "ok"); return; }
    if (!strcmp(c, "name") && argc > 1){ gap_set_local_name(argv[1]); cfinish(&fd, "ok"); return; }
    if (!powered){ cfinish(&fd, "error powered off"); return; }
    if (!strcmp(c, "scan")){
        if (scan_fd >= 0){ cfinish(&fd, "error scan busy"); return; }
        int secs = argc > 1 ? atoi(argv[1]) : 10; if (secs < 2) secs = 2; if (secs > 60) secs = 60;
        for (int i=0;i<ndevs;i++) devs[i].seen = 0;
        scan_fd = fd;
        if (gap_inquiry_start((secs * 100 + 127) / 128)) { cfinish(&scan_fd, "error inquiry"); return; }
        cprintf(scan_fd, "scanning %d s", secs);
        return;
    }
    if (!have_addr){ cfinish(&fd, "error usage: %s <addr>", c); return; }
    if (!strcmp(c, "info")){
        if (info_fd >= 0 || scan_fd >= 0){ cfinish(&fd, "error busy"); return; }
        info_fd = fd; memcpy(info_addr, a, 6);
        if (gap_remote_name_request(a, 1, 0)) cfinish(&info_fd, "error name request");
        return;
    }
    if (!strcmp(c, "pair")){
        if (pair_fd >= 0){ cfinish(&fd, "error pair busy"); return; }
        if (argc > 2) btstack_strcpy(pin_code, sizeof pin_code, argv[2]);
        pair_fd = fd; memcpy(pair_addr, a, 6); arm(&pair_timer, 60000);
        if (gap_dedicated_bonding(a, 0)) cfinish(&pair_fd, "error bonding start");
        else cprintf(pair_fd, "pairing %s", bd_addr_to_str(a));
        return;
    }
    if (!strcmp(c, "connect")){
        if (conn_fd >= 0){ cfinish(&fd, "error connect busy"); return; }
        conn_fd = fd; memcpy(conn_addr, a, 6); arm(&conn_timer, 45000);
        const char *mode = argc > 2 ? argv[2] : "auto";
        dev_t_ *d = dev_get(a, 0);
        if (!strcmp(mode, "auto") && d && d->cod) mode = ((d->cod >> 8) & 0x1f) == 5 ? "hid" : ((d->cod >> 8) & 0x1f) == 4 ? "audio" : "auto";
        if (!strcmp(mode, "hid")) connect_hid(a);
        else if (!strcmp(mode, "audio")) connect_audio(a);
        else { sdp_hid_found = 0; cprintf(conn_fd, "probing services");
            if (sdp_client_query_uuid16(&sdp_handler, a, BLUETOOTH_SERVICE_CLASS_HUMAN_INTERFACE_DEVICE_SERVICE)) cfinish(&conn_fd, "error sdp busy"); }
        return;
    }
    if (!strcmp(c, "disconnect")){
        hid_dev_t *h = hid_by_addr(a);
        if (h) hid_host_disconnect(h->cid);
        if (mt.a2dp_cid && bd_addr_cmp(mt.addr, a)==0) a2dp_source_disconnect(mt.a2dp_cid);
        hci_connection_t *con = hci_connection_for_bd_addr_and_type(a, BD_ADDR_TYPE_ACL);
        if (con) gap_disconnect(con->con_handle);
        cfinish(&fd, "ok");
        return;
    }
    if (!strcmp(c, "remove")){
        hci_connection_t *con = hci_connection_for_bd_addr_and_type(a, BD_ADDR_TYPE_ACL);
        if (con) gap_disconnect(con->con_handle);
        gap_drop_link_key_for_bd_addr(a); cfinish(&fd, "ok"); return;
    }
    cfinish(&fd, "error unknown command");
}

static void ctl_accept(btstack_data_source_t *ds, btstack_data_source_callback_type_t t){
    UNUSED(t);
    int fd = accept(ds->source.fd, NULL, NULL); if (fd < 0) return;
    char line[256]; int n = 0;
    struct timeval tv = { 2, 0 }; setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    while (n < (int)sizeof line - 1){ int r = read(fd, line + n, sizeof line - 1 - n); if (r <= 0) break; n += r; if (memchr(line, '\n', n)) break; }
    line[n] = 0;
    fcntl(fd, F_SETFD, FD_CLOEXEC);
    handle_cmd(fd, line);
}
static int ctl_open(void){
    const char *p = dpath("btd.sock"); unlink(p);
    int s = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    struct sockaddr_un sa = { .sun_family = AF_UNIX }; btstack_strcpy(sa.sun_path, sizeof sa.sun_path, p);
    if (bind(s, (struct sockaddr*)&sa, sizeof sa) < 0 || listen(s, 8) < 0){ perror("ctl socket"); return -1; }
    chmod(p, 0666);
    btstack_run_loop_set_data_source_fd(&ctl_ds, s);
    btstack_run_loop_set_data_source_handler(&ctl_ds, &ctl_accept);
    btstack_run_loop_add_data_source(&ctl_ds);
    btstack_run_loop_enable_data_source_callbacks(&ctl_ds, DATA_SOURCE_CALLBACK_READ);
    return 0;
}

/* ---------- main ---------- */
static btstack_tlv_posix_t tlv_ctx;
static void on_sig(int s){ UNUSED(s); unlink(dpath("btd.sock")); unlink(dpath("a2dp.active")); _exit(0); }

int main(int argc, char **argv){
    /* The tablet's own address: `btnvtool -p` on the stock system prints it (board-address). btctl passes it from
       /root/bt/bdaddr. Without one the controller reports an unset placeholder address. */
    const char *addr_str = getenv("BTD_ADDR"), *name = "TabTop", *pklg = NULL;
    int c;
    while ((c = getopt(argc, argv, "a:n:d:l:")) != -1){
        switch (c){ case 'a': addr_str = optarg; break; case 'n': name = optarg; break;
            case 'd': btstack_strcpy(datadir, sizeof datadir, optarg); break; case 'l': pklg = optarg; break;
            default: fprintf(stderr, "usage: %s [-a bdaddr] [-n name] [-d datadir] [-l hci.pklg]\n", argv[0]); return 1; }
    }
    setvbuf(stdout, NULL, _IOLBF, 0);
    signal(SIGPIPE, SIG_IGN); signal(SIGTERM, on_sig); signal(SIGINT, on_sig);
    mkdir(datadir, 0755);
    unlink(dpath("a2dp.active"));
    for (int i=0;i<MAX_HID;i++) hids[i].fd = -1;

    btstack_memory_init();
    btstack_run_loop_init(btstack_run_loop_posix_get_instance());
    if (pklg){ hci_dump_posix_fs_open(pklg, HCI_DUMP_PACKETLOGGER); hci_dump_init(hci_dump_posix_fs_get_instance()); }

    bd_addr_t addr;
    if (addr_str && sscanf_bd_addr(addr_str, addr)) hci_transport_smd_set_bd_addr(addr);
    else fprintf(stderr, "btd: no -a/BTD_ADDR given, the controller keeps its placeholder address\n");
    hci_init(hci_transport_smd_instance(), NULL);

    const btstack_tlv_t *tlv = btstack_tlv_posix_init_instance(&tlv_ctx, dpath("btd.tlv"));
    btstack_tlv_set_instance(tlv, &tlv_ctx);
    hci_set_link_key_db(btstack_link_key_db_tlv_get_instance(tlv, &tlv_ctx));
    devs_load();

    hci_cb.callback = &hci_handler; hci_add_event_handler(&hci_cb);
    hci_set_inquiry_mode(INQUIRY_MODE_RSSI_AND_EIR);
    gap_set_local_name(name);
    gap_set_class_of_device(0x20010c);      /* audio service, computer/laptop */
    gap_ssp_set_io_capability(SSP_IO_CAPABILITY_DISPLAY_YES_NO);
    gap_ssp_set_authentication_requirement(SSP_IO_AUTHREQ_MITM_PROTECTION_NOT_REQUIRED_GENERAL_BONDING);
    gap_set_default_link_policy_settings(LM_LINK_POLICY_ENABLE_SNIFF_MODE | LM_LINK_POLICY_ENABLE_ROLE_SWITCH);
    gap_connectable_control(1);
    gap_discoverable_control(0);

    l2cap_init();
    sdp_init();
    hid_host_init(hid_descriptor_storage, sizeof hid_descriptor_storage);
    hid_host_register_packet_handler(&hid_handler);

    a2dp_source_init();
    a2dp_source_register_packet_handler(&a2dp_handler);
    avdtp_stream_endpoint_t *ep = a2dp_source_create_stream_endpoint(AVDTP_AUDIO, AVDTP_CODEC_SBC,
        media_sbc_codec_capabilities, sizeof media_sbc_codec_capabilities,
        media_sbc_codec_configuration, sizeof media_sbc_codec_configuration);
    if (ep){ mt.local_seid = avdtp_local_seid(ep); avdtp_set_preferred_sampling_frequency(ep, 44100); }
    a2dp_source_create_sdp_record(sdp_a2dp_source_buffer, sdp_create_service_record_handle(), AVDTP_SOURCE_FEATURE_MASK_PLAYER, NULL, NULL);
    sdp_register_service(sdp_a2dp_source_buffer);
    device_id_create_sdp_record(sdp_did_buffer, sdp_create_service_record_handle(), DEVICE_ID_VENDOR_ID_SOURCE_BLUETOOTH, BLUETOOTH_COMPANY_ID_BLUEKITCHEN_GMBH, 1, 1);
    sdp_register_service(sdp_did_buffer);
    fifo_open();
    mt.sample_rate = 44100; mt.channels = 2;

    if (ctl_open() < 0) return 1;
    logf_("btd: starting, control socket %s", dpath("btd.sock"));
    hci_power_control(HCI_POWER_ON);
    btstack_run_loop_execute();
    return 0;
}
