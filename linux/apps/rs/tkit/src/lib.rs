//! tkit: a tiny Slint platform for the tablet.
//! Slint's software renderer draws into an RGB565 buffer which is pushed to an X11
//! window with PutImage (pure-Rust x11rb, no libX11). Touch arrives as core pointer
//! events (libinput), keys arrive from svkbd via XTest as normal KeyPress events.
use slint::platform::software_renderer::{MinimalSoftwareWindow, RepaintBufferType, Rgb565Pixel};
use slint::platform::{Platform, PointerEventButton, WindowAdapter, WindowEvent};
use slint::{LogicalPosition, PhysicalSize, PlatformError};
use std::cell::RefCell;
use std::os::fd::AsRawFd;
use std::rc::Rc;
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Arc, Mutex};
use std::time::{Duration, Instant};
use x11rb::connection::{Connection, RequestConnection};
use x11rb::protocol::xinput::{self, ConnectionExt as _};
use x11rb::protocol::xproto::*;
use x11rb::protocol::Event;
use x11rb::rust_connection::RustConnection;
use x11rb::wrapper::ConnectionExt as _;

pub mod sys;
pub mod time;

/// Apply dark mode / text size from the shared state and follow later changes (polls every 2 s).
#[macro_export]
macro_rules! theme_setup {
    ($ui:expr, $Theme:ty) => {{
        let t = $ui.global::<$Theme>();
        t.set_dark($crate::sys::dark_mode());
        t.set_text_scale($crate::sys::text_scale());
        let w = $ui.as_weak();
        let timer = Box::leak(Box::new(slint::Timer::default()));
        timer.start(slint::TimerMode::Repeated, std::time::Duration::from_secs(2), move || {
            if let Some(ui) = w.upgrade() {
                let t = ui.global::<$Theme>();
                let d = $crate::sys::dark_mode();
                if t.get_dark() != d {
                    t.set_dark(d);
                }
            }
        });
    }};
}

/// Print startup time and RSS once the first frame is on screen (TK_BENCH=1).
pub fn report_startup(name: &'static str, t0: std::time::Instant) {
    if std::env::var("TK_BENCH").is_err() {
        return;
    }
    slint::Timer::single_shot(std::time::Duration::from_millis(1), move || {
        eprintln!("[{name}] first frame after {:.0} ms", t0.elapsed().as_secs_f64() * 1000.0);
    });
    slint::Timer::single_shot(std::time::Duration::from_millis(2500), move || {
        eprintln!("[{name}] rss {} kB", sys::self_rss_kb());
        if std::env::var("TK_BENCH").as_deref() == Ok("quit") {
            let _ = slint::quit_event_loop();
        }
    });
}

type Job = Box<dyn FnOnce() + Send>;

struct Shared {
    jobs: Mutex<Vec<Job>>,
    quit: AtomicBool,
    wake_w: i32,
}

struct Proxy(Arc<Shared>);

impl Proxy {
    fn wake(&self) {
        let b = [1u8];
        unsafe { libc::write(self.0.wake_w, b.as_ptr() as *const _, 1) };
    }
}

impl slint::platform::EventLoopProxy for Proxy {
    fn quit_event_loop(&self) -> Result<(), slint::EventLoopError> {
        self.0.quit.store(true, Ordering::SeqCst);
        self.wake();
        Ok(())
    }
    fn invoke_from_event_loop(&self, event: Box<dyn FnOnce() + Send>) -> Result<(), slint::EventLoopError> {
        self.0.jobs.lock().unwrap().push(event);
        self.wake();
        Ok(())
    }
}

struct X {
    conn: RustConnection,
    win: Window,
    gc: Gcontext,
    depth: u8,
    wm_delete: Atom,
    keymap: Vec<Keysym>,
    min_kc: u8,
    per: usize,
    // XInput2 raw-event fallback: the window manager may swallow core button events
    // (seen with the shell's openbox config), raw events reach us regardless of grabs.
    xi2: bool,
    root: Window,
    frame: Window,
    raw_down: bool,
    last_raw: (u32, u8, u32),
}

pub struct TabletPlatform {
    window: Rc<MinimalSoftwareWindow>,
    x: RefCell<X>,
    start: Instant,
    shared: Arc<Shared>,
    wake_r: i32,
    size: RefCell<(u16, u16)>,
    buf: RefCell<Vec<Rgb565Pixel>>,
}

fn intern(conn: &RustConnection, name: &str) -> Atom {
    conn.intern_atom(false, name.as_bytes()).ok().and_then(|c| c.reply().ok()).map(|r| r.atom).unwrap_or(0)
}

/// Read _NET_WORKAREA (x,y,w,h) so the window fills the area between menu bar and dock.
fn workarea(conn: &RustConnection, root: Window, sw: u16, sh: u16) -> (i16, i16, u16, u16) {
    let a = intern(conn, "_NET_WORKAREA");
    if let Ok(Ok(r)) = conn.get_property(false, root, a, AtomEnum::CARDINAL, 0, 4).map(|c| c.reply()) {
        if let Some(v) = r.value32() {
            let v: Vec<u32> = v.collect();
            if v.len() == 4 && v[2] > 200 && v[3] > 200 {
                return (v[0] as i16, v[1] as i16, v[2] as u16, v[3] as u16);
            }
        }
    }
    (0, 0, sw, sh)
}

const MIN_SIZE: (u32, u32) = (480, 360);
thread_local! {
    static DEFAULT_SIZE: std::cell::Cell<(u16, u16)> = const { std::cell::Cell::new((900, 600)) };
    static SHORTCUT: RefCell<Option<Box<dyn Fn(char) -> bool>>> = const { RefCell::new(None) };
    static CLIPBOARD: RefCell<String> = const { RefCell::new(String::new()) };
}

/// Like `init`, with the app's preferred default window size.
pub fn init_sized(title: &str, app_id: &str, w: u16, h: u16) -> Result<(), PlatformError> {
    DEFAULT_SIZE.with(|d| d.set((w, h)));
    init(title, app_id)
}

/// Ctrl+<letter> shortcuts (Ctrl stands in for Cmd). Return true if handled.
/// Ctrl+Q and Ctrl+W close the app unless the handler consumes them.
pub fn on_shortcut(f: impl Fn(char) -> bool + 'static) {
    SHORTCUT.with(|s| *s.borrow_mut() = Some(Box::new(f)));
}

/// Initialise the platform. Call before creating any Slint component.
pub fn init(title: &str, app_id: &str) -> Result<(), PlatformError> {
    let (conn, screen_num) = x11rb::connect(None).map_err(|e| PlatformError::Other(format!("X connect: {e}")))?;
    let screen = conn.setup().roots[screen_num].clone();
    let (ax, ay, aw, ah) = workarea(&conn, screen.root, screen.width_in_pixels, screen.height_in_pixels);
    // macOS-like windows: default size per app (TK_SIZE / init_sized), centered in the work area
    let (dw, dh) = DEFAULT_SIZE.with(|d| d.get());
    let mut ww = dw.min(aw);
    let mut wh = dh.min(ah);
    let custom_geom = std::env::var("TK_GEOMETRY").is_ok();
    if let Ok(g) = std::env::var("TK_GEOMETRY").or_else(|_| std::env::var("TK_SIZE")) {
        let p: Vec<u16> = g.split('x').filter_map(|s| s.parse().ok()).collect();
        if p.len() == 2 { ww = p[0]; wh = p[1]; }
    }
    let maximize = std::env::var("TK_MAXIMIZED").is_ok();
    if maximize { ww = aw; wh = ah; }
    let mut wx = ax + (aw as i16 - ww as i16) / 2;
    let mut wy = ay + ((ah as i16 - wh as i16) / 2).max(0);
    if let Ok(g) = std::env::var("TK_POS") {
        let p: Vec<i16> = g.split(',').filter_map(|s| s.parse().ok()).collect();
        if p.len() == 2 {
            wx = if p[0] < 0 { screen.width_in_pixels as i16 + p[0] - ww as i16 } else { p[0] };
            wy = if p[1] < 0 { screen.height_in_pixels as i16 + p[1] - wh as i16 } else { p[1] };
        }
    }
    let win = conn.generate_id().unwrap();
    let mask = EventMask::EXPOSURE
        | EventMask::STRUCTURE_NOTIFY
        | EventMask::BUTTON_PRESS
        | EventMask::BUTTON_RELEASE
        | EventMask::BUTTON1_MOTION
        | EventMask::KEY_PRESS
        | EventMask::KEY_RELEASE
        | EventMask::FOCUS_CHANGE;
    let bg = if sys::dark_mode() { screen.black_pixel } else { screen.white_pixel };
    conn.create_window(
        screen.root_depth, win, screen.root, wx, wy, ww, wh, 0,
        WindowClass::INPUT_OUTPUT, screen.root_visual,
        &CreateWindowAux::new().event_mask(mask).background_pixel(bg).bit_gravity(Gravity::NORTH_WEST),
    ).map_err(|e| PlatformError::Other(e.to_string()))?;
    let utf8 = intern(&conn, "UTF8_STRING");
    let _ = conn.change_property8(PropMode::REPLACE, win, AtomEnum::WM_NAME, AtomEnum::STRING, title.as_bytes());
    let _ = conn.change_property8(PropMode::REPLACE, win, intern(&conn, "_NET_WM_NAME"), utf8, title.as_bytes());
    let class = format!("{app_id}\0{app_id}\0");
    let _ = conn.change_property8(PropMode::REPLACE, win, AtomEnum::WM_CLASS, AtomEnum::STRING, class.as_bytes());
    let wm_delete = intern(&conn, "WM_DELETE_WINDOW");
    let _ = conn.change_property32(PropMode::REPLACE, win, intern(&conn, "WM_PROTOCOLS"), AtomEnum::ATOM, &[wm_delete]);
    let _ = conn.change_property32(PropMode::REPLACE, win, intern(&conn, "_NET_WM_PID"), AtomEnum::CARDINAL, &[std::process::id()]);
    // WM_HINTS: input = true so svkbd key events reach us
    let _ = conn.change_property32(PropMode::REPLACE, win, AtomEnum::WM_HINTS, AtomEnum::WM_HINTS, &[1, 1, 0, 0, 0, 0, 0, 0, 0]);
    // window type: normal (maximized by the shell's openbox rules) or e.g. TK_WINTYPE=splash for small floating cards
    let wtype = std::env::var("TK_WINTYPE").unwrap_or_else(|_| "normal".into()).to_uppercase();
    let wt = intern(&conn, &format!("_NET_WM_WINDOW_TYPE_{wtype}"));
    let _ = conn.change_property32(PropMode::REPLACE, win, intern(&conn, "_NET_WM_WINDOW_TYPE"), AtomEnum::ATOM, &[wt]);
    {
        // WM_NORMAL_HINTS: PPosition|PSize|PMinSize (+PMaxSize for fixed-size cards)
        let (w32, h32) = (ww as u32, wh as u32);
        let (minw, minh) = if custom_geom { (w32, h32) } else { (MIN_SIZE.0.min(w32), MIN_SIZE.1.min(h32)) };
        let flags = 4u32 | 8 | 16 | if custom_geom { 1 | 2 | 32 } else { 0 };
        let hints = [flags, wx as u32, wy as u32, w32, h32, minw, minh, w32, h32, 0, 0, 0, 0, 0, 0, 0, 0, 0];
        let _ = conn.change_property32(PropMode::REPLACE, win, AtomEnum::WM_NORMAL_HINTS, AtomEnum::WM_SIZE_HINTS, &hints);
    }
    if maximize {
        let st = intern(&conn, "_NET_WM_STATE");
        let mh = intern(&conn, "_NET_WM_STATE_MAXIMIZED_HORZ");
        let mv = intern(&conn, "_NET_WM_STATE_MAXIMIZED_VERT");
        let _ = conn.change_property32(PropMode::REPLACE, win, st, AtomEnum::ATOM, &[mh, mv]);
    }
    let gc = conn.generate_id().unwrap();
    let _ = conn.create_gc(gc, win, &CreateGCAux::new().graphics_exposures(0));

    let setup = conn.setup();
    let (min_kc, max_kc) = (setup.min_keycode, setup.max_keycode);
    let km = conn.get_keyboard_mapping(min_kc, max_kc - min_kc + 1).ok().and_then(|c| c.reply().ok());
    let (keymap, per) = km.map(|k| (k.keysyms, k.keysyms_per_keycode as usize)).unwrap_or((vec![], 1));

    // XI2 raw events on the root window (fallback input path)
    let xi2 = std::env::var("TK_NO_XI2").is_err()
        && conn.xinput_xi_query_version(2, 0).ok().and_then(|c| c.reply().ok()).map(|r| r.major_version >= 2).unwrap_or(false)
        && conn
            .xinput_xi_select_events(
                screen.root,
                &[xinput::EventMask {
                    deviceid: 0, // XIAllDevices
                    mask: vec![(xinput::XIEventMask::RAW_BUTTON_PRESS | xinput::XIEventMask::RAW_BUTTON_RELEASE | xinput::XIEventMask::RAW_MOTION).into()],
                }],
            )
            .map(|c| c.check().is_ok())
            .unwrap_or(false);

    let mut fds = [0i32; 2];
    unsafe { libc::pipe(fds.as_mut_ptr()) };
    unsafe { libc::fcntl(fds[0], libc::F_SETFL, libc::O_NONBLOCK) };
    let shared = Arc::new(Shared { jobs: Mutex::new(vec![]), quit: AtomicBool::new(false), wake_w: fds[1] });

    let window = MinimalSoftwareWindow::new(RepaintBufferType::ReusedBuffer);
    window.set_size(PhysicalSize::new(ww as u32, wh as u32));
    let p = TabletPlatform {
        window,
        x: RefCell::new(X { conn, win, gc, depth: screen.root_depth, wm_delete, keymap, min_kc, per, xi2, root: screen.root, frame: win, raw_down: false, last_raw: (0, 0, 0) }),
        start: Instant::now(),
        shared,
        wake_r: fds[0],
        size: RefCell::new((ww, wh)),
        buf: RefCell::new(vec![Rgb565Pixel(0); ww as usize * wh as usize]),
    };
    slint::platform::set_platform(Box::new(p)).map_err(|e| PlatformError::Other(format!("{e:?}")))
}

fn keysym_to_text(ks: u32) -> Option<String> {
    use slint::platform::Key;
    let k: Option<Key> = match ks {
        0xff08 => Some(Key::Backspace),
        0xff09 => Some(Key::Tab),
        0xff0d | 0xff8d => Some(Key::Return),
        0xff1b => Some(Key::Escape),
        0xffff => Some(Key::Delete),
        0xff51 => Some(Key::LeftArrow),
        0xff52 => Some(Key::UpArrow),
        0xff53 => Some(Key::RightArrow),
        0xff54 => Some(Key::DownArrow),
        0xff50 => Some(Key::Home),
        0xff57 => Some(Key::End),
        0xff55 => Some(Key::PageUp),
        0xff56 => Some(Key::PageDown),
        0xffe1 | 0xffe2 => Some(Key::Shift),
        0xffe3 | 0xffe4 => Some(Key::Control),
        _ => None,
    };
    if let Some(k) = k {
        return Some(String::from(char::from(k)));
    }
    let c = if (0x20..=0x7e).contains(&ks) || (0xa0..=0xff).contains(&ks) {
        char::from_u32(ks)
    } else if ks & 0xff00_0000 == 0x0100_0000 {
        char::from_u32(ks & 0x00ff_ffff)
    } else {
        None
    };
    c.map(|c| c.to_string())
}

impl TabletPlatform {
    /// Pointer position relative to our window, and whether our window is the top-level under it.
    fn pointer(&self) -> Option<(i16, i16, bool)> {
        let x = self.x.borrow();
        let top = x.conn.query_pointer(x.root).ok()?.reply().ok()?;
        let me = x.conn.query_pointer(x.win).ok()?.reply().ok()?;
        let (w, h) = *self.size.borrow();
        let inside = me.win_x >= 0 && me.win_y >= 0 && (me.win_x as u16) < w && (me.win_y as u16) < h;
        let ours = (top.child == x.frame || top.child == x.win) && inside;
        Some((me.win_x, me.win_y, ours))
    }

    fn raw_button(&self, time: u32, button: u32, press: bool) {
        {
            let mut x = self.x.borrow_mut();
            let key = (time, press as u8, button);
            if x.last_raw == key {
                return; // same physical event reported for another device
            }
            x.last_raw = key;
        }
        let w = &self.window;
        let Some((px, py, ours)) = self.pointer() else { return };
        let position = LogicalPosition::new(px as f32, py as f32);
        let down = self.x.borrow().raw_down;
        match (button, press) {
            (1, true) if ours => {
                self.x.borrow_mut().raw_down = true;
                w.dispatch_event(WindowEvent::PointerMoved { position });
                w.dispatch_event(WindowEvent::PointerPressed { position, button: PointerEventButton::Left });
            }
            (1, false) if down => {
                self.x.borrow_mut().raw_down = false;
                w.dispatch_event(WindowEvent::PointerReleased { position, button: PointerEventButton::Left });
                w.dispatch_event(WindowEvent::PointerExited);
            }
            (4 | 5, true) if ours => w.dispatch_event(WindowEvent::PointerScrolled { position, delta_x: 0.0, delta_y: if button == 4 { 60.0 } else { -60.0 } }),
            _ => {}
        }
    }

    fn push(&self, x0: usize, y0: usize, w: usize, h: usize) {
        let x = self.x.borrow();
        let (sw, sh) = *self.size.borrow();
        let (sw, sh) = (sw as usize, sh as usize);
        if w == 0 || h == 0 || x0 >= sw || y0 >= sh {
            return;
        }
        // X scanlines are padded to 32 bits: keep 16bpp rectangles at even x/width
        let (x0, w) = if x.depth == 16 { let a = x0 & !1; (a, ((x0 + w + 1) & !1) - a) } else { (x0, w) };
        let w = w.min(sw - x0);
        let h = h.min(sh - y0);
        let buf = self.buf.borrow();
        let max = (x.conn.maximum_request_bytes().min(256 * 1024)).saturating_sub(64);
        let bpp = if x.depth == 16 { 2 } else { 4 };
        let rows_per = (max / (w * bpp)).max(1);
        let mut data: Vec<u8> = Vec::with_capacity(rows_per * w * bpp);
        let mut y = y0;
        while y < y0 + h {
            let n = rows_per.min(y0 + h - y);
            data.clear();
            for row in y..y + n {
                let line = &buf[row * sw + x0..row * sw + x0 + w];
                if bpp == 2 {
                    for p in line {
                        data.extend_from_slice(&p.0.to_le_bytes());
                    }
                } else {
                    for p in line {
                        let v = p.0;
                        let r = ((v >> 11) & 31) as u8;
                        let g = ((v >> 5) & 63) as u8;
                        let b = (v & 31) as u8;
                        data.extend_from_slice(&[(b << 3) | (b >> 2), (g << 2) | (g >> 4), (r << 3) | (r >> 2), 0]);
                    }
                }
            }
            let _ = x.conn.put_image(ImageFormat::Z_PIXMAP, x.win, x.gc, w as u16, n as u16, x0 as i16, y as i16, 0, x.depth, &data);
            y += n;
        }
        let _ = x.conn.flush();
    }

    fn render(&self) {
        let (sw, _) = *self.size.borrow();
        let mut dirty = None;
        self.window.draw_if_needed(|r| {
            let mut buf = self.buf.borrow_mut();
            let region = r.render(&mut buf, sw as usize);
            let o = region.bounding_box_origin();
            let s = region.bounding_box_size();
            dirty = Some((o.x.max(0) as usize, o.y.max(0) as usize, s.width as usize, s.height as usize));
        });
        if let Some((x0, y0, w, h)) = dirty {
            self.push(x0, y0, w, h);
        }
    }

    fn resize(&self, w: u16, h: u16) {
        if *self.size.borrow() == (w, h) {
            return;
        }
        *self.size.borrow_mut() = (w, h);
        *self.buf.borrow_mut() = vec![Rgb565Pixel(0); w as usize * h as usize];
        self.window.set_size(PhysicalSize::new(w as u32, h as u32));
        self.window.dispatch_event(WindowEvent::Resized { size: slint::LogicalSize::new(w as f32, h as f32) });
        self.window.request_redraw();
    }

    fn handle(&self, ev: Event) -> bool {
        if std::env::var("TK_DEBUG").is_ok() {
            eprintln!("X event: {:?}", ev);
        }
        let w = &self.window;
        let pos = |x: i16, y: i16| LogicalPosition::new(x as f32, y as f32);
        match ev {
            Event::Expose(e) => {
                // our buffer is still valid: just repost the exposed rectangle
                if e.count == 0 {
                    w.request_redraw();
                }
                self.push(e.x as usize, e.y as usize, e.width as usize, e.height as usize);
            }
            Event::ConfigureNotify(e) => self.resize(e.width, e.height),
            Event::ButtonPress(e) if !self.x.borrow().xi2 => match e.detail {
                1 => {
                    w.dispatch_event(WindowEvent::PointerMoved { position: pos(e.event_x, e.event_y) });
                    w.dispatch_event(WindowEvent::PointerPressed { position: pos(e.event_x, e.event_y), button: PointerEventButton::Left })
                }
                4 | 5 => w.dispatch_event(WindowEvent::PointerScrolled {
                    position: pos(e.event_x, e.event_y),
                    delta_x: 0.0,
                    delta_y: if e.detail == 4 { 60.0 } else { -60.0 },
                }),
                _ => {}
            },
            Event::ButtonRelease(e) if e.detail == 1 && !self.x.borrow().xi2 => {
                w.dispatch_event(WindowEvent::PointerReleased { position: pos(e.event_x, e.event_y), button: PointerEventButton::Left });
                w.dispatch_event(WindowEvent::PointerExited);
            }
            Event::MotionNotify(e) if !self.x.borrow().xi2 => w.dispatch_event(WindowEvent::PointerMoved { position: pos(e.event_x, e.event_y) }),
            Event::KeyPress(e) | Event::KeyRelease(e) => {
                let pressed = matches!(ev, Event::KeyPress(_));
                let x = self.x.borrow();
                let idx = (e.detail.saturating_sub(x.min_kc)) as usize * x.per;
                let shift = u16::from(e.state) & 1 != 0;
                let ks = x.keymap.get(idx + if shift && x.per > 1 { 1 } else { 0 }).copied().unwrap_or(0);
                let ks = if ks == 0 { x.keymap.get(idx).copied().unwrap_or(0) } else { ks };
                drop(x);
                let ctrl = u16::from(e.state) & 4 != 0;
                if ctrl && pressed && (0x61..=0x7a).contains(&(ks | 0x20)) {
                    let c = char::from_u32(ks | 0x20).unwrap_or(' ');
                    let handled = SHORTCUT.with(|s| s.borrow().as_ref().map(|f| f(c)).unwrap_or(false));
                    if handled {
                        return true;
                    }
                    if c == 'q' || c == 'w' {
                        return false;
                    }
                }
                if let Some(t) = keysym_to_text(ks) {
                    let text: slint::SharedString = t.into();
                    w.dispatch_event(if pressed { WindowEvent::KeyPressed { text } } else { WindowEvent::KeyReleased { text } });
                }
            }
            Event::FocusIn(_) => w.dispatch_event(WindowEvent::WindowActiveChanged(true)),
            Event::FocusOut(_) => w.dispatch_event(WindowEvent::WindowActiveChanged(false)),
            Event::ClientMessage(e) => {
                if e.data.as_data32()[0] == self.x.borrow().wm_delete {
                    return false;
                }
            }
            Event::DestroyNotify(_) => return false,
            Event::ReparentNotify(e) => {
                let mut x = self.x.borrow_mut();
                x.frame = if e.parent == x.root { x.win } else { e.parent };
            }
            Event::XinputRawButtonPress(e) => self.raw_button(e.time, e.detail, true),
            Event::XinputRawButtonRelease(e) => self.raw_button(e.time, e.detail, false),
            Event::XinputRawMotion(_) => {
                if self.x.borrow().raw_down {
                    if let Some((px, py, _)) = self.pointer() {
                        w.dispatch_event(WindowEvent::PointerMoved { position: pos(px, py) });
                    }
                }
            }
            _ => {}
        }
        true
    }
}

impl Platform for TabletPlatform {
    fn create_window_adapter(&self) -> Result<Rc<dyn WindowAdapter>, PlatformError> {
        Ok(self.window.clone())
    }
    fn duration_since_start(&self) -> Duration {
        self.start.elapsed()
    }
    fn set_clipboard_text(&self, text: &str, clipboard: slint::platform::Clipboard) {
        if clipboard == slint::platform::Clipboard::DefaultClipboard {
            CLIPBOARD.with(|c| *c.borrow_mut() = text.to_string());
        }
    }
    fn clipboard_text(&self, clipboard: slint::platform::Clipboard) -> Option<String> {
        if clipboard == slint::platform::Clipboard::DefaultClipboard {
            CLIPBOARD.with(|c| Some(c.borrow().clone())).filter(|s| !s.is_empty())
        } else {
            None
        }
    }
    fn new_event_loop_proxy(&self) -> Option<Box<dyn slint::platform::EventLoopProxy>> {
        Some(Box::new(Proxy(self.shared.clone())))
    }
    fn run_event_loop(&self) -> Result<(), PlatformError> {
        {
            let x = self.x.borrow();
            let _ = x.conn.map_window(x.win);
            let _ = x.conn.flush();
        }
        let xfd = self.x.borrow().conn.stream().as_raw_fd();
        loop {
            slint::platform::update_timers_and_animations();
            // drain X events
            loop {
                let ev = self.x.borrow().conn.poll_for_event();
                match ev {
                    Ok(Some(ev)) => {
                        if !self.handle(ev) {
                            return Ok(());
                        }
                    }
                    Ok(None) => break,
                    Err(e) => return Err(PlatformError::Other(format!("X: {e}"))),
                }
            }
            let jobs: Vec<Job> = std::mem::take(&mut *self.shared.jobs.lock().unwrap());
            for j in jobs {
                j();
            }
            if self.shared.quit.swap(false, Ordering::SeqCst) {
                return Ok(());
            }
            slint::platform::update_timers_and_animations();
            self.render();
            let timeout = if self.window.has_active_animations() {
                16
            } else {
                match slint::platform::duration_until_next_timer_update() {
                    Some(d) => d.as_millis().min(60_000) as i32,
                    None => -1,
                }
            };
            let mut fds = [
                libc::pollfd { fd: xfd, events: libc::POLLIN, revents: 0 },
                libc::pollfd { fd: self.wake_r, events: libc::POLLIN, revents: 0 },
            ];
            unsafe { libc::poll(fds.as_mut_ptr(), 2, timeout) };
            if fds[1].revents != 0 {
                let mut b = [0u8; 64];
                unsafe { libc::read(self.wake_r, b.as_mut_ptr() as *mut _, 64) };
            }
        }
    }
}
