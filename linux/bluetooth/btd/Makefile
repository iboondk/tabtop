# btd: BTstack daemon for WCNSS SMD transport. Build inside the Alpine chroot.
BTSTACK_ROOT ?= ../btstack
B := $(BTSTACK_ROOT)

SRC_CORE = btstack_memory.c btstack_linked_list.c btstack_memory_pool.c btstack_run_loop.c btstack_util.c \
  ad_parser.c hci.c hci_cmd.c hci_dump.c hci_event.c hci_event_builder.c l2cap.c l2cap_signaling.c \
  btstack_tlv.c btstack_hid.c btstack_hid_parser.c btstack_ring_buffer.c
SRC_CLASSIC = sdp_util.c sdp_server.c sdp_client.c device_id_server.c hid_host.c btstack_link_key_db_tlv.c \
  avdtp_util.c avdtp.c avdtp_initiator.c avdtp_acceptor.c avdtp_source.c avdtp_sink.c a2dp.c a2dp_source.c \
  btstack_sbc_encoder_bluedroid.c btstack_sbc_bluedroid.c
SRC_SBC = btstack_sbc_plc.c alloc.c bitalloc.c bitalloc-sbc.c bitstream-decode.c decoder-oina.c decoder-private.c decoder-sbc.c dequant.c framing.c framing-sbc.c oi_codec_version.c synthesis-sbc.c synthesis-dct8.c synthesis-8-generated.c \
  sbc_analysis.c sbc_dct.c sbc_dct_coeffs.c sbc_enc_bit_alloc_mono.c sbc_enc_bit_alloc_ste.c \
  sbc_enc_coeffs.c sbc_encoder.c sbc_packing.c
SRC_PLAT = btstack_run_loop_posix.c btstack_tlv_posix.c hci_dump_posix_fs.c
SRC = btd.c hci_transport_smd.c $(SRC_CORE) $(SRC_CLASSIC) $(SRC_SBC) $(SRC_PLAT)

VPATH = $(B)/src $(B)/src/classic $(B)/platform/posix $(B)/3rd-party/bluedroid/encoder/srce $(B)/3rd-party/bluedroid/decoder/srce
CFLAGS ?= -O2
CFLAGS += -g -Wall -I. -I$(B)/src -I$(B)/src/classic -I$(B)/platform/posix -I$(B)/platform/embedded \
  -I$(B)/3rd-party/bluedroid/encoder/include -I$(B)/3rd-party/bluedroid/decoder/include -I$(B)/3rd-party/micro-ecc -I$(B)/3rd-party/yxml -I$(B)/3rd-party/md5
OBJ = $(addprefix obj/,$(SRC:.c=.o))

all: btd
obj/%.o: %.c btstack_config.h
	@mkdir -p obj
	$(CC) $(CFLAGS) -c $< -o $@
btd: $(OBJ)
	$(CC) -o $@ $(OBJ) -lm
clean:
	rm -rf obj btd
