# Safety

TabTop works on real hardware. Here is what can go wrong and how this repo keeps it recoverable.

## Track 1 (debloat)

- Uses `pm disable-user --user 0`: the app stays installed and comes back with `pm enable`.
- `disable.sh` records which packages it disabled in `debloat/backups/<device>-<time>/`; `restore.sh` reverses
  exactly that run. `restore.sh --all` re-enables everything that is disabled.
- `scan.sh` tags core Android packages `KEEP`. Disabling the launcher, keyboard, settings or system UI can leave
  you without a home screen; if that happens, `restore.sh --all` over adb fixes it.
- Worst case: a factory reset (Settings or recovery) re-enables every package.

## Track 2 (Linux desktop)

| Risk | How it's handled |
|---|---|
| **Unlocking wipes the tablet** | Unavoidable: the bootloader does it. Copy your photos and files off first. |
| **A bad boot image** | Every image is tried with `fastboot boot` first. It runs from RAM; a reboot returns to Android. |
| **Flashing the wrong partition** | Nothing here writes anything but `boot`. Bootloaders (`sbl1`, `rpm`, `tz`, `aboot`), radio (`modem`, `modemst1/2`, `fsg`) and calibration (`persist`) are never written. These are the partitions that can brick a Qualcomm device. |
| **Losing Wi-Fi/Bluetooth calibration** | Step 2 of the install backs up all 28 small partitions, `persist` included, before anything else. |
| **Wrong kernel for your variant** | `make-boot.py` reuses *your own* stock kernel, never one from another model. |
| **Filling the data partition** | Linux lives in `/data/alpine`. Keep big temporary files out of `/data/alpine/tmp`. |

## Going back to Android

- After `fastboot boot`: just reboot.
- After flashing boot: `fastboot flash boot backup/boot.img`.
- To remove Linux entirely: factory reset from Android or TWRP (deletes `/data/alpine` with the rest of `/data`).

## Reporting security problems

Open a private advisory on GitHub (Security → Report a vulnerability) rather than a public issue.
