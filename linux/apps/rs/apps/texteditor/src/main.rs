// Text Editor: open/save plain text files, monospace + wrap toggles, font size.
slint::include_modules!();

use slint::{ComponentHandle, ModelRc, VecModel};
use std::cell::RefCell;
use std::path::PathBuf;
use std::rc::Rc;
use std::time::Duration;

struct St {
    path: Option<PathBuf>,
    dir: PathBuf,
}

fn home() -> PathBuf {
    PathBuf::from(std::env::var("HOME").unwrap_or_else(|_| "/root".into()))
}

fn toast(ui: &AppWindow, m: &str) {
    ui.set_toast(m.into());
    let w = ui.as_weak();
    slint::Timer::single_shot(Duration::from_millis(2200), move || {
        if let Some(ui) = w.upgrade() {
            ui.set_toast("".into());
        }
    });
}

fn load(ui: &AppWindow, st: &mut St, p: PathBuf) {
    match std::fs::metadata(&p) {
        Ok(m) if m.len() > 4 * 1024 * 1024 => {
            toast(ui, "File is too large (over 4 MB)");
            return;
        }
        Err(e) => {
            toast(ui, &format!("Can’t open: {e}"));
            return;
        }
        _ => {}
    }
    match std::fs::read(&p) {
        Ok(b) => {
            let s = String::from_utf8_lossy(&b).into_owned();
            ui.set_status(format!("{} · {} lines", p.parent().map(|d| d.display().to_string()).unwrap_or_default(), s.lines().count()).into());
            ui.set_text(s.into());
            ui.set_file_name(p.file_name().unwrap_or_default().to_string_lossy().to_string().into());
            ui.set_dirty(false);
            if let Some(d) = p.parent() {
                st.dir = d.to_path_buf();
            }
            st.path = Some(p);
        }
        Err(e) => toast(ui, &format!("Can’t open: {e}")),
    }
}

fn write(ui: &AppWindow, st: &mut St, p: PathBuf) {
    match std::fs::write(&p, ui.get_text().as_bytes()) {
        Ok(()) => {
            ui.set_dirty(false);
            ui.set_file_name(p.file_name().unwrap_or_default().to_string_lossy().to_string().into());
            ui.set_status(format!("Saved to {}", p.display()).into());
            st.path = Some(p);
        }
        Err(e) => toast(ui, &format!("Save failed: {e}")),
    }
}

fn fill_browser(ui: &AppWindow, st: &St) {
    let mut v: Vec<(String, bool)> = std::fs::read_dir(&st.dir)
        .map(|d| d.flatten().map(|e| (e.file_name().to_string_lossy().to_string(), e.path().is_dir())).filter(|(n, _)| !n.starts_with('.')).collect())
        .unwrap_or_default();
    v.sort_by(|a, b| b.1.cmp(&a.1).then(a.0.to_lowercase().cmp(&b.0.to_lowercase())));
    ui.set_entries(ModelRc::from(Rc::new(VecModel::from(v.into_iter().map(|(n, d)| Entry { name: n.into(), dir: d }).collect::<Vec<_>>()))));
    ui.set_browse_dir(st.dir.display().to_string().into());
}

fn main() {
    let t0 = std::time::Instant::now();
    tkit::init_sized("TextEdit", "texteditor", 860, 600).expect("display");
    let ui = AppWindow::new().unwrap();
    tkit::theme_setup!(ui, Theme);
    let docs = home().join("Documents");
    let _ = std::fs::create_dir_all(&docs);
    let st = Rc::new(RefCell::new(St { path: None, dir: docs }));
    if let Some(a) = std::env::args().nth(1) {
        let p = PathBuf::from(&a);
        if p.exists() {
            load(&ui, &mut st.borrow_mut(), p);
        } else {
            st.borrow_mut().path = Some(p.clone());
            ui.set_file_name(p.file_name().unwrap_or_default().to_string_lossy().to_string().into());
        }
    }
    ui.on_edited({
        let w = ui.as_weak();
        move || {
            if let Some(ui) = w.upgrade() {
                ui.set_dirty(true)
            }
        }
    });
    let do_new = {
        let w = ui.as_weak();
        let st = st.clone();
        move || {
            let Some(ui) = w.upgrade() else { return };
            ui.set_text("".into());
            ui.set_file_name("Untitled".into());
            ui.set_status("".into());
            ui.set_dirty(false);
            st.borrow_mut().path = None;
        }
    };
    let do_open = {
        let w = ui.as_weak();
        let st = st.clone();
        move || {
            let Some(ui) = w.upgrade() else { return };
            ui.set_saving(false);
            fill_browser(&ui, &st.borrow());
            ui.set_browser(true);
        }
    };
    ui.on_new_doc({
        let w = ui.as_weak();
        let f = do_new.clone();
        move || {
            let Some(ui) = w.upgrade() else { return };
            if ui.get_dirty() {
                ui.set_pending("new".into());
                ui.set_confirm_discard(true);
            } else {
                f()
            }
        }
    });
    ui.on_open_doc({
        let w = ui.as_weak();
        let f = do_open.clone();
        move || {
            let Some(ui) = w.upgrade() else { return };
            if ui.get_dirty() {
                ui.set_pending("open".into());
                ui.set_confirm_discard(true);
            } else {
                f()
            }
        }
    });
    ui.on_discard_confirmed({
        let w = ui.as_weak();
        move || {
            let Some(ui) = w.upgrade() else { return };
            ui.set_dirty(false);
            if ui.get_pending() == "new" {
                do_new()
            } else {
                do_open()
            }
        }
    });
    ui.on_browse({
        let w = ui.as_weak();
        let st = st.clone();
        move |name| {
            let Some(ui) = w.upgrade() else { return };
            let mut s = st.borrow_mut();
            if name == ".." {
                if let Some(p) = s.dir.parent() {
                    s.dir = p.to_path_buf();
                }
            } else {
                s.dir = s.dir.join(name.as_str());
            }
            fill_browser(&ui, &s);
        }
    });
    ui.on_pick({
        let w = ui.as_weak();
        let st = st.clone();
        move |name| {
            let Some(ui) = w.upgrade() else { return };
            ui.set_browser(false);
            let p = st.borrow().dir.join(name.as_str());
            load(&ui, &mut st.borrow_mut(), p);
        }
    });
    ui.on_save({
        let w = ui.as_weak();
        let st = st.clone();
        move || {
            let Some(ui) = w.upgrade() else { return };
            let p = st.borrow().path.clone();
            match p {
                Some(p) => write(&ui, &mut st.borrow_mut(), p),
                None => ui.invoke_save_as(),
            }
        }
    });
    ui.on_save_as({
        let w = ui.as_weak();
        let st = st.clone();
        move || {
            let Some(ui) = w.upgrade() else { return };
            ui.set_saving(true);
            let name = st.borrow().path.as_ref().and_then(|p| p.file_name()).map(|n| n.to_string_lossy().to_string()).unwrap_or_else(|| "Untitled.txt".into());
            ui.set_save_name(name.into());
            fill_browser(&ui, &st.borrow());
            ui.set_browser(true);
        }
    });
    ui.on_do_save_as({
        let w = ui.as_weak();
        let st = st.clone();
        move |name| {
            let Some(ui) = w.upgrade() else { return };
            ui.set_browser(false);
            let p = st.borrow().dir.join(name.replace('/', "-"));
            write(&ui, &mut st.borrow_mut(), p);
        }
    });
    {
        let w = ui.as_weak();
        tkit::on_shortcut(move |c| {
            let Some(ui) = w.upgrade() else { return false };
            match c {
                'n' => ui.invoke_new_doc(),
                'o' => ui.invoke_open_doc(),
                's' => ui.invoke_save(),
                _ => return false,
            }
            true
        });
    }
    tkit::report_startup("texteditor", t0);
    ui.run().unwrap();
}
