// Calendar: month grid and simple local events (~/.config/tabletos/calendar.txt), no sync.
slint::include_modules!();

use slint::{ComponentHandle, ModelRc, VecModel};
use std::cell::RefCell;
use std::path::PathBuf;
use std::rc::Rc;
use tkit::time::{self, days_in_month, weekday, MONTHS, DAYS};

#[derive(Clone)]
struct E {
    date: (i32, i32, i32),
    mins: Option<i32>, // None = all day
    title: String,
}

fn file() -> PathBuf {
    let d = PathBuf::from(std::env::var("HOME").unwrap_or_else(|_| "/root".into())).join(".config/tabletos");
    let _ = std::fs::create_dir_all(&d);
    d.join("calendar.txt")
}

fn load() -> Vec<E> {
    std::fs::read_to_string(file()).unwrap_or_default().lines().filter_map(|l| {
        let mut it = l.splitn(3, ' ');
        let d: Vec<i32> = it.next()?.split('-').filter_map(|x| x.parse().ok()).collect();
        let t = it.next()?;
        let title = it.next().unwrap_or("").to_string();
        if d.len() != 3 { return None; }
        let mins = t.split_once(':').and_then(|(h, m)| Some(h.parse::<i32>().ok()? * 60 + m.parse::<i32>().ok()?));
        Some(E { date: (d[0], d[1], d[2]), mins, title })
    }).collect()
}

fn save(v: &[E]) {
    let s: String = v.iter().map(|e| format!("{:04}-{:02}-{:02} {} {}\n", e.date.0, e.date.1, e.date.2, e.mins.map(|m| format!("{:02}:{:02}", m / 60, m % 60)).unwrap_or_else(|| "allday".into()), e.title.replace('\n', " "))).collect();
    let _ = std::fs::write(file(), s);
}

struct St {
    y: i32,
    m: i32,
    sel: (i32, i32, i32),
    cells: Vec<(i32, i32, i32)>,
    events: Vec<E>,
    shown: Vec<usize>,
}

fn refresh(ui: &AppWindow, st: &mut St) {
    let today = time::now_local();
    let first_wd = weekday(st.y, st.m, 1);
    let (py, pm) = if st.m == 1 { (st.y - 1, 12) } else { (st.y, st.m - 1) };
    let (ny, nm) = if st.m == 12 { (st.y + 1, 1) } else { (st.y, st.m + 1) };
    let pdays = days_in_month(py, pm);
    let mut cells = vec![];
    for i in 0..42 {
        let d = i - first_wd + 1;
        let c = if d < 1 { (py, pm, pdays + d) } else if d > days_in_month(st.y, st.m) { (ny, nm, d - days_in_month(st.y, st.m)) } else { (st.y, st.m, d) };
        cells.push(c);
    }
    let days: Vec<Day> = cells.iter().map(|&(y, m, d)| Day {
        n: d,
        month_offset: if (y, m) == (st.y, st.m) { 0 } else { 1 },
        today: (y, m, d) == (today.year, today.month, today.day),
        selected: (y, m, d) == st.sel,
        events: st.events.iter().filter(|e| e.date == (y, m, d)).count() as i32,
    }).collect();
    st.cells = cells;
    ui.set_days(ModelRc::from(Rc::new(VecModel::from(days))));
    ui.set_month_title(MONTHS[(st.m - 1) as usize].into());
    ui.set_year_title(st.y.to_string().into());
    let (y, m, d) = st.sel;
    ui.set_sel_title(format!("{}, {} {} {}", DAYS[weekday(y, m, d) as usize], d, MONTHS[(m - 1) as usize], y).into());
    let mut idx: Vec<usize> = (0..st.events.len()).filter(|&i| st.events[i].date == st.sel).collect();
    idx.sort_by_key(|&i| st.events[i].mins.unwrap_or(-1));
    let h24 = tkit::sys::state_get("clock24").as_deref() != Some("0");
    let evs: Vec<Ev> = idx.iter().map(|&i| {
        let e = &st.events[i];
        Ev {
            time: e.mins.map(|mm| time::Tm { hour: mm / 60, min: mm % 60, ..Default::default() }.time_str(h24, false)).unwrap_or_else(|| "All-day".into()).into(),
            title: e.title.clone().into(),
            id: i as i32,
        }
    }).collect();
    st.shown = idx;
    ui.set_events(ModelRc::from(Rc::new(VecModel::from(evs))));
}

fn main() {
    let t0 = std::time::Instant::now();
    tkit::init_sized("Calendar", "calendar", 960, 640).expect("display");
    let ui = AppWindow::new().unwrap();
    tkit::theme_setup!(ui, Theme);
    let t = time::now_local();
    let st = Rc::new(RefCell::new(St { y: t.year, m: t.month, sel: (t.year, t.month, t.day), cells: vec![], events: load(), shown: vec![] }));
    refresh(&ui, &mut st.borrow_mut());
    macro_rules! cb {
        ($n:ident, |$ui:ident, $s:ident $(, $a:ident)*| $b:block) => {{
            let w = ui.as_weak();
            let st = st.clone();
            ui.$n(move |$($a),*| {
                let Some($ui) = w.upgrade() else { return };
                let mut g = st.borrow_mut();
                let $s = &mut *g;
                $b
                refresh(&$ui, $s);
            });
        }};
    }
    cb!(on_shift, |ui, s, d| {
        s.m += d;
        if s.m < 1 { s.m = 12; s.y -= 1; }
        if s.m > 12 { s.m = 1; s.y += 1; }
        let _ = &ui;
    });
    cb!(on_today, |ui, s| {
        let t = time::now_local();
        s.y = t.year;
        s.m = t.month;
        s.sel = (t.year, t.month, t.day);
        let _ = &ui;
    });
    cb!(on_pick, |ui, s, i| {
        if let Some(&c) = s.cells.get(i as usize) {
            s.sel = c;
            if (c.0, c.1) != (s.y, s.m) {
                s.y = c.0;
                s.m = c.1;
            }
        }
        let _ = &ui;
    });
    cb!(on_add_event, |ui, s, title, h, m, all| {
        s.events.push(E { date: s.sel, mins: if all { None } else { Some(h * 60 + m) }, title: title.to_string() });
        save(&s.events);
        let _ = &ui;
    });
    cb!(on_delete_event, |ui, s, id| {
        if (id as usize) < s.events.len() {
            s.events.remove(id as usize);
            save(&s.events);
        }
        let _ = &ui;
    });
    tkit::report_startup("calendar", t0);
    ui.run().unwrap();
}
