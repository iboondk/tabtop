// Notes: plain-text notes stored as files in ~/Notes (first line = title). Autosaves.
slint::include_modules!();

use slint::{ComponentHandle, ModelRc, VecModel};
use std::cell::RefCell;
use std::path::{Path, PathBuf};
use std::rc::Rc;
use std::time::{Duration, SystemTime};
use tkit::time;

fn dir() -> PathBuf {
    let home = std::env::var("HOME").unwrap_or_else(|_| "/root".into());
    let d = Path::new(&home).join("Notes");
    let _ = std::fs::create_dir_all(&d);
    d
}

fn mtime(p: &Path) -> i64 {
    std::fs::metadata(p).and_then(|m| m.modified()).ok().and_then(|t| t.duration_since(SystemTime::UNIX_EPOCH).ok()).map(|d| d.as_secs() as i64).unwrap_or(0)
}

fn short_date(t: i64) -> String {
    let off = time::offset_mins() as i64 * 60;
    let tm = time::tm_from_unix(t + off);
    let now = time::now_local();
    if tm.year == now.year && tm.month == now.month && tm.day == now.day {
        tm.time_str(tkit::sys::state_get("clock24").as_deref() != Some("0"), false)
    } else {
        format!("{}/{}/{:02}", tm.day, tm.month, tm.year % 100)
    }
}

fn long_date(t: i64) -> String {
    let tm = time::tm_from_unix(t + time::offset_mins() as i64 * 60);
    format!("{} {} {} at {}", tm.day, time::MONTHS[(tm.month - 1) as usize], tm.year, tm.time_str(true, false))
}

fn title_of(body: &str) -> String {
    body.lines().map(str::trim).find(|l| !l.is_empty()).unwrap_or("New Note").chars().take(80).collect()
}

struct State {
    files: Vec<(PathBuf, i64)>,
    current: Option<PathBuf>,
    dirty: bool,
}

fn load_list(ui: &AppWindow, st: &mut State) {
    let filt = ui.get_search().to_lowercase();
    let mut files: Vec<(PathBuf, i64)> = std::fs::read_dir(dir())
        .map(|d| d.flatten().map(|e| e.path()).filter(|p| p.extension().map(|e| e == "txt").unwrap_or(false)).map(|p| { let t = mtime(&p); (p, t) }).collect())
        .unwrap_or_default();
    files.sort_by(|a, b| b.1.cmp(&a.1));
    let mut notes = vec![];
    let mut kept = vec![];
    for (p, t) in files {
        let body = std::fs::read_to_string(&p).unwrap_or_default();
        if !filt.is_empty() && !body.to_lowercase().contains(&filt) {
            continue;
        }
        let title = title_of(&body);
        let preview: String = body.lines().map(str::trim).filter(|l| !l.is_empty()).nth(1).unwrap_or("No additional text").chars().take(80).collect();
        notes.push(Note { path: p.to_string_lossy().to_string().into(), title: title.into(), preview: preview.into(), date: short_date(t).into() });
        kept.push((p, t));
    }
    let cur = st.current.as_ref().and_then(|c| kept.iter().position(|(p, _)| p == c)).map(|i| i as i32).unwrap_or(-1);
    st.files = kept;
    ui.set_notes(ModelRc::from(Rc::new(VecModel::from(notes))));
    ui.set_current(cur);
}

fn save(ui: &AppWindow, st: &mut State) {
    if !st.dirty {
        return;
    }
    if let Some(p) = &st.current {
        let body = ui.get_body().to_string();
        if body.trim().is_empty() {
            let _ = std::fs::remove_file(p);
        } else {
            let _ = std::fs::write(p, body);
        }
        ui.set_edited_date(long_date(time::unix_now()).into());
    }
    st.dirty = false;
}

fn open(ui: &AppWindow, st: &mut State, p: PathBuf) {
    save(ui, st);
    ui.set_body(std::fs::read_to_string(&p).unwrap_or_default().into());
    ui.set_edited_date(long_date(mtime(&p)).into());
    st.current = Some(p);
    load_list(ui, st);
}

fn main() {
    let t0 = std::time::Instant::now();
    tkit::init_sized("Notes", "notes", 920, 600).expect("display");
    let ui = AppWindow::new().unwrap();
    tkit::theme_setup!(ui, Theme);
    let st = Rc::new(RefCell::new(State { files: vec![], current: None, dirty: false }));
    load_list(&ui, &mut st.borrow_mut());
    let first = st.borrow().files.first().map(|f| f.0.clone());
    if let Some(p) = first {
        open(&ui, &mut st.borrow_mut(), p);
    }

    ui.on_select({
        let w = ui.as_weak();
        let st = st.clone();
        move |i| {
            let Some(ui) = w.upgrade() else { return };
            let p = st.borrow().files.get(i as usize).map(|f| f.0.clone());
            if let Some(p) = p {
                open(&ui, &mut st.borrow_mut(), p);
            }
        }
    });
    ui.on_new_note({
        let w = ui.as_weak();
        let st = st.clone();
        move || {
            let Some(ui) = w.upgrade() else { return };
            let mut s = st.borrow_mut();
            save(&ui, &mut s);
            let name = format!("note-{}.txt", time::unix_now());
            let p = dir().join(name);
            let _ = std::fs::write(&p, "New Note\n");
            ui.set_search("".into());
            s.current = Some(p.clone());
            ui.set_body("New Note\n".into());
            ui.set_edited_date(long_date(time::unix_now()).into());
            load_list(&ui, &mut s);
            ui.invoke_focus_editor();
        }
    });
    ui.on_delete_note({
        let w = ui.as_weak();
        let st = st.clone();
        move || {
            let Some(ui) = w.upgrade() else { return };
            let mut s = st.borrow_mut();
            if let Some(p) = s.current.take() {
                tkit::sys::move_to_trash(&p);
            }
            s.dirty = false;
            ui.set_body("".into());
            load_list(&ui, &mut s);
            let first = s.files.first().map(|f| f.0.clone());
            drop(s);
            if let Some(p) = first {
                open(&ui, &mut st.borrow_mut(), p);
            } else {
                ui.set_edited_date("".into());
            }
        }
    });
    // autosave 1 s after the last edit
    let save_timer = Rc::new(slint::Timer::default());
    ui.on_text_changed({
        let w = ui.as_weak();
        let st = st.clone();
        let save_timer = save_timer.clone();
        move |_| {
            st.borrow_mut().dirty = true;
            let w = w.clone();
            let st = st.clone();
            save_timer.start(slint::TimerMode::SingleShot, Duration::from_millis(1000), move || {
                if let Some(ui) = w.upgrade() {
                    let mut s = st.borrow_mut();
                    save(&ui, &mut s);
                    load_list(&ui, &mut s);
                }
            });
        }
    });
    ui.on_search_changed({
        let w = ui.as_weak();
        let st = st.clone();
        move |_| {
            if let Some(ui) = w.upgrade() {
                load_list(&ui, &mut st.borrow_mut());
            }
        }
    });
    {
        let w = ui.as_weak();
        tkit::on_shortcut(move |c| {
            let Some(ui) = w.upgrade() else { return false };
            if c == 'n' { ui.invoke_new_note(); true } else { false }
        });
    }
    tkit::report_startup("notes", t0);
    ui.run().unwrap();
    // final save on close
    save(&ui, &mut st.borrow_mut());
}
