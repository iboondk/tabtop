// Clock: world clock, alarms, stopwatch, timer.
// `clock --alarmd` is a tiny headless helper that sleeps until the next enabled alarm
// and then starts `clock --ring HH:MM`; it exits by itself when no alarm is enabled.
slint::include_modules!();

use slint::{ComponentHandle, ModelRc, SharedString, VecModel};
use std::cell::RefCell;
use std::path::PathBuf;
use std::rc::Rc;
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::Arc;
use std::time::{Duration, Instant};
use tkit::time::{self, Tm};

const CITIES: &[(&str, i32)] = &[
    ("Honolulu", -600), ("Anchorage", -540), ("Los Angeles", -480), ("Vancouver", -480), ("Denver", -420), ("Mexico City", -360),
    ("Chicago", -360), ("New York", -300), ("Toronto", -300), ("Bogotá", -300), ("Caracas", -240), ("Santiago", -240),
    ("São Paulo", -180), ("Buenos Aires", -180), ("Reykjavík", 0), ("London", 0), ("Lisbon", 0), ("Casablanca", 60), ("Lagos", 60),
    ("Paris", 60), ("Berlin", 60), ("Madrid", 60), ("Rome", 60), ("Cairo", 120), ("Athens", 120), ("Johannesburg", 120),
    ("Istanbul", 180), ("Moscow", 180), ("Riyadh", 180), ("Nairobi", 180), ("Tehran", 210), ("Dubai", 240), ("Kabul", 270),
    ("Karachi", 300), ("New Delhi", 330), ("Kathmandu", 345), ("Dhaka", 360), ("Bangkok", 420), ("Jakarta", 420),
    ("Beijing", 480), ("Singapore", 480), ("Hong Kong", 480), ("Seoul", 540), ("Tokyo", 540), ("Adelaide", 570),
    ("Sydney", 600), ("Nouméa", 660), ("Auckland", 720),
];

fn cfg_dir() -> PathBuf {
    let d = PathBuf::from(std::env::var("HOME").unwrap_or_else(|_| "/root".into())).join(".config/tabletos");
    let _ = std::fs::create_dir_all(&d);
    d
}

fn h24() -> bool {
    tkit::sys::state_get("clock24").as_deref() != Some("0")
}

// ---------------------------------------------------------------- alarms file
#[derive(Clone)]
struct Alarm {
    h: i32,
    m: i32,
    on: bool,
}

fn load_alarms() -> Vec<Alarm> {
    std::fs::read_to_string(cfg_dir().join("alarms"))
        .unwrap_or_default()
        .lines()
        .filter_map(|l| {
            let mut it = l.split_whitespace();
            let (h, m) = it.next()?.split_once(':')?;
            Some(Alarm { h: h.parse().ok()?, m: m.parse().ok()?, on: it.next() != Some("off") })
        })
        .collect()
}

fn save_alarms(a: &[Alarm]) {
    let s: String = a.iter().map(|a| format!("{:02}:{:02} {}\n", a.h, a.m, if a.on { "on" } else { "off" })).collect();
    let _ = std::fs::write(cfg_dir().join("alarms"), s);
}

const PIDFILE: &str = "/tmp/clock-alarmd.pid";

fn alarmd_running() -> bool {
    std::fs::read_to_string(PIDFILE)
        .ok()
        .and_then(|p| p.trim().parse::<i32>().ok())
        .map(|p| std::fs::read_to_string(format!("/proc/{p}/cmdline")).map(|c| c.contains("--alarmd")).unwrap_or(false))
        .unwrap_or(false)
}

fn ensure_alarmd() {
    if load_alarms().iter().any(|a| a.on) && !alarmd_running() {
        let exe = std::env::current_exe().unwrap_or_else(|_| "/opt/apps/clock/clock".into());
        tkit::sys::spawn_detached(&format!("{} --alarmd", exe.display()));
    }
}

fn alarmd() {
    let _ = std::fs::write(PIDFILE, std::process::id().to_string());
    let mut last_fired = String::new();
    loop {
        let alarms = load_alarms();
        if !alarms.iter().any(|a| a.on) {
            break;
        }
        let now = time::now_local();
        let key = format!("{:02}:{:02}", now.hour, now.min);
        if key != last_fired && alarms.iter().any(|a| a.on && a.h == now.hour && a.m == now.min) {
            last_fired = key.clone();
            let exe = std::env::current_exe().unwrap_or_else(|_| "/opt/apps/clock/clock".into());
            tkit::sys::spawn_detached(&format!("DISPLAY=:0 {} --ring {}", exe.display(), key));
        }
        // wake at the next minute boundary
        let secs = 60 - (time::unix_now() % 60) as u64;
        std::thread::sleep(Duration::from_secs(secs.max(1)));
    }
    let _ = std::fs::remove_file(PIDFILE);
}

// ---------------------------------------------------------------- sound
fn ring(flag: Arc<AtomicBool>) {
    std::thread::spawn(move || {
        let path = "/tmp/clock-ring.wav";
        let _ = std::fs::write(path, tkit::sys::beep_wav(1046.0, 0.25));
        let start = Instant::now();
        while flag.load(Ordering::SeqCst) && start.elapsed() < Duration::from_secs(120) {
            for _ in 0..3 {
                if !tkit::sys::run(&["aplay", "-q", "-D", "plughw:0,0", path]).0 {
                    tkit::sys::run(&["aplay", "-q", path]);
                }
            }
            std::thread::sleep(Duration::from_millis(700));
        }
    });
}

fn fmt_sw(d: Duration) -> String {
    let cs = d.as_millis() / 10;
    format!("{:02}:{:02}.{:02}", cs / 6000, cs / 100 % 60, cs % 100)
}

fn fmt_left(s: i64) -> String {
    if s >= 3600 {
        format!("{}:{:02}:{:02}", s / 3600, s / 60 % 60, s % 60)
    } else {
        format!("{:02}:{:02}", s / 60, s % 60)
    }
}

#[derive(Default)]
struct Sw {
    start: Option<Instant>,
    acc: Duration,
    laps: Vec<Duration>,
    lap_start: Duration,
}

impl Sw {
    fn elapsed(&self) -> Duration {
        self.acc + self.start.map(|s| s.elapsed()).unwrap_or_default()
    }
}

#[derive(Default)]
struct Tmr {
    end: Option<Instant>,
    remaining: Duration,
    total: Duration,
}

fn main() {
    let args: Vec<String> = std::env::args().collect();
    if args.get(1).map(String::as_str) == Some("--alarmd") {
        alarmd();
        return;
    }
    let t0 = Instant::now();
    tkit::init_sized("Clock", "clock", 960, 620).expect("display");
    let ui = AppWindow::new().unwrap();
    tkit::theme_setup!(ui, Theme);
    let ringing = Arc::new(AtomicBool::new(false));
    if args.get(1).map(String::as_str) == Some("--ring") {
        ui.set_tab(1);
        ui.set_ringing(format!("Alarm  {}", args.get(2).cloned().unwrap_or_default()).into());
        ringing.store(true, Ordering::SeqCst);
        ring(ringing.clone());
    }

    // ---- cities
    let cities_file = cfg_dir().join("clock-cities");
    let cities: Rc<RefCell<Vec<String>>> = Rc::new(RefCell::new(
        std::fs::read_to_string(&cities_file).map(|s| s.lines().map(String::from).filter(|l| !l.is_empty()).collect()).unwrap_or_else(|_| {
            vec!["Cairo".into(), "London".into(), "New York".into(), "Tokyo".into()]
        }),
    ));
    ui.set_city_choices(ModelRc::from(Rc::new(VecModel::from(CITIES.iter().map(|c| SharedString::from(c.0)).collect::<Vec<_>>()))));
    let refresh_cities = {
        let w = ui.as_weak();
        let cities = cities.clone();
        move || {
            let Some(ui) = w.upgrade() else { return };
            let now = time::unix_now();
            let local_off = time::offset_mins();
            let local = time::tm_from_unix(now + local_off as i64 * 60);
            let v: Vec<City> = cities
                .borrow()
                .iter()
                .filter_map(|n| CITIES.iter().find(|c| c.0 == n))
                .map(|(name, off)| {
                    let t: Tm = time::tm_from_unix(now + *off as i64 * 60);
                    let diff = off - local_off;
                    let day = if t.day == local.day { "Today" } else if (t.day > local.day && t.month == local.month) || t.month > local.month || t.year > local.year { "Tomorrow" } else { "Yesterday" };
                    let rel = if diff == 0 { day.to_string() } else { format!("{day}, {}{}h{}", if diff > 0 { "+" } else { "−" }, diff.abs() / 60, if diff % 60 != 0 { format!("{:02}", diff.abs() % 60) } else { String::new() }) };
                    City { name: (*name).into(), time: t.time_str(h24(), false).into(), hour: t.hour as f32, minute: t.min as f32, rel: rel.into(), day: (6..18).contains(&t.hour) }
                })
                .collect();
            ui.set_cities(ModelRc::from(Rc::new(VecModel::from(v))));
        }
    };
    let refresh_cities = Rc::new(refresh_cities);
    refresh_cities();
    let save_cities = {
        let cities = cities.clone();
        move || {
            let _ = std::fs::write(&cities_file, cities.borrow().join("\n") + "\n");
        }
    };
    let save_cities = Rc::new(save_cities);
    ui.on_city_add({
        let (c, r, s) = (cities.clone(), refresh_cities.clone(), save_cities.clone());
        move |n| {
            if !c.borrow().iter().any(|x| x == n.as_str()) {
                c.borrow_mut().push(n.to_string());
            }
            s();
            r();
        }
    });
    ui.on_city_remove({
        let (c, r, s) = (cities.clone(), refresh_cities.clone(), save_cities.clone());
        move |i| {
            if (i as usize) < c.borrow().len() {
                c.borrow_mut().remove(i as usize);
            }
            s();
            r();
        }
    });

    // ---- alarms
    let refresh_alarms = {
        let w = ui.as_weak();
        move || {
            let Some(ui) = w.upgrade() else { return };
            let v: Vec<AlarmItem> = load_alarms()
                .iter()
                .map(|a| {
                    let t = Tm { hour: a.h, min: a.m, ..Default::default() };
                    AlarmItem { time: t.time_str(h24(), false).into(), label: "Alarm".into(), on: a.on }
                })
                .collect();
            ui.set_alarms(ModelRc::from(Rc::new(VecModel::from(v))));
        }
    };
    let refresh_alarms = Rc::new(refresh_alarms);
    refresh_alarms();
    ensure_alarmd();
    ui.on_alarm_add({
        let r = refresh_alarms.clone();
        move |h, m| {
            let mut a = load_alarms();
            a.push(Alarm { h, m, on: true });
            a.sort_by_key(|a| a.h * 60 + a.m);
            save_alarms(&a);
            ensure_alarmd();
            r();
        }
    });
    ui.on_alarm_toggle({
        let r = refresh_alarms.clone();
        move |i, on| {
            let mut a = load_alarms();
            if let Some(x) = a.get_mut(i as usize) {
                x.on = on;
            }
            save_alarms(&a);
            ensure_alarmd();
            r();
        }
    });
    ui.on_alarm_remove({
        let r = refresh_alarms.clone();
        move |i| {
            let mut a = load_alarms();
            if (i as usize) < a.len() {
                a.remove(i as usize);
            }
            save_alarms(&a);
            r();
        }
    });
    ui.on_stop_ringing({
        let w = ui.as_weak();
        let ringing = ringing.clone();
        move || {
            ringing.store(false, Ordering::SeqCst);
            if let Some(ui) = w.upgrade() {
                ui.set_ringing("".into());
            }
        }
    });

    // ---- stopwatch
    let sw = Rc::new(RefCell::new(Sw::default()));
    let sw_timer = Rc::new(slint::Timer::default());
    let show_laps = {
        let w = ui.as_weak();
        let sw = sw.clone();
        move || {
            let Some(ui) = w.upgrade() else { return };
            let s = sw.borrow();
            let cur = s.elapsed() - s.lap_start;
            let (mut best, mut worst) = (usize::MAX, usize::MAX);
            if s.laps.len() >= 2 {
                best = (0..s.laps.len()).min_by_key(|i| s.laps[*i]).unwrap();
                worst = (0..s.laps.len()).max_by_key(|i| s.laps[*i]).unwrap();
            }
            let mut v = vec![];
            if s.start.is_some() || s.acc > Duration::ZERO {
                v.push(Lap { n: format!("Lap {}", s.laps.len() + 1).into(), t: fmt_sw(cur).into(), color: 0 });
            }
            for (i, l) in s.laps.iter().enumerate().rev() {
                v.push(Lap { n: format!("Lap {}", i + 1).into(), t: fmt_sw(*l).into(), color: if i == best { 1 } else if i == worst { 2 } else { 0 } });
            }
            ui.set_laps(ModelRc::from(Rc::new(VecModel::from(v))));
        }
    };
    let show_laps = Rc::new(show_laps);
    ui.on_sw_start_stop({
        let w = ui.as_weak();
        let sw = sw.clone();
        let t = sw_timer.clone();
        let laps = show_laps.clone();
        move || {
            let Some(ui) = w.upgrade() else { return };
            let mut s = sw.borrow_mut();
            if let Some(st) = s.start.take() {
                s.acc += st.elapsed();
                t.stop();
                ui.set_sw_running(false);
                ui.set_sw_time(fmt_sw(s.acc).into());
            } else {
                s.start = Some(Instant::now());
                ui.set_sw_running(true);
                let w = w.clone();
                let sw = sw.clone();
                let laps = laps.clone();
                let mut n = 0u32;
                t.start(slint::TimerMode::Repeated, Duration::from_millis(70), move || {
                    if let Some(ui) = w.upgrade() {
                        ui.set_sw_time(fmt_sw(sw.borrow().elapsed()).into());
                        n += 1;
                        if n % 7 == 0 {
                            laps();
                        }
                    }
                });
            }
            drop(s);
            laps();
        }
    });
    ui.on_sw_lap_reset({
        let w = ui.as_weak();
        let sw = sw.clone();
        let laps = show_laps.clone();
        move || {
            let Some(ui) = w.upgrade() else { return };
            let mut s = sw.borrow_mut();
            if s.start.is_some() {
                let e = s.elapsed();
                let l = e - s.lap_start;
                s.laps.push(l);
                s.lap_start = e;
            } else {
                *s = Sw::default();
                ui.set_sw_time(fmt_sw(Duration::ZERO).into());
            }
            drop(s);
            laps();
        }
    });

    // ---- timer
    let tm = Rc::new(RefCell::new(Tmr::default()));
    let tm_timer = Rc::new(slint::Timer::default());
    let tick_timer = {
        let w = ui.as_weak();
        let tm = tm.clone();
        let ringing = ringing.clone();
        let tt = tm_timer.clone();
        move || {
            let Some(ui) = w.upgrade() else { return };
            let s = tm.borrow();
            let left = s.end.map(|e| e.saturating_duration_since(Instant::now())).unwrap_or(s.remaining);
            ui.set_t_left(fmt_left((left.as_millis() as i64 + 999) / 1000).into());
            ui.set_t_frac(if s.total.as_millis() > 0 { left.as_millis() as f32 / s.total.as_millis() as f32 } else { 0.0 });
            if s.end.is_some() && left.is_zero() {
                drop(s);
                *tm.borrow_mut() = Tmr::default();
                tt.stop();
                ui.set_t_state(0);
                ui.set_ringing("Timer Done".into());
                ringing.store(true, Ordering::SeqCst);
                ring(ringing.clone());
            }
        }
    };
    let tick_timer = Rc::new(tick_timer);
    ui.on_timer_start({
        let w = ui.as_weak();
        let tm = tm.clone();
        let tt = tm_timer.clone();
        let tick = tick_timer.clone();
        move || {
            let Some(ui) = w.upgrade() else { return };
            {
                let mut s = tm.borrow_mut();
                if ui.get_t_state() == 0 {
                    s.total = Duration::from_secs((ui.get_t_h() * 3600 + ui.get_t_m() * 60 + ui.get_t_s()) as u64);
                    s.remaining = s.total;
                }
                s.end = Some(Instant::now() + s.remaining);
                let end_local = time::tm_from_unix(time::unix_now() + s.remaining.as_secs() as i64 + time::offset_mins() as i64 * 60);
                ui.set_t_ends(end_local.time_str(h24(), false).into());
            }
            ui.set_t_state(1);
            let tick = tick.clone();
            tt.start(slint::TimerMode::Repeated, Duration::from_millis(250), move || tick());
            tick_timer_now(&ui);
        }
    });
    fn tick_timer_now(_ui: &AppWindow) {}
    ui.on_timer_pause({
        let w = ui.as_weak();
        let tm = tm.clone();
        let tt = tm_timer.clone();
        move || {
            let Some(ui) = w.upgrade() else { return };
            let mut s = tm.borrow_mut();
            if let Some(e) = s.end.take() {
                s.remaining = e.saturating_duration_since(Instant::now());
            }
            tt.stop();
            ui.set_t_state(2);
        }
    });
    ui.on_timer_cancel({
        let w = ui.as_weak();
        let tm = tm.clone();
        let tt = tm_timer.clone();
        move || {
            *tm.borrow_mut() = Tmr::default();
            tt.stop();
            if let Some(ui) = w.upgrade() {
                ui.set_t_state(0);
            }
        }
    });

    // world clock: refresh at each minute (cheap)
    let minute = slint::Timer::default();
    {
        let r = refresh_cities.clone();
        minute.start(slint::TimerMode::Repeated, Duration::from_secs(15), move || r());
    }
    tkit::report_startup("clock", t0);
    ui.run().unwrap();
    ringing.store(false, Ordering::SeqCst);
}
