# TabletOS "Glass" — design research (iOS / iPadOS 26 language → Yoga Tab 3)

Source: Figma community file *iOS and iPadOS 26* (fileKey `cLUhYryXXVi5uQsgHlPhBo`).
The Figma MCP refused access (no edit seat on that community file), so I studied it in the browser
viewer instead and saved crops to `research/` (only for reference, not shipped):
`fig-home.png`, `fig-home-dock.png`, `fig-control-center.png`, `fig-cc-modules.png`, `fig-lock.png`,
`fig-window*.{png,jpg}`, `fig-list*.{png,jpg}`, `fig-sheet-keyboard.jpg`, `fig-alert(s)`,
`fig-notifications.jpg`, `fig-quick-actions-menu.png`.
Frames used: Examples page → iPad: Home Screen (754:62918), Control Center, Lock Screen (754:64084),
Window (5589:4058), List (754:63935), Sheets + Keyboard (754:64609), Alert (770:21750),
Notifications (770:21906), Home Screen Quick Actions; Colors page.

Licensing: only proportions, colours and layout ideas were taken. No Apple logo, no SF fonts,
no Apple artwork: the wallpaper, glyphs, app icons and cursor are generated from scratch
(`gen_wallpaper.py`, `gen_glyphs.py`, `gen_icons.py`, `gen_cursor.py`). Inter stands in for SF Pro.

## 1. What the language is made of

| Element | iPadOS 26 (measured from the 1210×834 pt frames) | TabletOS (1280×800 px, ≈1 pt = 1 px) |
|---|---|---|
| Status bar | 24 pt, transparent, time+date left (13 pt semibold/regular), wifi + % + battery right | 30 px; transparent over wallpaper at home; in apps it **takes the app's own edge colour** (sampled) so it reads as part of the app, like iPadOS |
| Home grid | 6 cols × 4 rows, icon 68 pt, col pitch 164, row pitch 128, label 12 pt below | 6×4, icon 76, pitch 175×146, label Inter 13 medium with soft shadow |
| Dock | floating glass capsule, r≈32, ~100 pt tall, icons 64, separator then App Library tile | same: 92 px, r 34, icons 64, recents after a hairline, App Library tile made of 4 mini icons |
| App icon | continuous squircle (~22.4 % radius), glossy rim | superellipse n=5 mask + light rim (stronger on top) + soft drop shadow, applied by the shell |
| Control Center | modules in a 4-col grid, unit ≈ 68 pt, gap ≈ 14, radius ≈ unit/2, dark-tinted glass, active toggle = blue disc, tall capsule sliders with white fill | identical grid (68/14), dark glass recipe, blue/orange/red active discs, white-fill sliders |
| Lock screen | date above giant clock (semibold, slightly translucent white), widget column left, home indicator | same layout; Inter 124 px semibold clock, day widget + battery ring widget |
| Windows | white, r≈26, no title bar; floating 36–40 pt glass circle buttons in the toolbar | apps run full screen (tablet); window controls live in a centered pill in the status bar; floating dialogs are rounded (r 22) by SHAPE |
| Lists | inset grouped, r≈24 (iOS 26 is rounder than 18), 44–52 pt rows, hairline inset 16 | `list.inset-list`, r 24, rows 48, inset hairline via background-image |
| Switch | 63×28 pt, green #34C759, white knob with shadow | 56×30 |
| Alert | r≈34, left-aligned bold title, side-by-side capsule buttons (grey + blue) | `messagedialog` / `.alert` |
| Sheet | r≈30, grabber, glass circle close/confirm buttons | `.sheet`, `.sheet-grabber` |
| Keyboard | light grey glass tray, white keys r≈9, grey function keys, blue return | drawn by the shell for search; svkbd restyled through X resources |
| Menus | very light glass, r≈24, 44 pt rows, trailing glyphs, destructive red | quick-action menu in the shell + GTK popover/menu CSS |

### Palette (light / dark)
System colours from the kit (iOS 26 values): red FF383C/FF4245, orange FF8D28/FF9230, yellow FFCC00/FFD600,
green 34C759/30D158, mint 00C8B3/00DAC3, teal 00C3D0/00D2E0, cyan 00C0E8/3CD3FE, blue 0088FF/0091FF,
indigo 6155F5/6D7CFF, purple CB30E0/DB34F2, pink FF2D55/FF375F, brown AC7F5E/B78A66.
Backgrounds: grouped F2F2F7 / 000000, secondary grouped FFFFFF / 1C1C1E; labels 000/FFF with
60/30/18 % secondary-tertiary-quaternary (3C3C43 / EBEBF5 base); separator 3C3C43@29 % / 545458@65 %;
fills 787880@20/16/12/8 % (dark 36/32/24/18 %). Full table in `design-tokens.json`.

**RGB565 note:** #F2F2F7 quantises to a pinkish (247,243,247). The CSS uses **#EFF2F7** which lands on
(239,243,247) — neutral/cool like the original. Every new grey must be checked the same way
(R and B have 8-level steps, G has 4-level steps).

### Type scale (Inter Variable as SF stand-in, px)
Large title 34/41 bold · Title1 28 bold · Title2 22 bold · Title3 20 semibold · Headline 17 semibold ·
Body 17 · Callout 16 · Subheadline 15 · Footnote 13 · Caption 12 / 11. Status bar 15 semibold,
icon labels 13 medium, lock clock 124 semibold. Inter needs ~-0.3 px tracking at ≥ 20 px to feel like SF.

### Radii / spacing
4-pt grid (4, 8, 12, 16, 20, 24, 32). Radii: key 9, control 12, card 20, list 24, menu 24, window 26,
sheet 32, alert 34, dock 34, CC module 36, capsule = h/2. Corners use a p-norm (n≈2.6) instead of a
circle so they look "continuous" rather than circular.

### Materials (Liquid Glass) → recipe used here
iOS 26 glass = live blur of the backdrop + saturation boost + tint + a bright specular rim that is
stronger on the top edge + a soft inner "lens" glow near the edge + a very soft shadow.
Recipe in `tshell.c::glass_rr` (per pixel, over a pre-blurred backdrop):
`c = saturate(blur, 1.25–1.4) → mix(tint, α) → + specular·(1-y)² → + inner·exp(d/5) → rim (≈1 px, top-weighted) → AA coverage`.
Presets: `G_LIGHT` (dock, α .34 white), `G_CLEAR` (search field, lock widget), `G_DARK` (Control
Center, #0A161E @ .30), `G_MENU` (quick actions, .80 near-white), `G_KBD`.

### Motion
iOS uses springs (~0.3–0.5 s). Not reproducible without a compositor; we keep state changes instant
and make *feedback* instant instead (icon press darkens in 6 ms, sliders track the finger at
~8 ms/frame). No fades/zooms.

## 2. Translating to the hardware (Snapdragon 212, fbdev, 16 bpp, no GPU)

* **No live blur / no compositor.** Everything translucent is computed once on the CPU:
  the wallpaper is blurred at start (¼ scale, 2×box blur, bilinear up — 180 ms), dock/status/menu
  glass is rendered from that buffer; Control Center grabs the screen at ¼ scale and blurs it when
  it opens (≈180 ms), so it really is "glass over the current app". Result is blitted as an opaque
  pixmap → zero cost afterwards. picom/xcompmgr were **not installed or measured**: with ShadowFB +
  16 bpp and no ARGB visual a compositor would add a full-screen software copy per frame and still
  could not blur; the shell gets the look without one.
* **Banding:** wallpaper is error-diffused to exact 565 levels on the Mac (`gen_wallpaper.py`);
  all runtime rendering goes through Imlib2 with dithering on.
* **Rounded windows:** Openbox cannot round; the shell watches root `MapNotify/ConfigureNotify`
  and applies a 1-bit SHAPE mask (r 22) to floating frames (dialogs, keyboards). Full-screen app
  windows are left square (they meet the status bar and screen edge). 1-bit = slightly jagged at
  r 22 on a 150 dpi panel; acceptable, costs ~0 CPU.
* **Fonts:** Xft (antialiased, grayscale; subpixel off because the panel is rotated).
* **Pseudo-transparency without ARGB:** override-redirect windows are positioned exactly over the
  static wallpaper and contain the wallpaper pixels themselves (the dock includes its own shadow).
* **GTK:** theme `TabletGlass` = Adwaita + `tablet-ios.css`; shadows only on knobs/popovers;
  animations disabled in settings.ini; no icon-theme lookups in the CSS (image loaders are fragile).

## 3. Measured on the device
* tshell RSS ≈ 21 MB idle (overlay buffers are freed while hidden), Xorg 38 MB total incl. pixmaps,
  openbox 8 MB. `free -m`: 151 MB used system-wide with shell + one app.
* Startup render 170–400 ms. Icon press feedback 6.5 ms. CC slider drag 8–9 ms per frame.
  App Library open 140 ms. Control Center open ≈ 370 ms (180 grab+blur, 190 render).
