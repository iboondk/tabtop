// Photos: thumbnail grid of ~/Pictures and a fit/zoom viewer with next/prev.
// JPEG thumbnails use DCT downscaling (decode at 1/2..1/8) to keep memory and CPU low.
slint::include_modules!();

use slint::{ComponentHandle, Image, Model, ModelRc, Rgb8Pixel, SharedPixelBuffer, VecModel};
use std::cell::RefCell;
use std::path::{Path, PathBuf};
use std::rc::Rc;
use std::time::Duration;

type Buf = SharedPixelBuffer<Rgb8Pixel>;

fn is_image(p: &Path) -> bool {
    matches!(p.extension().map(|e| e.to_string_lossy().to_lowercase()).as_deref(), Some("jpg" | "jpeg" | "png"))
}

fn rgb_from(px: &[u8], ch: usize) -> Vec<u8> {
    match ch {
        3 => px.to_vec(),
        1 => px.iter().flat_map(|&g| [g, g, g]).collect(),
        2 => px.chunks(2).flat_map(|c| { let v = blend(c[0], c[1]); [v, v, v] }).collect(),
        4 => px.chunks(4).flat_map(|c| [blend(c[0], c[3]), blend(c[1], c[3]), blend(c[2], c[3])]).collect(),
        _ => vec![],
    }
}

fn blend(v: u8, a: u8) -> u8 {
    // composite on a light gray checker-free background
    ((v as u32 * a as u32 + 235 * (255 - a as u32)) / 255) as u8
}

/// Box-filter downscale of an RGB image so it fits in (mw, mh) ("cover" if cover=true).
fn fit(rgb: Vec<u8>, w: usize, h: usize, mw: usize, mh: usize, cover: bool) -> (Vec<u8>, usize, usize) {
    let sx = mw as f32 / w as f32;
    let sy = mh as f32 / h as f32;
    let s = if cover { sx.max(sy) } else { sx.min(sy) };
    if s >= 1.0 {
        return (rgb, w, h);
    }
    let nw = ((w as f32 * s) as usize).max(1);
    let nh = ((h as f32 * s) as usize).max(1);
    let mut out = vec![0u8; nw * nh * 3];
    for y in 0..nh {
        let y0 = y * h / nh;
        let y1 = ((y + 1) * h / nh).max(y0 + 1);
        for x in 0..nw {
            let x0 = x * w / nw;
            let x1 = ((x + 1) * w / nw).max(x0 + 1);
            let (mut r, mut g, mut b, mut n) = (0u32, 0u32, 0u32, 0u32);
            // sample at most 4x4 points per output pixel to bound cost
            let stepy = ((y1 - y0) / 4).max(1);
            let stepx = ((x1 - x0) / 4).max(1);
            let mut yy = y0;
            while yy < y1 {
                let mut xx = x0;
                while xx < x1 {
                    let i = (yy * w + xx) * 3;
                    r += rgb[i] as u32;
                    g += rgb[i + 1] as u32;
                    b += rgb[i + 2] as u32;
                    n += 1;
                    xx += stepx;
                }
                yy += stepy;
            }
            let o = (y * nw + x) * 3;
            out[o] = (r / n) as u8;
            out[o + 1] = (g / n) as u8;
            out[o + 2] = (b / n) as u8;
        }
    }
    (out, nw, nh)
}

/// Decode to at most (mw x mh). Returns buffer + original size.
fn decode(p: &Path, mw: usize, mh: usize, cover: bool) -> Option<(Buf, usize, usize)> {
    let f = std::io::BufReader::new(std::fs::File::open(p).ok()?);
    let ext = p.extension()?.to_string_lossy().to_lowercase();
    let (rgb, w, h, ow, oh) = if ext == "png" {
        let mut d = png::Decoder::new(f);
        d.set_transformations(png::Transformations::EXPAND | png::Transformations::STRIP_16);
        let mut r = d.read_info().ok()?;
        let (ow, oh) = (r.info().width as usize, r.info().height as usize);
        if ow * oh > 24_000_000 {
            return None;
        }
        let mut buf = vec![0; r.output_buffer_size()];
        let info = r.next_frame(&mut buf).ok()?;
        let ch = info.color_type.samples();
        buf.truncate(info.buffer_size());
        (rgb_from(&buf, ch), ow, oh, ow, oh)
    } else {
        let mut d = jpeg_decoder::Decoder::new(f);
        d.read_info().ok()?;
        let info = d.info()?;
        let (ow, oh) = (info.width as usize, info.height as usize);
        // request the smallest DCT scale that still covers the target
        let (tw, th) = if cover { let s = (mw as f32 / ow as f32).max(mh as f32 / oh as f32); ((ow as f32 * s) as u16, (oh as f32 * s) as u16) } else { let s = (mw as f32 / ow as f32).min(mh as f32 / oh as f32).min(1.0); ((ow as f32 * s) as u16, (oh as f32 * s) as u16) };
        let (sw, sh) = d.scale(tw.max(1), th.max(1)).ok()?;
        let px = d.decode().ok()?;
        let info = d.info()?;
        let rgb = match info.pixel_format {
            jpeg_decoder::PixelFormat::RGB24 => px,
            jpeg_decoder::PixelFormat::L8 => rgb_from(&px, 1),
            jpeg_decoder::PixelFormat::CMYK32 => px.chunks(4).flat_map(|c| { let k = 255 - c[3] as u32; [((255 - c[0] as u32) * k / 255) as u8, ((255 - c[1] as u32) * k / 255) as u8, ((255 - c[2] as u32) * k / 255) as u8] }).collect(),
            _ => return None,
        };
        (rgb, sw as usize, sh as usize, ow, oh)
    };
    let (rgb, nw, nh) = fit(rgb, w, h, mw, mh, cover);
    Some((SharedPixelBuffer::clone_from_slice(&rgb, nw as u32, nh as u32), ow, oh))
}

struct St {
    files: Vec<PathBuf>,
}

static FULL_JOB: std::sync::atomic::AtomicU64 = std::sync::atomic::AtomicU64::new(0);

fn scan(dir: &Path) -> Vec<PathBuf> {
    let mut v: Vec<(PathBuf, std::time::SystemTime)> = std::fs::read_dir(dir)
        .map(|d| d.flatten().map(|e| e.path()).filter(|p| is_image(p)).map(|p| { let t = std::fs::metadata(&p).and_then(|m| m.modified()).unwrap_or(std::time::UNIX_EPOCH); (p, t) }).collect())
        .unwrap_or_default();
    v.sort_by(|a, b| b.1.cmp(&a.1));
    v.into_iter().map(|x| x.0).collect()
}

fn show(ui: &AppWindow, st: &Rc<RefCell<St>>, i: i32) {
    let p = match st.borrow().files.get(i as usize) {
        Some(p) => p.clone(),
        None => return,
    };
    ui.set_current(i);
    ui.set_zoom(false);
    ui.set_loading(true);
    ui.set_full(Image::default());
    ui.set_full_name(p.file_name().unwrap_or_default().to_string_lossy().to_string().into());
    let job = FULL_JOB.fetch_add(1, std::sync::atomic::Ordering::SeqCst) + 1;
    let total = st.borrow().files.len();
    let w = ui.as_weak();
    let size = std::fs::metadata(&p).map(|m| m.len()).unwrap_or(0);
    tkit::sys::background(
        move || decode(&p, 2048, 2048, false),
        move |r| {
            let Some(ui) = w.upgrade() else { return };
            if FULL_JOB.load(std::sync::atomic::Ordering::SeqCst) != job {
                return;
            }
            ui.set_loading(false);
            match r {
                Some((buf, ow, oh)) => {
                    ui.set_full(Image::from_rgb8(buf));
                    ui.set_full_info(format!("{} of {} · {} × {} · {}", i + 1, total, ow, oh, tkit::sys::human_bytes(size)).into());
                }
                None => ui.set_full_info("Could not decode this image".into()),
            }
        },
    );
}

fn main() {
    let t0 = std::time::Instant::now();
    tkit::init_sized("Photos", "photos", 960, 640).expect("display");
    let ui = AppWindow::new().unwrap();
    tkit::theme_setup!(ui, Theme);
    let home = PathBuf::from(std::env::var("HOME").unwrap_or_else(|_| "/root".into()));
    let pics = home.join("Pictures");
    let _ = std::fs::create_dir_all(&pics);
    let arg = std::env::args().nth(1).map(PathBuf::from);
    let dir = match &arg {
        Some(p) if p.is_dir() => p.clone(),
        Some(p) if p.is_file() => p.parent().map(Path::to_path_buf).unwrap_or(pics.clone()),
        _ => pics.clone(),
    };
    ui.set_folder_title(dir.file_name().unwrap_or_default().to_string_lossy().to_string().into());
    let files = scan(&dir);
    let start = arg.as_ref().filter(|p| p.is_file()).and_then(|p| files.iter().position(|f| f == p));
    let thumbs = Rc::new(VecModel::from(files.iter().map(|f| Thumb { img: Image::default(), name: f.file_name().unwrap_or_default().to_string_lossy().to_string().into(), loaded: false }).collect::<Vec<_>>()));
    ui.set_thumbs(ModelRc::from(thumbs.clone()));
    let st = Rc::new(RefCell::new(St { files: files.clone() }));

    // thumbnail worker: one thread, results delivered one by one
    {
        let w = ui.as_weak();
        let files = files.clone();
        std::thread::spawn(move || {
            for (i, f) in files.into_iter().enumerate() {
                let r = decode(&f, 200, 200, true);
                let w = w.clone();
                let _ = slint::invoke_from_event_loop(move || {
                    let Some(ui) = w.upgrade() else { return };
                    if let Some((buf, _, _)) = r {
                        let m = ui.get_thumbs();
                        if let Some(mut t) = m.row_data(i) {
                            t.img = Image::from_rgb8(buf);
                            t.loaded = true;
                            m.set_row_data(i, t);
                        }
                    }
                });
            }
        });
    }
    if let Some(i) = start {
        show(&ui, &st, i as i32);
    }
    ui.on_open({
        let w = ui.as_weak();
        let st = st.clone();
        move |i| {
            if let Some(ui) = w.upgrade() {
                ui.set_chrome(true);
                show(&ui, &st, i)
            }
        }
    });
    ui.on_close_viewer({
        let w = ui.as_weak();
        move || {
            if let Some(ui) = w.upgrade() {
                ui.set_current(-1);
                ui.set_full(Image::default());
            }
        }
    });
    ui.on_step({
        let w = ui.as_weak();
        let st = st.clone();
        move |d| {
            let Some(ui) = w.upgrade() else { return };
            let n = st.borrow().files.len() as i32;
            let i = ui.get_current() + d;
            if i >= 0 && i < n {
                show(&ui, &st, i);
            }
        }
    });
    ui.on_delete({
        let w = ui.as_weak();
        let st = st.clone();
        let thumbs = thumbs.clone();
        move || {
            let Some(ui) = w.upgrade() else { return };
            let i = ui.get_current();
            let p = st.borrow().files.get(i as usize).cloned();
            if let Some(p) = p {
                if tkit::sys::move_to_trash(&p) {
                    st.borrow_mut().files.remove(i as usize);
                    thumbs.remove(i as usize);
                    let n = st.borrow().files.len() as i32;
                    if n == 0 {
                        ui.set_current(-1);
                    } else {
                        show(&ui, &st, i.min(n - 1));
                    }
                    ui.set_toast("Moved to Trash".into());
                    let w = w.clone();
                    slint::Timer::single_shot(Duration::from_millis(2000), move || {
                        if let Some(ui) = w.upgrade() {
                            ui.set_toast("".into());
                        }
                    });
                }
            }
        }
    });
    tkit::report_startup("photos", t0);
    ui.run().unwrap();
}
