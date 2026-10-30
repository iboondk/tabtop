# Bluetooth on YT3-X50M (WCN3620 / pronto, SMD transport)

## Findings
- Kernel 3.10.49: CONFIG_BT core + rfcomm/bnep/hidp present, but NO HCI transport driver:
  no hci_smd (kallsyms: no hcismd symbols, only radio_hci_smd for FM), no /dev/vhci, ldiscs = n_tty,input,ppp,pppsync (no N_HCI).
  => kernel BlueZ impossible without new kernel. Kernel source clones in downloads/kernel failed (git RPC errors).
- /dev/uhid and /dev/uinput exist (usable for HID host input injection).
- libbt-vendor.so strings: "/dev/smd3" (HCI cmd/evt) and "/dev/smd2" (ACL). hci_qcomm_init is for external SoCs (ttyHS0), not needed.
- btnvtool -p: board-address xx.xx.xx.xx.xx.xx (unique per tablet), refclk 19.2 MHz.
- Packets on smd are raw HCI (no H4 type byte). One read() can return several packets -> need reassembly.

## Experiments
- probe.c: HCI_Reset on smd3 -> 0e 04 01 03 0c 00 OK. Read_BD_ADDR -> 00:00:00:00:5a:ad (unset).
  Local version: HCI 7 (4.1), manufacturer 0x001d Qualcomm, LMP subver 0x07d3.
- probe2.c: vendor cmd 0xFC0B {01 02 06 <bdaddr LE>} (Qualcomm NVM tag 2, same as mainline btqcomsmd)
  -> vendor evt ff... + CC; Read_BD_ADDR = <board address> immediately, survives HCI_Reset.
- apk: device clock is 1971 -> https repos fail TLS. Workaround (no clock change):
  apk --repositories-file /dev/null -X http://dl-cdn.alpinelinux.org/alpine/v3.24/main -X http://dl-cdn.alpinelinux.org/alpine/v3.24/community add gcc make musl-dev linux-headers git
- Approach chosen: B = BTstack (bluekitchen, git e385539) with custom hci_transport_smd.c.

## btd (BTstack port) - build/bt/btd/, installed at /data/alpine/root/bt/
- Files: hci_transport_smd.c (SMD transport + BD_ADDR via 0xFC0B), btd.c (daemon + unix control socket),
  btctl (CLI), btctl-client.c, bt-boot.sh, Makefile/build.sh (build in chroot: cd /root/bt/src/btd && sh build.sh).
- Gotchas fixed:
  * transport must NOT set can_send_packet_now (else BTstack waits for HCI_EVENT_TRANSPORT_PACKET_SENT -> init hangs after Reset).
  * 0xFC0B is acked by vendor event ff 0a 0b ... + CC with opcode 0x0000.
  * smd_tty open(O_NONBLOCK) returns EAGAIN right after a previous close -> blocking open with retries.
  * btstack_crypto.c pulls LE symbols -> dropped (classic only). btstack_sbc_bluedroid.c needs decoder + plc sources too.
- Results:
  * init OK, BD_ADDR <board address>.
  * inquiry OK: Mac (made discoverable via Bluetooth prefs pane) found, rssi -50, name resolved.
  * remote name request (paging) to a nearby Mac OK.
  * power off/on and stop/start cycles OK.
  * /dev/uhid legacy UHID_CREATE/INPUT ABI verified with uhidtest.c: hid-generic binds, /dev/input/eventN created by ueventd.
  * NOT tested (no device available): SSP pairing with a real peer, HID connect, A2DP streaming.
- X: Xorg runs with AutoAddDevices=false and only the touchscreen -> BT HID input nodes are not picked up by the running X
  (needs xorg.conf change / X restart; owned by the other agents, not touched).
