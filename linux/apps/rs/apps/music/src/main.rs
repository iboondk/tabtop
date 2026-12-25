// Music: library from ~/Music, decoding in Rust (symphonia) streamed to `aplay` as raw PCM.
slint::include_modules!();

use slint::{ComponentHandle, ModelRc, VecModel};
use std::cell::RefCell;
use std::io::Write;
use std::path::{Path, PathBuf};
use std::process::{Child, Command, Stdio};
use std::rc::Rc;
use std::sync::mpsc::{channel, Receiver, Sender, TryRecvError};
use std::time::{Duration, Instant};
use symphonia::core::audio::SampleBuffer;
use symphonia::core::codecs::{DecoderOptions, CODEC_TYPE_NULL};
use symphonia::core::formats::{FormatOptions, SeekMode, SeekTo};
use symphonia::core::io::MediaSourceStream;
use symphonia::core::meta::{MetadataOptions, StandardTagKey};
use symphonia::core::probe::Hint;
use symphonia::core::units::Time;

enum Cmd {
    Play(PathBuf),
    Pause(bool),
    Seek(f64),
    Volume(f32),
    Stop,
}

enum Ev {
    Pos(f64, f64),
    Finished,
    Error(String),
}

fn is_audio(p: &Path) -> bool {
    matches!(p.extension().map(|e| e.to_string_lossy().to_lowercase()).as_deref(), Some("mp3" | "ogg" | "oga" | "flac" | "wav"))
}

fn scan(dir: &Path, depth: u32, out: &mut Vec<PathBuf>) {
    let Ok(rd) = std::fs::read_dir(dir) else { return };
    let mut v: Vec<PathBuf> = rd.flatten().map(|e| e.path()).collect();
    v.sort();
    for p in v {
        if p.is_dir() && depth > 0 {
            scan(&p, depth - 1, out);
        } else if is_audio(&p) {
            out.push(p);
        }
    }
}

fn tags(p: &Path) -> (String, String) {
    let fallback = p.file_stem().unwrap_or_default().to_string_lossy().to_string();
    let Ok(f) = std::fs::File::open(p) else { return (fallback, String::new()) };
    let mss = MediaSourceStream::new(Box::new(f), Default::default());
    let mut hint = Hint::new();
    if let Some(e) = p.extension() {
        hint.with_extension(&e.to_string_lossy());
    }
    let Ok(mut probed) = symphonia::default::get_probe().format(&hint, mss, &FormatOptions::default(), &MetadataOptions::default()) else {
        return (fallback, String::new());
    };
    let (mut title, mut artist) = (None, None);
    let mut read = |rev: &symphonia::core::meta::MetadataRevision| {
        for t in rev.tags() {
            match t.std_key {
                Some(StandardTagKey::TrackTitle) => title = Some(t.value.to_string()),
                Some(StandardTagKey::Artist) => artist = Some(t.value.to_string()),
                _ => {}
            }
        }
    };
    if let Some(m) = probed.metadata.get() {
        if let Some(r) = m.current() {
            read(r);
        }
    }
    if let Some(r) = probed.format.metadata().current() {
        read(r);
    }
    (title.filter(|s| !s.trim().is_empty()).unwrap_or(fallback), artist.unwrap_or_else(|| p.parent().and_then(|d| d.file_name()).map(|n| n.to_string_lossy().to_string()).unwrap_or_default()))
}

enum AudioOut {
    Alsa(Child),
    Bt { file: std::fs::File, out_rate: u32 },
}

fn bt_a2dp_rate() -> Option<u32> {
    std::fs::read_to_string("/root/bt/a2dp.active").ok()?.trim().parse::<u32>().ok().filter(|&r| r >= 8000)
}

fn open_audio(rate: u32, ch: usize) -> std::io::Result<AudioOut> {
    if let Some(out_rate) = bt_a2dp_rate() {
        if let Ok(file) = std::fs::OpenOptions::new().write(true).open("/root/bt/a2dp.fifo") {
            return Ok(AudioOut::Bt { file, out_rate });
        }
    }
    spawn_aplay(rate, ch).map(AudioOut::Alsa)
}

fn to_bt_stereo_pcm(samples: &[i16], in_ch: usize, in_rate: u32, out_rate: u32, gain: f32) -> Vec<u8> {
    let in_frames = samples.len() / in_ch.max(1);
    if in_frames == 0 {
        return vec![];
    }
    let out_frames = if in_rate == out_rate {
        in_frames
    } else {
        ((in_frames as u64 * out_rate as u64) / in_rate.max(1) as u64).max(1) as usize
    };
    let mut bytes = Vec::with_capacity(out_frames * 4);
    let step = in_rate as f64 / out_rate.max(1) as f64;
    for i in 0..out_frames {
        let pos = if in_rate == out_rate { i as f64 } else { i as f64 * step };
        let i0 = (pos as usize).min(in_frames - 1);
        let i1 = (i0 + 1).min(in_frames - 1);
        let frac = (pos - i0 as f64) as f32;
        let sample = |ch_idx: usize| -> i16 {
            let c = ch_idx.min(in_ch - 1);
            let s0 = samples[i0 * in_ch + c] as f32;
            let s1 = samples[i1 * in_ch + c] as f32;
            ((s0 + (s1 - s0) * frac) * gain).clamp(-32768.0, 32767.0) as i16
        };
        bytes.extend_from_slice(&sample(0).to_le_bytes());
        bytes.extend_from_slice(&sample(1).to_le_bytes());
    }
    bytes
}
fn spawn_aplay(rate: u32, ch: usize) -> std::io::Result<Child> {
    let args = |dev: Option<&str>| {
        let mut c = Command::new("aplay");
        c.arg("-q");
        if let Some(d) = dev {
            c.args(["-D", d]);
        }
        c.args(["-t", "raw", "-f", "S16_LE", "-r", &rate.to_string(), "-c", &ch.to_string(), "--buffer-time=300000"])
            .stdin(Stdio::piped())
            .stdout(Stdio::null())
            .stderr(Stdio::null());
        c
    };
    let mut child = args(Some("plughw:0,0")).spawn()?;
    std::thread::sleep(Duration::from_millis(150));
    if let Ok(Some(_)) = child.try_wait() {
        child = args(None).spawn()?;
    }
    Ok(child)
}

/// Player thread: decodes one file at a time and writes PCM to aplay's stdin.
fn player(rx: Receiver<Cmd>, ev: impl Fn(Ev) + Send + 'static) {
    let mut volume = 0.8f32;
    let mut next: Option<Cmd> = None;
    loop {
        let cmd = match next.take() {
            Some(c) => c,
            None => match rx.recv() {
                Ok(c) => c,
                Err(_) => return,
            },
        };
        let path = match cmd {
            Cmd::Play(p) => p,
            Cmd::Volume(v) => {
                volume = v;
                continue;
            }
            _ => continue,
        };
        let Ok(f) = std::fs::File::open(&path) else {
            ev(Ev::Error("Cannot open file".into()));
            continue;
        };
        let mss = MediaSourceStream::new(Box::new(f), Default::default());
        let mut hint = Hint::new();
        if let Some(e) = path.extension() {
            hint.with_extension(&e.to_string_lossy());
        }
        let probed = match symphonia::default::get_probe().format(&hint, mss, &FormatOptions { enable_gapless: true, ..Default::default() }, &MetadataOptions::default()) {
            Ok(p) => p,
            Err(e) => {
                ev(Ev::Error(format!("Unsupported format: {e}")));
                continue;
            }
        };
        let mut format = probed.format;
        let Some(track) = format.tracks().iter().find(|t| t.codec_params.codec != CODEC_TYPE_NULL).cloned() else {
            ev(Ev::Error("No audio track".into()));
            continue;
        };
        let tid = track.id;
        let Ok(mut dec) = symphonia::default::get_codecs().make(&track.codec_params, &DecoderOptions::default()) else {
            ev(Ev::Error("Unsupported codec".into()));
            continue;
        };
        let tb = track.codec_params.time_base;
        let rate = track.codec_params.sample_rate.unwrap_or(44100);
        let dur = match (tb, track.codec_params.n_frames) {
            (Some(tb), Some(n)) => {
                let t = tb.calc_time(n);
                t.seconds as f64 + t.frac
            }
            _ => 0.0,
        };
        let mut aplay: Option<AudioOut> = None;
        let mut channels = 0usize;
        let mut sbuf: Option<SampleBuffer<i16>> = None;
        let mut paused = false;
        let mut last_report = Instant::now() - Duration::from_secs(1);
        let mut pos = 0.0f64;
        let mut finished = true;
        'decode: loop {
            // commands
            loop {
                let c = if paused { rx.recv().map_err(|_| TryRecvError::Disconnected) } else { rx.try_recv() };
                match c {
                    Ok(Cmd::Pause(p)) => paused = p,
                    Ok(Cmd::Volume(v)) => volume = v,
                    Ok(Cmd::Seek(s)) => {
                        let t = Time { seconds: s as u64, frac: s.fract() };
                        if format.seek(SeekMode::Coarse, SeekTo::Time { time: t, track_id: Some(tid) }).is_ok() {
                            dec.reset();
                            pos = s;
                        }
                    }
                    Ok(c @ Cmd::Play(_)) => {
                        next = Some(c);
                        finished = false;
                        break 'decode;
                    }
                    Ok(Cmd::Stop) => {
                        finished = false;
                        break 'decode;
                    }
                    Err(TryRecvError::Empty) => break,
                    Err(TryRecvError::Disconnected) => return,
                }
                if !paused {
                    break;
                }
            }
            let pkt = match format.next_packet() {
                Ok(p) => p,
                Err(_) => break,
            };
            if pkt.track_id() != tid {
                continue;
            }
            let decoded = match dec.decode(&pkt) {
                Ok(d) => d,
                Err(symphonia::core::errors::Error::DecodeError(_)) => continue,
                Err(_) => break,
            };
            let spec = *decoded.spec();
            let ch = spec.channels.count();
            let cur_rate = spec.rate.max(rate);
            let want_bt = bt_a2dp_rate().is_some();
            let mode_changed = match aplay.as_ref() {
                Some(AudioOut::Bt { .. }) => !want_bt,
                Some(AudioOut::Alsa(_)) => want_bt,
                None => true,
            };
            if mode_changed || ch != channels {
                if let Some(AudioOut::Alsa(mut a)) = aplay.take() {
                    let _ = a.kill();
                    let _ = a.wait();
                }
                channels = ch;
                match open_audio(cur_rate, ch) {
                    Ok(a) => aplay = Some(a),
                    Err(e) => {
                        ev(Ev::Error(format!("audio output failed: {e}")));
                        finished = false;
                        break;
                    }
                }
            }
            let need = decoded.capacity() as u64;
            if sbuf.as_ref().map(|b| b.capacity() < need as usize * ch).unwrap_or(true) {
                sbuf = Some(SampleBuffer::<i16>::new(need, spec));
            }
            let b = sbuf.as_mut().unwrap();
            b.copy_interleaved_ref(decoded);
            let gain = volume * volume;
            let write_ok = match aplay.as_mut() {
                Some(AudioOut::Alsa(a)) => {
                    let mut bytes = Vec::with_capacity(b.samples().len() * 2);
                    for s in b.samples() {
                        bytes.extend_from_slice(&(((*s as f32) * gain) as i16).to_le_bytes());
                    }
                    a.stdin.as_mut().map(|s| s.write_all(&bytes).is_ok()).unwrap_or(false)
                }
                Some(AudioOut::Bt { file, out_rate }) => {
                    let bytes = to_bt_stereo_pcm(b.samples(), ch, cur_rate, *out_rate, gain);
                    file.write_all(&bytes).is_ok()
                }
                None => false,
            };
            if !write_ok {
                ev(Ev::Error("Audio output closed (is the sound card busy?)".into()));
                finished = false;
                break;
            }
            if let Some(tb) = tb {
                let t = tb.calc_time(pkt.ts());
                pos = t.seconds as f64 + t.frac;
            }
            if last_report.elapsed() > Duration::from_millis(400) {
                ev(Ev::Pos(pos, dur));
                last_report = Instant::now();
            }
        }
        if let Some(AudioOut::Alsa(mut a)) = aplay.take() {
            if finished {
                drop(a.stdin.take());
                let _ = a.wait();
            } else {
                let _ = a.kill();
                let _ = a.wait();
            }
        }
        if finished {
            ev(Ev::Finished);
        }
    }
}

fn mmss(s: f64) -> String {
    let s = s.max(0.0) as u64;
    format!("{}:{:02}", s / 60, s % 60)
}

struct St {
    files: Vec<PathBuf>,
    order: Vec<usize>, // play order (shuffled or not)
    tx: Sender<Cmd>,
}

fn load_library(ui: &AppWindow, st: &mut St) {
    let home = PathBuf::from(std::env::var("HOME").unwrap_or_else(|_| "/root".into()));
    let dir = home.join("Music");
    let _ = std::fs::create_dir_all(&dir);
    let mut files = vec![];
    scan(&dir, 2, &mut files);
    let tracks: Vec<Track> = files.iter().map(|p| {
        let (t, a) = tags(p);
        Track { title: t.into(), artist: a.into(), path: p.to_string_lossy().to_string().into() }
    }).collect();
    st.order = (0..files.len()).collect();
    st.files = files;
    ui.set_tracks(ModelRc::from(Rc::new(VecModel::from(tracks))));
}

fn main() {
    let t0 = std::time::Instant::now();
    tkit::init_sized("Music", "music", 960, 620).expect("display");
    let ui = AppWindow::new().unwrap();
    tkit::theme_setup!(ui, Theme);
    let (tx, rx) = channel::<Cmd>();
    let st = Rc::new(RefCell::new(St { files: vec![], order: vec![], tx }));
    {
        let w = ui.as_weak();
        std::thread::spawn(move || {
            player(rx, move |e| {
                let w = w.clone();
                let _ = slint::invoke_from_event_loop(move || {
                    let Some(ui) = w.upgrade() else { return };
                    match e {
                        Ev::Pos(p, d) => {
                            if !ui.get_seeking() {
                                ui.set_pos(p as f32);
                            }
                            ui.set_dur(d as f32);
                            ui.set_pos_text(mmss(p).into());
                            ui.set_left_text(format!("-{}", mmss(d - p)).into());
                        }
                        Ev::Finished => ui.invoke_next(),
                        Ev::Error(m) => {
                            ui.set_status(m.into());
                            ui.set_playing(false);
                        }
                    }
                });
            })
        });
    }
    load_library(&ui, &mut st.borrow_mut());
    let play = {
        let w = ui.as_weak();
        let st = st.clone();
        move |i: i32| {
            let Some(ui) = w.upgrade() else { return };
            let s = st.borrow();
            let Some(p) = s.files.get(i as usize) else { return };
            ui.set_current(i);
            ui.set_playing(true);
            ui.set_status("".into());
            ui.set_pos(0.0);
            let _ = s.tx.send(Cmd::Volume(ui.get_volume()));
            let _ = s.tx.send(Cmd::Play(p.clone()));
        }
    };
    let play = Rc::new(play);
    ui.on_play_index({
        let p = play.clone();
        move |i| p(i)
    });
    ui.on_toggle({
        let w = ui.as_weak();
        let st = st.clone();
        let p = play.clone();
        move || {
            let Some(ui) = w.upgrade() else { return };
            if ui.get_current() < 0 {
                if !st.borrow().files.is_empty() {
                    p(0);
                }
                return;
            }
            let now = !ui.get_playing();
            ui.set_playing(now);
            let _ = st.borrow().tx.send(Cmd::Pause(!now));
        }
    });
    let step = {
        let w = ui.as_weak();
        let st = st.clone();
        let p = play.clone();
        move |d: i32| {
            let Some(ui) = w.upgrade() else { return };
            let n = st.borrow().files.len() as i32;
            if n == 0 {
                return;
            }
            let cur = ui.get_current();
            let next = if ui.get_shuffle() {
                let r = (std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH).unwrap().subsec_nanos() as i32).abs() % n;
                if r == cur { (r + 1) % n } else { r }
            } else {
                cur + d
            };
            if next >= n || next < 0 {
                if ui.get_repeat() {
                    p(next.rem_euclid(n));
                } else {
                    ui.set_playing(false);
                    let _ = st.borrow().tx.send(Cmd::Stop);
                    ui.set_pos(0.0);
                }
            } else {
                p(next);
            }
        }
    };
    let step = Rc::new(step);
    ui.on_next({
        let s = step.clone();
        move || s(1)
    });
    ui.on_prev({
        let s = step.clone();
        let w = ui.as_weak();
        let st = st.clone();
        move || {
            let Some(ui) = w.upgrade() else { return };
            if ui.get_pos() > 3.0 {
                let _ = st.borrow().tx.send(Cmd::Seek(0.0));
                ui.set_pos(0.0);
            } else {
                s(-1)
            }
        }
    });
    ui.on_seek({
        let st = st.clone();
        move |v| {
            let _ = st.borrow().tx.send(Cmd::Seek(v as f64));
        }
    });
    ui.on_set_volume({
        let st = st.clone();
        move |v| {
            let _ = st.borrow().tx.send(Cmd::Volume(v));
        }
    });
    ui.on_rescan({
        let w = ui.as_weak();
        let st = st.clone();
        move || {
            if let Some(ui) = w.upgrade() {
                load_library(&ui, &mut st.borrow_mut());
            }
        }
    });
    // open a file passed on the command line
    if let Some(a) = std::env::args().nth(1) {
        let p = PathBuf::from(a);
        let idx = st.borrow().files.iter().position(|f| *f == p);
        match idx {
            Some(i) => play(i as i32),
            None if p.is_file() => {
                let (t, ar) = tags(&p);
                let mut s = st.borrow_mut();
                s.files.insert(0, p.clone());
                let m = ui.get_tracks();
                let mut v: Vec<Track> = (0..slint::Model::row_count(&m)).filter_map(|i| slint::Model::row_data(&m, i)).collect();
                v.insert(0, Track { title: t.into(), artist: ar.into(), path: p.to_string_lossy().to_string().into() });
                ui.set_tracks(ModelRc::from(Rc::new(VecModel::from(v))));
                drop(s);
                play(0);
            }
            None => {}
        }
    }
    tkit::report_startup("music", t0);
    ui.run().unwrap();
    let _ = st.borrow().tx.send(Cmd::Stop);
    std::thread::sleep(Duration::from_millis(100));
}
