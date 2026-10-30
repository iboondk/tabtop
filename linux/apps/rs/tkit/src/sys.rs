//! Small system helpers shared by the apps.
use std::process::{Command, Stdio};

pub const STATE_DIR: &str = "/root/ui/state";

/// The appearance flag shared by shell and apps: /root/ui/state/appearance = "dark" | "light".
pub fn dark_mode() -> bool {
    std::env::var("TK_DARK").map(|v| v == "1").unwrap_or_else(|_| {
        read(&format!("{STATE_DIR}/appearance")).map(|s| s.trim() == "dark").unwrap_or(false)
    })
}

pub fn set_dark_mode(dark: bool) {
    let _ = std::fs::create_dir_all(STATE_DIR);
    let _ = std::fs::write(format!("{STATE_DIR}/appearance"), if dark { "dark\n" } else { "light\n" });
}

pub fn state_get(name: &str) -> Option<String> {
    read(&format!("{STATE_DIR}/{name}")).map(|s| s.trim().to_string())
}

pub fn state_set(name: &str, v: &str) {
    let _ = std::fs::create_dir_all(STATE_DIR);
    let _ = std::fs::write(format!("{STATE_DIR}/{name}"), format!("{v}\n"));
}

pub fn read(path: &str) -> Option<String> {
    std::fs::read_to_string(path).ok()
}

pub fn read_int(path: &str) -> Option<i64> {
    read(path).and_then(|s| s.trim().parse().ok())
}

/// /sys is partly hidden inside the chroot; init's root still sees the real one.
pub fn sysfs(rel: &str) -> String {
    let rel = rel.trim_start_matches('/');
    let real = format!("/proc/1/root/sys/{rel}");
    if std::path::Path::new(&real).exists() {
        real
    } else {
        format!("/sys/{rel}")
    }
}

/// Run a shell command and return stdout (empty on failure).
pub fn sh(cmd: &str) -> String {
    Command::new("/bin/sh")
        .arg("-c")
        .arg(cmd)
        .stdin(Stdio::null())
        .stderr(Stdio::null())
        .output()
        .map(|o| String::from_utf8_lossy(&o.stdout).into_owned())
        .unwrap_or_default()
}

/// Run a shell command, return (success, stdout+stderr).
pub fn sh_status(cmd: &str) -> (bool, String) {
    match Command::new("/bin/sh").arg("-c").arg(cmd).stdin(Stdio::null()).output() {
        Ok(o) => {
            let mut s = String::from_utf8_lossy(&o.stdout).into_owned();
            s.push_str(&String::from_utf8_lossy(&o.stderr));
            (o.status.success(), s)
        }
        Err(e) => (false, e.to_string()),
    }
}

/// Start a detached process (it outlives us; used to open files in other apps).
pub fn spawn_detached(cmd: &str) {
    let _ = Command::new("/bin/sh")
        .arg("-c")
        .arg(format!("setsid sh -c {} >/dev/null 2>&1 </dev/null &", shell_quote(cmd)))
        .spawn()
        .map(|mut c| c.wait());
}

pub fn shell_quote(s: &str) -> String {
    format!("'{}'", s.replace('\'', "'\\''"))
}

thread_local! {
    static PENDING: std::cell::RefCell<std::collections::HashMap<u64, Box<dyn std::any::Any>>> = Default::default();
}
static NEXT_JOB: std::sync::atomic::AtomicU64 = std::sync::atomic::AtomicU64::new(1);

/// Run `work` on a thread and call `done` with the result on the UI thread.
/// `done` may capture UI-thread-only values (Rc, component handles); it stays on this thread.
pub fn background<T: Send + 'static>(work: impl FnOnce() -> T + Send + 'static, done: impl FnOnce(T) + 'static) {
    let id = NEXT_JOB.fetch_add(1, std::sync::atomic::Ordering::SeqCst);
    let boxed: Box<dyn FnOnce(T)> = Box::new(done);
    PENDING.with(|p| p.borrow_mut().insert(id, Box::new(boxed)));
    std::thread::spawn(move || {
        let r = work();
        let _ = slint::invoke_from_event_loop(move || {
            let f = PENDING.with(|p| p.borrow_mut().remove(&id));
            if let Some(f) = f {
                if let Ok(f) = f.downcast::<Box<dyn FnOnce(T)>>() {
                    (*f)(r);
                }
            }
        });
    });
}

pub fn human_bytes(b: u64) -> String {
    let b = b as f64;
    if b >= 1e9 {
        format!("{:.1} GB", b / 1e9)
    } else if b >= 1e6 {
        format!("{:.1} MB", b / 1e6)
    } else if b >= 1e3 {
        format!("{:.0} KB", b / 1e3)
    } else {
        format!("{} B", b as u64)
    }
}

/// Own RSS in kB (for diagnostics).
pub fn self_rss_kb() -> u64 {
    read("/proc/self/status")
        .and_then(|s| s.lines().find(|l| l.starts_with("VmRSS:")).map(|l| l.split_whitespace().nth(1).unwrap_or("0").parse().unwrap_or(0)))
        .unwrap_or(0)
}

/// Run a program with arguments (no shell), return (success, stdout+stderr).
pub fn run(args: &[&str]) -> (bool, String) {
    match Command::new(args[0]).args(&args[1..]).stdin(Stdio::null()).output() {
        Ok(o) => {
            let mut s = String::from_utf8_lossy(&o.stdout).into_owned();
            s.push_str(&String::from_utf8_lossy(&o.stderr));
            (o.status.success(), s)
        }
        Err(e) => (false, e.to_string()),
    }
}

/// Text size multiplier chosen in Settings > Display (0.85 .. 1.3).
pub fn text_scale() -> f32 {
    state_get("text_scale").and_then(|s| s.parse().ok()).map(|v: f32| v.clamp(0.85, 1.3)).unwrap_or(1.0)
}

/// A short sine beep as a 16-bit mono 22.05 kHz WAV file.
pub fn beep_wav(freq: f32, secs: f32) -> Vec<u8> {
    let rate = 22050u32;
    let n = (rate as f32 * secs) as u32;
    let mut v = Vec::with_capacity(44 + n as usize * 2);
    let data_len = n * 2;
    v.extend_from_slice(b"RIFF");
    v.extend_from_slice(&(36 + data_len).to_le_bytes());
    v.extend_from_slice(b"WAVEfmt ");
    v.extend_from_slice(&16u32.to_le_bytes());
    v.extend_from_slice(&1u16.to_le_bytes());
    v.extend_from_slice(&1u16.to_le_bytes());
    v.extend_from_slice(&rate.to_le_bytes());
    v.extend_from_slice(&(rate * 2).to_le_bytes());
    v.extend_from_slice(&2u16.to_le_bytes());
    v.extend_from_slice(&16u16.to_le_bytes());
    v.extend_from_slice(b"data");
    v.extend_from_slice(&data_len.to_le_bytes());
    for i in 0..n {
        let t = i as f32 / rate as f32;
        let env = (1.0 - t / secs).max(0.0).min(t * 50.0);
        let s = (t * freq * std::f32::consts::TAU).sin() * env * 0.5;
        v.extend_from_slice(&((s * 32767.0) as i16).to_le_bytes());
    }
    v
}

/// Move a file or folder to ~/.Trash (same filesystem rename, falls back to copy+delete).
pub fn move_to_trash(p: &std::path::Path) -> bool {
    let home = std::env::var("HOME").unwrap_or_else(|_| "/root".into());
    let trash = std::path::Path::new(&home).join(".Trash");
    let _ = std::fs::create_dir_all(&trash);
    let name = p.file_name().map(|n| n.to_string_lossy().to_string()).unwrap_or_else(|| "item".into());
    let mut dest = trash.join(&name);
    let mut i = 1;
    while dest.exists() {
        dest = trash.join(format!("{name}.{i}"));
        i += 1;
    }
    if std::fs::rename(p, &dest).is_ok() {
        return true;
    }
    run(&["mv", &p.to_string_lossy(), &dest.to_string_lossy()]).0
}
