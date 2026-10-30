// Screenshot: grabs the whole screen (X GetImage), saves a PNG to ~/Pictures and shows a
// small preview card for a few seconds. `screenshot --now` skips the 0.8 s delay.
slint::include_modules!();

use slint::{ComponentHandle, Image, Rgb8Pixel, SharedPixelBuffer};
use std::path::PathBuf;
use std::time::Duration;
use x11rb::connection::Connection;
use x11rb::protocol::xproto::*;

fn grab() -> Result<(Vec<u8>, u32, u32), String> {
    let (conn, sn) = x11rb::connect(None).map_err(|e| e.to_string())?;
    let scr = &conn.setup().roots[sn];
    let (w, h, depth) = (scr.width_in_pixels as u32, scr.height_in_pixels as u32, scr.root_depth);
    let fmt = conn.setup().pixmap_formats.iter().find(|f| f.depth == depth).cloned().ok_or("no pixmap format")?;
    let bpp = fmt.bits_per_pixel as usize / 8;
    let pad = fmt.scanline_pad as usize / 8;
    let mut rgb = vec![0u8; (w * h * 3) as usize];
    // fetch in strips to stay under the maximum request size
    let strip = 100u32;
    let mut y = 0;
    while y < h {
        let n = strip.min(h - y);
        let r = conn.get_image(ImageFormat::Z_PIXMAP, scr.root, 0, y as i16, w as u16, n as u16, !0).map_err(|e| e.to_string())?.reply().map_err(|e| e.to_string())?;
        let stride = ((w as usize * bpp + pad - 1) / pad) * pad;
        for row in 0..n as usize {
            for x in 0..w as usize {
                let i = row * stride + x * bpp;
                let (r8, g8, b8) = if bpp == 2 {
                    let v = u16::from_le_bytes([r.data[i], r.data[i + 1]]);
                    let (r5, g6, b5) = ((v >> 11) & 31, (v >> 5) & 63, v & 31);
                    (((r5 << 3) | (r5 >> 2)) as u8, ((g6 << 2) | (g6 >> 4)) as u8, ((b5 << 3) | (b5 >> 2)) as u8)
                } else {
                    (r.data[i + 2], r.data[i + 1], r.data[i])
                };
                let o = ((y as usize + row) * w as usize + x) * 3;
                rgb[o] = r8;
                rgb[o + 1] = g8;
                rgb[o + 2] = b8;
            }
        }
        y += n;
    }
    Ok((rgb, w, h))
}

fn save(rgb: &[u8], w: u32, h: u32) -> Result<PathBuf, String> {
    let home = PathBuf::from(std::env::var("HOME").unwrap_or_else(|_| "/root".into()));
    let dir = home.join("Pictures");
    let _ = std::fs::create_dir_all(&dir);
    let t = tkit::time::now_local();
    let p = dir.join(format!("Screenshot {:04}-{:02}-{:02} at {:02}.{:02}.{:02}.png", t.year, t.month, t.day, t.hour, t.min, t.sec));
    let f = std::io::BufWriter::new(std::fs::File::create(&p).map_err(|e| e.to_string())?);
    let mut enc = png::Encoder::new(f, w, h);
    enc.set_color(png::ColorType::Rgb);
    enc.set_depth(png::BitDepth::Eight);
    enc.set_compression(png::Compression::Fast);
    let mut wr = enc.write_header().map_err(|e| e.to_string())?;
    wr.write_image_data(rgb).map_err(|e| e.to_string())?;
    Ok(p)
}

fn main() {
    let now = std::env::args().any(|a| a == "--now");
    if !now {
        std::thread::sleep(Duration::from_millis(800));
    }
    let (rgb, w, h) = match grab() {
        Ok(x) => x,
        Err(e) => {
            eprintln!("screenshot: {e}");
            std::process::exit(1);
        }
    };
    let saved = save(&rgb, w, h);
    if std::env::args().any(|a| a == "--quiet") {
        return;
    }
    std::env::set_var("TK_GEOMETRY", "440x150");
    std::env::set_var("TK_WINTYPE", "notification");
    std::env::set_var("TK_POS", "24,-120");
    tkit::init("Screenshot", "screenshot").expect("display");
    let ui = AppWindow::new().unwrap();
    tkit::theme_setup!(ui, Theme);
    // small preview (every 4th pixel)
    let (tw, th) = (w / 4, h / 4);
    let mut small = vec![0u8; (tw * th * 3) as usize];
    for y in 0..th {
        for x in 0..tw {
            let s = (((y * 4) * w + x * 4) * 3) as usize;
            let d = ((y * tw + x) * 3) as usize;
            small[d..d + 3].copy_from_slice(&rgb[s..s + 3]);
        }
    }
    drop(rgb);
    ui.set_shot(Image::from_rgb8(SharedPixelBuffer::<Rgb8Pixel>::clone_from_slice(&small, tw, th)));
    match &saved {
        Ok(p) => ui.set_name(p.file_name().unwrap_or_default().to_string_lossy().to_string().into()),
        Err(e) => ui.set_message(format!("Could not save: {e}").into()),
    }
    let path = saved.ok();
    ui.on_open(move || {
        if let Some(p) = &path {
            tkit::sys::spawn_detached(&format!("/opt/apps/photos/run {}", tkit::sys::shell_quote(&p.to_string_lossy())));
        }
        let _ = slint::quit_event_loop();
    });
    ui.on_dismiss(|| {
        let _ = slint::quit_event_loop();
    });
    slint::Timer::single_shot(Duration::from_secs(5), || {
        let _ = slint::quit_event_loop();
    });
    ui.run().unwrap();
}
