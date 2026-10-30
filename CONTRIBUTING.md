# Contributing

Thank you. Old tablets are everywhere, and every device someone gets working helps the next owner of that model.

## Most useful, in order

1. **A device folder** (`devices/<brand>-<model>/`), even a small one:
   - `README.md`: model, chip, RAM, Android version, what you tried, what worked.
   - `debloat.txt`: your Track 1 list, one package per line with a `#` comment saying what it is.
   - `ram.txt`: `debloat/tools/ram.sh` output before and after.
   - For a Track 2 port: the boot image recipe, `hw.sh` changes, and a status table like the one in
     [devices/lenovo-yt3-x50m](devices/lenovo-yt3-x50m/).
2. **Bug reports from a real tablet**: model, which track, the command, its output.
3. **Roadmap items** from the README, especially booting standalone and Bluetooth keyboards.

## Ground rules

- Measure on a device before claiming something is faster or lighter, and say how you measured.
- Debloat lists must only *disable*. No `pm uninstall`.
- Never add commands that write bootloader, modem or `persist` partitions.
- No personal data in commits: Wi-Fi names or passwords, serial numbers, Bluetooth/MAC addresses, screenshots
  showing your neighbours' networks.
- Don't commit firmware, vendor blobs, or boot/recovery images. Each user extracts these from their own tablet.

## Code style

Match the file you're in. Shell is POSIX `sh` on the tablet and bash on the computer. C targets the tablet's gcc
(`-mcpu=cortex-a7 -mfpu=neon-vfpv4`). Apps are Rust + Slint using `linux/apps/rs/tkit`.
