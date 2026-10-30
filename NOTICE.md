# Third-party software

TabTop's own code is MIT licensed. It builds on, or is used together with, these projects, each under its own license.
None of them is vendored in this repository unless noted.

| Project | Used for | License |
|---|---|---|
| [Alpine Linux](https://alpinelinux.org) packages | the root filesystem, downloaded by `linux/alpine/fetch.py` | per package |
| [X.Org server](https://www.x.org) | display server; `shadowneon.c` is loaded into it with `LD_PRELOAD` | MIT/X11 |
| [Slint](https://slint.dev) | UI toolkit for the apps | GPLv3, royalty-free or commercial (TabTop uses it under the royalty-free / GPL terms) |
| [BTstack](https://github.com/bluekitchen/btstack) | Bluetooth stack for `btd`; cloned by the user, not included | BlueKitchen license: **free for non-commercial use** |
| [TWRP](https://twrp.me) | its ramdisk is the base of the boot image; downloaded by the user | Apache 2.0 / GPL |
| [NetSurf](https://www.netsurf-browser.org), [st](https://st.suckless.org), [MuPDF](https://mupdf.com) | browser, terminal, PDF rendering | GPLv2, MIT, AGPLv3 |
| [Inter](https://rsms.me/inter/) | system font, and the README images | SIL OFL 1.1 |
| Linux kernel, Qualcomm firmware | taken from the user's own tablet at boot; **never redistributed** | GPLv2 / proprietary |

The desktop's look is inspired by macOS. TabTop is not affiliated with or endorsed by Apple Inc.; all icons and
artwork in this repository were drawn or generated for it.
