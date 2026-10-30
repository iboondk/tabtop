# Debloat lists

One package name per line, `#` starts a comment. Feed any list to `tools/disable.sh`; undo with `tools/restore.sh`.

| List | What's in it |
|---|---|
| [`google-apps.txt`](google-apps.txt) | Google apps that run in the background on almost every older tablet, several for services that no longer exist. |
| [`social-preloads.txt`](social-preloads.txt) | Facebook, Netflix, Amazon, Microsoft and game preloads, plus their hidden installer services. |
| `devices/<model>/debloat.txt` | Manufacturer bloat for one model, contributed by someone who owns it. |

**Your model isn't listed?** Run `tools/scan.sh`. It tags every enabled package `KEEP`, `ASK` or `BLOAT`,
and you build the list from the `BLOAT` and `ASK` lines you don't need. Then send it back as a device
folder ([CONTRIBUTING.md](../../CONTRIBUTING.md)) so the next owner of that tablet can skip the scan.

Packages that are not on your tablet are skipped, so the shared lists are safe to run on any device.
