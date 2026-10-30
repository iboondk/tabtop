# TabTop prompt

Paste everything below the line into a coding assistant (Claude Code, Codex, Gemini CLI) opened **in the cloned
`tabtop` folder**, then fill in the two blanks. The assistant reuses this repo's tools instead of writing its own,
which is where the backups, the undo records and the safety checks live.

---

I want to make my old Android tablet faster and more useful, using the TabTop repo in this folder.

- **My tablet:** `<brand and model, e.g. Lenovo Yoga Tab 3 10 YT3-X50M>`
- **What I want:** `<"debloat only" (Track 1), or "full Linux desktop" (Track 2)>`

Read `README.md`, `AGENTS.md` and `SAFETY.md` first, then work through this with me:

**Always, first:**
1. Check `adb devices` sees the tablet. If not, walk me through enabling USB debugging.
2. Run `debloat/tools/ram.sh` and show me the "before" numbers.
3. Look in `devices/` for my model and tell me what's known about it.

**Track 1 (debloat):**
4. Run `debloat/tools/scan.sh`. Show me the `BLOAT` and `ASK` packages in plain language (what each one is) and
   ask which ones I use. Never disable anything tagged `KEEP`.
5. Build a list from my answers, then run `debloat/tools/disable.sh` with it, plus the shared lists in
   `debloat/lists/` after removing anything I said I use. Offer `debloat/tools/tune.sh`.
6. Reboot the tablet, wait a minute, run `ram.sh` again and show before vs. after.
7. Tell me exactly how to undo it (`restore.sh` with the backup folder it printed).
8. Offer to save my list as `devices/<model>/debloat.txt` so I can contribute it.

**Track 2 (Linux desktop):**
4. Only continue if my tablet is in the Track 2 column of the README's device table, or if I explicitly say I
   accept that porting may fail and that unlocking wipes the tablet. For other tablets follow `docs/PORTING.md`.
5. Follow `docs/INSTALL.md` one step at a time. Before step 1, confirm with me that my photos and files are
   backed up. After step 2, verify `SHA256SUMS` and that `boot.img` and `persist.img` are non-empty.
6. Never run `fastboot flash` on anything except the `boot` partition, and only after `fastboot boot` of the same
   image worked and I said yes. Never write sbl1, rpm, tz, aboot, modem, modemst1/2, fsg or persist.
7. After the desktop boots, check display, touch, Wi-Fi, sound and Bluetooth one by one, run Activity Monitor or
   `free -m` inside `/data/alpine`, and report idle RAM.

Explain each step in one or two plain sentences before running it. If a command fails twice, stop and show me
the error rather than trying random fixes.
