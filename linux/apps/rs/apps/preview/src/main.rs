// Preview: PDF pages (rendered on demand by `mutool draw`) and images, fit-to-width with zoom.
slint::include_modules!();

use slint::{ComponentHandle, Image, Rgb8Pixel, SharedPixelBuffer};
use std::path::{Path, PathBuf};
use std::rc::Rc;
use std::cell::RefCell;

type Buf = SharedPixelBuffer<Rgb8Pixel>;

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


fn pdf_pages(p: &Path) -> Result<i32, String> {
    let (ok, out) = tkit::sys::run(&["mutool", "info", &p.to_string_lossy()]);
    if !ok && out.contains("No such file") {
        return Err("mutool is not installed".into());
    }
    out.lines().find_map(|l| l.trim().strip_prefix("Pages:").and_then(|v| v.trim().parse().ok())).ok_or_else(|| out.lines().last().unwrap_or("not a PDF").to_string())
}

fn render_pdf(p: &Path, page: i32, width: u32) -> Option<Buf> {
    let out = format!("/tmp/preview-{}.png", std::process::id());
    let (ok, _) = tkit::sys::run(&["mutool", "draw", "-q", "-w", &width.to_string(), "-o", &out, &p.to_string_lossy(), &page.to_string()]);
    if !ok {
        return None;
    }
    let r = decode(Path::new(&out), 4000, 6000, false).map(|x| x.0);
    let _ = std::fs::remove_file(&out);
    r
}

struct St {
    path: Option<PathBuf>,
}

fn refresh(ui: &AppWindow, st: &Rc<RefCell<St>>) {
    let Some(p) = st.borrow().path.clone() else { return };
    let win_w = ui.window().size().width.max(400);
    let target = ((win_w as i32 - 60) * ui.get_zoom() / 100).clamp(200, 3000) as u32;
    ui.set_busy(true);
    let page = ui.get_page_no();
    let pdf = ui.get_is_pdf();
    let w = ui.as_weak();
    tkit::sys::background(
        move || if pdf { render_pdf(&p, page, target) } else { decode(&p, target as usize, 8000, false).map(|x| x.0) },
        move |r| {
            let Some(ui) = w.upgrade() else { return };
            ui.set_busy(false);
            match r {
                Some(b) => ui.set_page(Image::from_rgb8(b)),
                None => ui.set_error("The file could not be rendered.".into()),
            }
        },
    );
}

fn main() {
    let t0 = std::time::Instant::now();
    tkit::init_sized("Preview", "preview", 900, 680).expect("display");
    let ui = AppWindow::new().unwrap();
    tkit::theme_setup!(ui, Theme);
    let st = Rc::new(RefCell::new(St { path: None }));
    match std::env::args().nth(1).map(PathBuf::from) {
        Some(p) if p.is_file() => {
            ui.set_doc_name(p.file_name().unwrap_or_default().to_string_lossy().to_string().into());
            let is_pdf = p.extension().map(|e| e.to_string_lossy().eq_ignore_ascii_case("pdf")).unwrap_or(false);
            ui.set_is_pdf(is_pdf);
            if is_pdf {
                match pdf_pages(&p) {
                    Ok(n) => ui.set_pages(n),
                    Err(e) => ui.set_error(e.into()),
                }
            }
            st.borrow_mut().path = Some(p);
        }
        _ => ui.set_error("Open a PDF or image from Finder.".into()),
    }
    ui.on_go({
        let w = ui.as_weak();
        let st = st.clone();
        move |n| {
            let Some(ui) = w.upgrade() else { return };
            if n >= 1 && n <= ui.get_pages() {
                ui.set_page_no(n);
                refresh(&ui, &st);
            }
        }
    });
    ui.on_set_zoom({
        let w = ui.as_weak();
        let st = st.clone();
        move |z| {
            let Some(ui) = w.upgrade() else { return };
            ui.set_zoom(z.clamp(25, 300));
            refresh(&ui, &st);
        }
    });
    ui.on_open_file(|| {
        let home = std::env::var("HOME").unwrap_or_else(|_| "/root".into());
        tkit::sys::spawn_detached(&format!("/opt/apps/files/run {home}/Documents"));
    });
    {
        let w = ui.as_weak();
        tkit::on_shortcut(move |c| {
            let Some(ui) = w.upgrade() else { return false };
            match c {
                'o' => ui.invoke_open_file(),
                'j' => ui.invoke_go(ui.get_page_no() + 1),
                'k' => ui.invoke_go(ui.get_page_no() - 1),
                _ => return false,
            }
            true
        });
    }
    // first render once the window has its real size
    {
        let w = ui.as_weak();
        let st = st.clone();
        slint::Timer::single_shot(std::time::Duration::from_millis(50), move || {
            if let Some(ui) = w.upgrade() {
                refresh(&ui, &st);
            }
        });
    }
    tkit::report_startup("preview", t0);
    ui.run().unwrap();
}
