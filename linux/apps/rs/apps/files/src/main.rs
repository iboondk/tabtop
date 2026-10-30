// Files: file browser with places, grid/list views, select mode, copy/move/rename/trash.
slint::include_modules!();

use slint::{ComponentHandle, Model, ModelRc, SharedString, VecModel};
use std::cell::RefCell;
use std::path::{Path, PathBuf};
use std::rc::Rc;
use std::time::{Duration, SystemTime};
use tkit::sys::{self, background, human_bytes};
use tkit::time;

fn home() -> PathBuf {
    PathBuf::from(std::env::var("HOME").unwrap_or_else(|_| "/root".into()))
}

fn trash() -> PathBuf {
    home().join(".Trash")
}

pub fn kind_of(p: &Path, dir: bool) -> &'static str {
    if dir {
        return "folder";
    }
    let e = p.extension().map(|e| e.to_string_lossy().to_lowercase()).unwrap_or_default();
    match e.as_str() {
        "png" | "jpg" | "jpeg" | "gif" | "bmp" | "webp" | "tif" | "tiff" | "ico" | "xpm" | "pnm" | "ppm" | "svg" => "image",
        "mp3" | "ogg" | "oga" | "wav" | "flac" | "m4a" | "aac" | "opus" => "audio",
        "mp4" | "mkv" | "webm" | "avi" | "mov" => "video",
        "pdf" | "epub" | "xps" | "cbz" => "pdf",
        "zip" | "tar" | "gz" | "xz" | "bz2" | "zst" | "apk" | "7z" => "archive",
        "txt" | "md" | "log" | "conf" | "cfg" | "ini" | "json" | "xml" | "html" | "htm" | "css" | "js" | "py" | "sh" | "c" | "h" | "rs" | "toml"
        | "yaml" | "yml" | "csv" | "rc" | "desktop" => "text",
        _ => "other",
    }
}

fn fmt_date(t: i64) -> String {
    let tm = time::tm_from_unix(t + time::offset_mins() as i64 * 60);
    let now = time::now_local();
    if tm.year == now.year && tm.month == now.month && tm.day == now.day {
        format!("Today {}", tm.time_str(true, false))
    } else {
        format!("{} {} {}", tm.day, &time::MONTHS[(tm.month - 1) as usize][..3], tm.year)
    }
}

fn looks_text(p: &Path) -> bool {
    let Ok(mut f) = std::fs::File::open(p) else { return false };
    let mut buf = [0u8; 2048];
    let n = std::io::Read::read(&mut f, &mut buf).unwrap_or(0);
    n == 0 || (!buf[..n].contains(&0) && std::str::from_utf8(&buf[..n.min(2000)]).is_ok())
}

fn unique(dir: &Path, name: &str) -> PathBuf {
    let mut p = dir.join(name);
    if !p.exists() {
        return p;
    }
    let (stem, ext) = match name.rsplit_once('.') {
        Some((s, e)) if !s.is_empty() => (s.to_string(), format!(".{e}")),
        _ => (name.to_string(), String::new()),
    };
    let mut i = 2;
    while p.exists() {
        p = dir.join(format!("{stem} {i}{ext}"));
        i += 1;
    }
    p
}

struct St {
    cwd: PathBuf,
    history: Vec<PathBuf>,
    entries: Vec<(PathBuf, bool)>,
    clip: Vec<PathBuf>,
    clip_move: bool,
    renaming: Option<PathBuf>,
}

fn list(ui: &AppWindow, st: &mut St) {
    let hidden = ui.get_show_hidden();
    let mut v: Vec<(PathBuf, bool, u64, i64)> = vec![];
    match std::fs::read_dir(&st.cwd) {
        Ok(rd) => {
            for e in rd.flatten() {
                let name = e.file_name().to_string_lossy().to_string();
                if !hidden && name.starts_with('.') {
                    continue;
                }
                let p = e.path();
                let md = std::fs::metadata(&p).ok();
                let dir = md.as_ref().map(|m| m.is_dir()).unwrap_or(false);
                let size = md.as_ref().map(|m| m.len()).unwrap_or(0);
                let mt = md.and_then(|m| m.modified().ok()).and_then(|t| t.duration_since(SystemTime::UNIX_EPOCH).ok()).map(|d| d.as_secs() as i64).unwrap_or(0);
                v.push((p, dir, size, mt));
            }
        }
        Err(e) => ui.set_toast(format!("Can’t read folder: {e}").into()),
    }
    v.sort_by(|a, b| b.1.cmp(&a.1).then(a.0.file_name().unwrap_or_default().to_ascii_lowercase().cmp(&b.0.file_name().unwrap_or_default().to_ascii_lowercase())));
    let items: Vec<FileItem> = v
        .iter()
        .map(|(p, dir, size, mt)| {
            let n = if *dir { std::fs::read_dir(p).map(|d| d.count()).unwrap_or(0) } else { 0 };
            FileItem {
                name: p.file_name().map(|n| n.to_string_lossy().to_string()).unwrap_or_else(|| "/".into()).into(),
                path: p.to_string_lossy().to_string().into(),
                dir: *dir,
                kind: kind_of(p, *dir).into(),
                size: human_bytes(*size).into(),
                date: if *dir { format!("{n} item{}", if n == 1 { "" } else { "s" }).into() } else { fmt_date(*mt).into() },
                selected: false,
            }
        })
        .collect();
    st.entries = v.into_iter().map(|(p, d, _, _)| (p, d)).collect();
    ui.set_items(ModelRc::from(Rc::new(VecModel::from(items))));
    ui.set_sel_count(0);
    ui.set_cwd(st.cwd.to_string_lossy().to_string().into());
    let title = if st.cwd == home() {
        home().file_name().map(|n| n.to_string_lossy().to_string()).unwrap_or_else(|| "Home".into())
    } else if st.cwd == trash() {
        "Trash".to_string()
    } else if st.cwd == Path::new("/") {
        "Storage".to_string()
    } else {
        st.cwd.file_name().map(|n| n.to_string_lossy().to_string()).unwrap_or_default()
    };
    ui.set_cwd_title(title.into());
    ui.set_in_trash(st.cwd == trash());
    ui.set_can_back(!st.history.is_empty());
    // storage bar
    if let Some((t, f)) = statvfs("/") {
        ui.set_storage_frac(if t > 0 { (t - f) as f32 / t as f32 } else { 0.0 });
        ui.set_storage_text(format!("{} free of {}", human_bytes(f), human_bytes(t)).into());
    }
}

fn statvfs(path: &str) -> Option<(u64, u64)> {
    let c = std::ffi::CString::new(path).ok()?;
    let mut s: libc::statvfs = unsafe { std::mem::zeroed() };
    if unsafe { libc::statvfs(c.as_ptr(), &mut s) } != 0 {
        return None;
    }
    Some((s.f_blocks as u64 * s.f_frsize as u64, s.f_bavail as u64 * s.f_frsize as u64))
}

fn go(ui: &AppWindow, st: &mut St, p: PathBuf, push: bool) {
    if push && p != st.cwd {
        let old = std::mem::replace(&mut st.cwd, p);
        st.history.push(old);
    } else {
        st.cwd = p;
    }
    ui.set_selecting(false);
    list(ui, st);
}

fn selected(ui: &AppWindow, st: &St) -> Vec<PathBuf> {
    ui.get_items().iter().enumerate().filter(|(_, f)| f.selected).filter_map(|(i, _)| st.entries.get(i).map(|e| e.0.clone())).collect()
}

fn toast(ui: &AppWindow, msg: String) {
    ui.set_toast(msg.clone().into());
    let w = ui.as_weak();
    slint::Timer::single_shot(Duration::from_millis(2500), move || {
        if let Some(ui) = w.upgrade() {
            if ui.get_toast().as_str() == msg {
                ui.set_toast("".into());
            }
        }
    });
}

fn main() {
    let t0 = std::time::Instant::now();
    tkit::init_sized("Finder", "files", 980, 620).expect("display");
    let ui = AppWindow::new().unwrap();
    tkit::theme_setup!(ui, Theme);
    let h = home();
    for d in ["Documents", "Downloads", "Pictures", "Music", "Notes", ".Trash"] {
        let _ = std::fs::create_dir_all(h.join(d));
    }
    let places = vec![
        Place { title: "Home".into(), path: h.to_string_lossy().to_string().into(), icon: "home".into() },
        Place { title: "Documents".into(), path: h.join("Documents").to_string_lossy().to_string().into(), icon: "doc".into() },
        Place { title: "Downloads".into(), path: h.join("Downloads").to_string_lossy().to_string().into(), icon: "download".into() },
        Place { title: "Pictures".into(), path: h.join("Pictures").to_string_lossy().to_string().into(), icon: "image".into() },
        Place { title: "Music".into(), path: h.join("Music").to_string_lossy().to_string().into(), icon: "music".into() },
        Place { title: "Storage".into(), path: "/".into(), icon: "drive".into() },
        Place { title: "Trash".into(), path: trash().to_string_lossy().to_string().into(), icon: "trash".into() },
    ];
    ui.set_places(ModelRc::from(Rc::new(VecModel::from(places))));
    let start = std::env::args().nth(1).map(PathBuf::from).filter(|p| p.is_dir()).unwrap_or_else(home);
    let st = Rc::new(RefCell::new(St { cwd: start, history: vec![], entries: vec![], clip: vec![], clip_move: false, renaming: None }));
    list(&ui, &mut st.borrow_mut());

    macro_rules! cb {
        ($name:ident, |$ui:ident, $st:ident $(, $arg:ident)*| $body:block) => {{
            let w = ui.as_weak();
            let st = st.clone();
            ui.$name(move |$($arg),*| {
                let Some($ui) = w.upgrade() else { return };
                let mut guard = st.borrow_mut();
                let $st = &mut *guard;
                $body
            });
        }};
    }

    cb!(on_open_place, |ui, st, p| { go(&ui, st, PathBuf::from(p.as_str()), true); });
    cb!(on_go_back, |ui, st| {
        if let Some(p) = st.history.pop() {
            go(&ui, st, p, false);
        }
    });
    cb!(on_go_up, |ui, st| {
        if let Some(p) = st.cwd.parent().map(Path::to_path_buf) {
            go(&ui, st, p, true);
        }
    });
    cb!(on_set_hidden, |ui, st, v| {
        ui.set_show_hidden(v);
        list(&ui, st);
    });
    cb!(on_activate, |ui, st, i| {
        let Some((p, dir)) = st.entries.get(i as usize).cloned() else { return };
        if dir {
            go(&ui, st, p, true);
            return;
        }
        let mut kind = kind_of(&p, false);
        if kind == "other" && looks_text(&p) {
            kind = "text";
        }
        let app = match kind {
            "image" => "photos",
            "audio" => "music",
            "pdf" => "preview",
            "text" => "texteditor",
            _ => "",
        };
        let runner = format!("/opt/apps/{app}/run");
        if app.is_empty() || !Path::new(&runner).exists() {
            ui.set_info_text(format!("There is no app on this tablet that can open “{}”.", p.file_name().unwrap_or_default().to_string_lossy()).into());
            return;
        }
        sys::spawn_detached(&format!("{} {}", runner, sys::shell_quote(&p.to_string_lossy())));
        toast(&ui, format!("Opening {}…", p.file_name().unwrap_or_default().to_string_lossy()));
    });
    cb!(on_set_selecting, |ui, st, v| {
        ui.set_selecting(v);
        if !v {
            list(&ui, st);
        }
    });
    cb!(on_toggle_select, |ui, st, i| {
        let _ = &st;
        let items = ui.get_items();
        if let Some(mut f) = items.row_data(i as usize) {
            f.selected = !f.selected;
            items.set_row_data(i as usize, f);
        }
        ui.set_sel_count(items.iter().filter(|f| f.selected).count() as i32);
    });
    cb!(on_new_folder, |ui, st| {
        st.renaming = None;
        ui.set_name_sheet_title("New Folder".into());
        ui.set_name_text("untitled folder".into());
        ui.set_name_sheet(true);
    });
    cb!(on_rename, |ui, st| {
        let sel = selected(&ui, st);
        if let Some(p) = sel.first() {
            ui.set_name_sheet_title("Rename".into());
            ui.set_name_text(p.file_name().unwrap_or_default().to_string_lossy().to_string().into());
            st.renaming = Some(p.clone());
            ui.set_name_sheet(true);
        }
    });
    cb!(on_name_done, |ui, st, name| {
        let name = name.trim().replace('/', "-");
        if name.is_empty() {
            return;
        }
        if let Some(old) = st.renaming.take() {
            let new = old.with_file_name(&name);
            if new.exists() && new != old {
                toast(&ui, format!("“{name}” already exists"));
            } else if let Err(e) = std::fs::rename(&old, &new) {
                toast(&ui, format!("Rename failed: {e}"));
            }
        } else {
            let p = unique(&st.cwd, &name);
            if let Err(e) = std::fs::create_dir(&p) {
                toast(&ui, format!("Could not create folder: {e}"));
            }
        }
        ui.set_selecting(false);
        list(&ui, st);
    });
    cb!(on_copy, |ui, st| {
        st.clip = selected(&ui, st);
        st.clip_move = false;
        ui.set_clip_label(format!("Copy {} item(s)", st.clip.len()).into());
        ui.set_selecting(false);
        list(&ui, st);
        toast(&ui, format!("{} item(s) ready — open the destination and tap Paste Here", st.clip.len()));
    });
    cb!(on_cut, |ui, st| {
        st.clip = selected(&ui, st);
        st.clip_move = true;
        ui.set_clip_label(format!("Move {} item(s)", st.clip.len()).into());
        ui.set_selecting(false);
        list(&ui, st);
        toast(&ui, format!("{} item(s) ready — open the destination and tap Paste Here", st.clip.len()));
    });
    cb!(on_cancel_clip, |ui, st| {
        st.clip.clear();
        ui.set_clip_label("".into());
    });
    {
        let w = ui.as_weak();
        let st2 = st.clone();
        ui.on_paste(move || {
            let Some(ui) = w.upgrade() else { return };
            let (clip, mv, dest) = {
                let s = st2.borrow();
                (s.clip.clone(), s.clip_move, s.cwd.clone())
            };
            st2.borrow_mut().clip.clear();
            ui.set_clip_label("".into());
            toast(&ui, format!("{} {} item(s)…", if mv { "Moving" } else { "Copying" }, clip.len()));
            let w = w.clone();
            let st3 = st2.clone();
            background(
                move || {
                    let mut errs = 0;
                    for src in &clip {
                        let name = src.file_name().unwrap_or_default().to_string_lossy().to_string();
                        if src.parent() == Some(dest.as_path()) && mv {
                            continue;
                        }
                        if dest.starts_with(src) {
                            errs += 1;
                            continue;
                        }
                        let target = unique(&dest, &name);
                        let ok = if mv {
                            std::fs::rename(src, &target).is_ok() || sys::run(&["mv", &src.to_string_lossy(), &target.to_string_lossy()]).0
                        } else {
                            sys::run(&["cp", "-a", &src.to_string_lossy(), &target.to_string_lossy()]).0
                        };
                        if !ok {
                            errs += 1;
                        }
                    }
                    (clip.len(), errs)
                },
                move |(n, errs)| {
                    if let Some(ui) = w.upgrade() {
                        list(&ui, &mut st3.borrow_mut());
                        toast(&ui, if errs == 0 { format!("Done ({n} item(s))") } else { format!("{errs} item(s) failed") });
                    }
                },
            );
        });
    }
    cb!(on_delete, |ui, st| {
        let sel = selected(&ui, st);
        let in_trash = st.cwd == trash();
        let mut fails = 0;
        for p in &sel {
            let ok = if in_trash {
                if p.is_dir() { std::fs::remove_dir_all(p).is_ok() } else { std::fs::remove_file(p).is_ok() }
            } else {
                sys::move_to_trash(p)
            };
            if !ok {
                fails += 1;
            }
        }
        ui.set_selecting(false);
        list(&ui, st);
        toast(&ui, if fails == 0 { format!("{} item(s) {}", sel.len(), if in_trash { "deleted" } else { "moved to Trash" }) } else { format!("{fails} item(s) could not be deleted") });
    });
    cb!(on_empty_trash, |ui, st| {
        let mut n = 0;
        if let Ok(rd) = std::fs::read_dir(trash()) {
            for e in rd.flatten() {
                let p = e.path();
                let _ = if p.is_dir() { std::fs::remove_dir_all(&p) } else { std::fs::remove_file(&p) };
                n += 1;
            }
        }
        list(&ui, st);
        toast(&ui, format!("Emptied Trash ({n} item(s))"));
    });
    let _ = SharedString::default();
    {
        let w = ui.as_weak();
        tkit::on_shortcut(move |c| {
            let Some(ui) = w.upgrade() else { return false };
            match c {
                'n' => ui.invoke_new_folder(),
                'c' if ui.get_selecting() => ui.invoke_copy(),
                'x' if ui.get_selecting() => ui.invoke_cut(),
                'v' if ui.get_clip_label() != "" => ui.invoke_paste(),
                _ => return false,
            }
            true
        });
    }
    tkit::report_startup("files", t0);
    ui.run().unwrap();
}
