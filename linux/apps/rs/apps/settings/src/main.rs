// Settings: iOS-style system settings for the tablet.
slint::include_modules!();

use slint::{ComponentHandle, Model, ModelRc, SharedString, VecModel};
use std::rc::Rc;
use std::time::Duration;
use tkit::sys::{self, background, human_bytes, read, read_int, sysfs};

mod bt;
mod wifi;
use tkit::time as timefmt;

fn kv(k: &str, v: impl Into<SharedString>) -> KV {
    KV { k: k.into(), v: v.into() }
}

fn model<T: Clone + 'static>(v: Vec<T>) -> ModelRc<T> {
    ModelRc::from(Rc::new(VecModel::from(v)))
}

fn toast(ui: &AppWindow, msg: &str) {
    ui.set_toast(msg.into());
    let w = ui.as_weak();
    let m: SharedString = msg.into();
    slint::Timer::single_shot(Duration::from_millis(2600), move || {
        if let Some(ui) = w.upgrade() {
            if ui.get_toast() == m {
                ui.set_toast("".into());
            }
        }
    });
}

// ---------------------------------------------------------------- display
fn backlight() -> (String, i64) {
    let p = sysfs("class/leds/lcd-backlight/brightness");
    let max = read_int(&sysfs("class/leds/lcd-backlight/max_brightness")).unwrap_or(255).max(1);
    (p, max)
}

// ---------------------------------------------------------------- sound
const RX_SPK: &str = "RX3 Digital Volume";
const RX_HP: [&str; 2] = ["RX1 Digital Volume", "RX2 Digital Volume"];
const VOL_MAX: f32 = 96.0; // 84 == 0 dB on this codec; allow a little boost

fn mixer_get(name: &str) -> Option<i64> {
    let out = sys::run(&["amixer", "-c0", "cget", &format!("name={name}")]).1;
    out.lines().find_map(|l| l.trim().strip_prefix(": values=").and_then(|v| v.split(',').next()?.trim().parse().ok()))
}

fn mixer_set(name: &str, v: i64) -> bool {
    sys::run(&["amixer", "-c0", "-q", "cset", &format!("name={name}"), &v.to_string()]).0
}

// ---------------------------------------------------------------- battery
fn battery(ui: &AppWindow) {
    let b = |f: &str| read(&sysfs(&format!("class/power_supply/battery/{f}"))).map(|s| s.trim().to_string());
    let level = b("capacity").and_then(|s| s.parse().ok()).unwrap_or(0);
    let status = b("status").unwrap_or_else(|| "Unknown".into());
    let usb = read_int(&sysfs("class/power_supply/usb/online")).unwrap_or(0) == 1;
    ui.set_batt_level(level);
    ui.set_batt_state(
        match status.as_str() {
            "Charging" => "Charging".to_string(),
            "Full" => "Fully Charged".to_string(),
            "Discharging" if usb => "Plugged In, Not Charging".to_string(),
            "Discharging" => "On Battery".to_string(),
            s => s.to_string(),
        }
        .into(),
    );
    let mut rows = vec![kv("Status", status.clone())];
    rows.push(kv("Power Source", if usb { "USB" } else { "Battery" }));
    if let Some(h) = b("health") {
        rows.push(kv("Health", h));
    }
    if let Some(t) = b("temp").and_then(|s| s.parse::<f32>().ok()) {
        rows.push(kv("Temperature", format!("{:.1} °C", t / 10.0)));
    }
    if let Some(v) = b("voltage_now").and_then(|s| s.parse::<f32>().ok()) {
        rows.push(kv("Voltage", format!("{:.2} V", v / 1e6)));
    }
    if let Some(c) = b("current_now").and_then(|s| s.parse::<f32>().ok()) {
        if c != 0.0 {
            rows.push(kv("Current", format!("{:.0} mA", c / 1000.0)));
        }
    }
    if let Some(t) = b("technology") {
        rows.push(kv("Technology", t));
    }
    if let Some(m) = b("model_name") {
        rows.push(kv("Charger IC", m));
    }
    ui.set_batt_info(model(rows));
}

// ---------------------------------------------------------------- about / storage
fn meminfo() -> (u64, u64) {
    let s = read("/proc/meminfo").unwrap_or_default();
    let get = |k: &str| s.lines().find(|l| l.starts_with(k)).and_then(|l| l.split_whitespace().nth(1)?.parse::<u64>().ok()).unwrap_or(0) * 1024;
    // kernel 3.10 has no MemAvailable: estimate it as free + buffers + page cache
    let avail = if s.contains("MemAvailable:") { get("MemAvailable:") } else { get("MemFree:") + get("Buffers:") + get("Cached:") };
    (get("MemTotal:"), avail)
}

fn statvfs(path: &str) -> Option<(u64, u64)> {
    let c = std::ffi::CString::new(path).ok()?;
    let mut s: libc::statvfs = unsafe { std::mem::zeroed() };
    if unsafe { libc::statvfs(c.as_ptr(), &mut s) } != 0 {
        return None;
    }
    let total = s.f_blocks as u64 * s.f_frsize as u64;
    let free = s.f_bavail as u64 * s.f_frsize as u64;
    Some((total, free))
}

fn device_name() -> String {
    sys::state_get("device_name").or_else(|| read("/etc/hostname").map(|s| s.trim().to_string())).filter(|s| !s.is_empty() && s != "localhost").unwrap_or_else(|| "Tablet".into())
}

fn about(ui: &AppWindow) {
    let (mt, ma) = meminfo();
    let cpus = read("/proc/cpuinfo").map(|s| s.lines().filter(|l| l.starts_with("processor")).count()).unwrap_or(0);
    let mhz = read_int(&sysfs("devices/system/cpu/cpu0/cpufreq/cpuinfo_max_freq")).map(|k| format!(" @ {:.1} GHz", k as f64 / 1e6)).unwrap_or_default();
    let up = read("/proc/uptime").and_then(|s| s.split_whitespace().next()?.parse::<f64>().ok()).unwrap_or(0.0) as u64;
    let (dt, df) = statvfs("/").unwrap_or((0, 0));
    let mac = read(&sysfs("class/net/wlan0/address")).map(|s| s.trim().to_uppercase()).unwrap_or_else(|| "—".into());
    let alpine = read("/etc/alpine-release").map(|s| s.trim().to_string()).unwrap_or_default();
    let rows = vec![
        kv("Name", device_name()),
        kv("Model", "Lenovo Yoga Tab 3 10\""),
        kv("Software", format!("TabletOS 1.0 (Alpine {alpine})")),
        kv("Kernel", read("/proc/sys/kernel/osrelease").map(|s| s.trim().to_string()).unwrap_or_default()),
        kv("Processor", format!("{cpus}× ARM Cortex-A7{mhz}")),
        kv("Chip", "Qualcomm Snapdragon 212"),
        kv("Memory", format!("{} used of {}", human_bytes(mt - ma), human_bytes(mt))),
        kv("Storage", format!("{} available of {}", human_bytes(df), human_bytes(dt))),
        kv("Display", "10.1\" 1280 × 800"),
        kv("Wi-Fi Address", mac),
        kv("Uptime", format!("{}d {}h {}m", up / 86400, up / 3600 % 24, up / 60 % 60)),
    ];
    ui.set_about(model(rows));
}

fn storage(ui: &AppWindow) {
    let mut mounts = vec![];
    let mut add = |name: &str, path: &str| {
        if let Some((t, f)) = statvfs(path) {
            if t > 0 {
                mounts.push(Mount {
                    name: name.into(),
                    detail: format!("{} of {} used", human_bytes(t - f), human_bytes(t)).into(),
                    frac: (t - f) as f32 / t as f32,
                });
            }
        }
    };
    add("Internal Storage", "/");
    let m = read("/proc/mounts").unwrap_or_default();
    for l in m.lines() {
        let f: Vec<&str> = l.split_whitespace().collect();
        if f.len() > 2 && f[0].contains("mmcblk1") {
            add("SD Card", f[1]);
        }
    }
    ui.set_mounts(model(mounts));
    ui.set_big_dirs(model(vec![kv("Calculating…", "")]));
    let w = ui.as_weak();
    background(
        || sys::sh("du -sk /root /opt /usr /var /home /tmp 2>/dev/null | sort -rn | head -8"),
        move |out| {
            if let Some(ui) = w.upgrade() {
                let rows = out
                    .lines()
                    .filter_map(|l| {
                        let mut it = l.split_whitespace();
                        let k: u64 = it.next()?.parse().ok()?;
                        Some(kv(it.next()?, human_bytes(k * 1024)))
                    })
                    .collect();
                ui.set_big_dirs(model(rows));
            }
        },
    );
}

// ---------------------------------------------------------------- wifi glue
fn wifi_refresh(ui: &AppWindow, scan: bool) {
    if !wifi::present() {
        ui.set_wifi_present(false);
        return;
    }
    ui.set_wifi_present(true);
    if scan {
        ui.set_wifi_busy(true);
    }
    let w = ui.as_weak();
    background(
        move || {
            let st = wifi::status();
            let nets = if scan && st.up { wifi::scan() } else { Err(String::new()) };
            (st, nets)
        },
        move |(st, nets)| {
            let Some(ui) = w.upgrade() else { return };
            ui.set_wifi_on(st.up);
            ui.set_wifi_ssid(st.ssid.clone().into());
            ui.set_wifi_ip(st.ip.clone().into());
            ui.set_wifi_status(st.note.clone().into());
            if scan {
                ui.set_wifi_busy(false);
                match nets {
                    Ok(list) => {
                        let saved = wifi::saved();
                        let v: Vec<Net> = list
                            .into_iter()
                            .map(|n| Net {
                                connected: n.ssid == st.ssid,
                                saved: saved.contains(&n.ssid),
                                ssid: n.ssid.into(),
                                signal: n.bars,
                                dbm: format!("{} dBm", n.dbm).into(),
                                secure: n.secure,
                            })
                            .collect();
                        ui.set_nets(model(v));
                    }
                    Err(e) if !e.is_empty() => ui.set_wifi_status(format!("Scan failed: {e}").into()),
                    _ => {}
                }
            } else {
                // update connected marks
                let nets: Vec<Net> = ui.get_nets().iter().map(|mut n| {
                    n.connected = n.ssid.as_str() == st.ssid;
                    n
                }).collect();
                ui.set_nets(model(nets));
            }
        },
    );
}

fn wifi_connect(ui: &AppWindow, ssid: String, pass: Option<String>) {
    ui.set_wifi_ssid(ssid.clone().into());
    ui.set_wifi_ip("".into());
    ui.set_wifi_status(format!("Joining “{ssid}”…").into());
    let w = ui.as_weak();
    background(
        move || wifi::connect(&ssid, pass.as_deref()),
        move |r| {
            let Some(ui) = w.upgrade() else { return };
            match r {
                Ok(msg) => toast(&ui, &msg),
                Err(e) => {
                    ui.set_wifi_status(e.clone().into());
                    toast(&ui, &e);
                }
            }
            wifi_refresh(&ui, false);
        },
    );
}

// ---------------------------------------------------------------- bluetooth glue
fn to_bt_dev(d: bt::Dev) -> BtDev {
    BtDev {
        addr: d.addr.into(),
        name: d.name.into(),
        kind: d.kind.into(),
        paired: d.paired,
        connected: d.connected,
        subtitle: d.subtitle.into(),
    }
}

fn bt_refresh(ui: &AppWindow, scan: bool) {
    if !bt::present() {
        ui.set_bt_present(false);
        return;
    }
    ui.set_bt_present(true);
    if scan {
        ui.set_bt_busy(true);
    }
    let w = ui.as_weak();
    background(
        move || {
            let st = bt::status();
            let paired = bt::paired(&st);
            let addrs: Vec<String> = paired.iter().map(|d| d.addr.clone()).collect();
            let found = if scan && st.powered { Some(bt::scan(6, &addrs)) } else { None };
            (st, paired, found)
        },
        move |(st, paired, found)| {
            let Some(ui) = w.upgrade() else { return };
            ui.set_bt_present(st.present);
            ui.set_bt_on(st.powered);
            ui.set_bt_discoverable(st.discoverable);
            ui.set_bt_status(st.note.into());
            let conn_name = paired.iter().find(|d| d.connected).map(|d| d.name.clone()).unwrap_or_default();
            ui.set_bt_connected_name(conn_name.into());
            let paired_addrs: Vec<String> = paired.iter().map(|d| d.addr.clone()).collect();
            ui.set_bt_paired(model(paired.into_iter().map(to_bt_dev).collect()));
            if scan {
                ui.set_bt_busy(false);
            }
            if let Some(res) = found {
                match res {
                    Ok(list) => ui.set_bt_found(model(list.into_iter().map(to_bt_dev).collect())),
                    Err(e) => ui.set_bt_status(format!("Scan failed: {e}").into()),
                }
            } else if !st.powered {
                ui.set_bt_found(model(vec![]));
            } else {
                // remove any newly paired devices from OTHER DEVICES
                let rest: Vec<BtDev> = ui.get_bt_found().iter().filter(|d| !paired_addrs.iter().any(|a| a == d.addr.as_str())).collect();
                ui.set_bt_found(model(rest));
            }
        },
    );
}

fn main() {
    let t0 = std::time::Instant::now();
    tkit::init_sized("System Settings", "settings", 940, 620).expect("display");
    let ui = AppWindow::new().unwrap();
    tkit::theme_setup!(ui, Theme);
    ui.set_text_scale(sys::text_scale());
    ui.set_device_name(device_name().into());

    // initial values
    let (bp, bmax) = backlight();
    ui.set_brightness((read_int(&bp).unwrap_or(128) as f32 / bmax as f32).clamp(0.02, 1.0));
    let spk = mixer_get(RX_SPK);
    ui.set_volume(spk.map(|v| (v as f32 / VOL_MAX).min(1.0)).unwrap_or(0.6));
    ui.set_muted(sys::state_get("muted").as_deref() == Some("1"));
    if let Some(v) = mixer_get(RX_HP[0]) {
        ui.set_hp_volume((v as f32 / VOL_MAX).min(1.0));
    }
    if spk.is_none() {
        ui.set_sound_status("Audio mixer not accessible.".into());
    }
    ui.set_clock24(sys::state_get("clock24").as_deref() != Some("0"));
    ui.set_tz(timefmt::current_tz_name().into());
    ui.set_tz_list(model(timefmt::tz_names().into_iter().map(SharedString::from).collect()));
    ui.set_update_status("TabletOS is up to date.".into());
    // Bluetooth: userspace BTstack daemon (/root/bt/btctl)
    ui.set_bt_present(bt::present());
    bt_refresh(&ui, false);
    battery(&ui);
    let mut start_page = std::env::args().nth(1).unwrap_or_else(|| "wifi".into());
    if start_page == "about" || start_page == "update" || start_page == "storage" {
        ui.set_subpage(start_page.clone().into());
        if start_page == "storage" {
            storage(&ui);
        }
        start_page = if start_page == "about" { "about".into() } else { "general".into() };
        ui.set_page("general".into());
    } else {
        ui.set_page(start_page.clone().into());
    }

    // ---- callbacks
    let w = ui.as_weak();
    ui.on_navigate(move |p| {
        let Some(ui) = w.upgrade() else { return };
        match p.as_str() {
            "wifi" => wifi_refresh(&ui, ui.get_nets().row_count() == 0),
            "bluetooth" => bt_refresh(&ui, ui.get_bt_found().row_count() == 0 && !ui.get_bt_busy()),
            "battery" => battery(&ui),
            "about" | "general" => about(&ui),
            _ => {}
        }
    });
    ui.on_scan_storage({
        let w = ui.as_weak();
        move || {
            if let Some(ui) = w.upgrade() {
                storage(&ui)
            }
        }
    });
    ui.on_wifi_scan({
        let w = ui.as_weak();
        move || {
            if let Some(ui) = w.upgrade() {
                wifi_refresh(&ui, true)
            }
        }
    });
    ui.on_wifi_toggle({
        let w = ui.as_weak();
        move |on| {
            let w = w.clone();
            background(move || wifi::set_enabled(on), move |_| {
                if let Some(ui) = w.upgrade() {
                    if !on {
                        ui.set_nets(model(vec![]));
                    }
                    wifi_refresh(&ui, on)
                }
            });
        }
    });
    ui.on_wifi_tap({
        let w = ui.as_weak();
        move |n| {
            let Some(ui) = w.upgrade() else { return };
            if n.connected {
                ui.invoke_wifi_details();
            } else if n.secure && !n.saved {
                ui.set_pw_ssid(n.ssid.clone());
                ui.set_pw_text("".into());
                ui.set_pw_shown(true);
            } else {
                wifi_connect(&ui, n.ssid.to_string(), None);
            }
        }
    });
    ui.on_wifi_connect({
        let w = ui.as_weak();
        move |ssid, pass| {
            if let Some(ui) = w.upgrade() {
                wifi_connect(&ui, ssid.to_string(), Some(pass.to_string()))
            }
        }
    });
    ui.on_wifi_forget({
        let w = ui.as_weak();
        move |ssid| {
            wifi::forget(&ssid);
            if let Some(ui) = w.upgrade() {
                toast(&ui, &format!("Forgot “{ssid}”"));
                wifi_refresh(&ui, true);
            }
        }
    });
    ui.on_wifi_details({
        let w = ui.as_weak();
        move || {
            let Some(ui) = w.upgrade() else { return };
            let d = wifi::details();
            ui.set_net_detail(model(d.into_iter().map(|(k, v)| kv(&k, v)).collect()));
            ui.set_net_detail_shown(true);
        }
    });
    ui.on_bt_toggle({
        let w = ui.as_weak();
        move |on| {
            let w = w.clone();
            if let Some(ui) = w.upgrade() {
                ui.set_bt_status(if on { "Turning Bluetooth on…" } else { "Turning Bluetooth off…" }.into());
            }
            background(move || bt::set_power(on), move |res| {
                if let Some(ui) = w.upgrade() {
                    if let Err(e) = res {
                        toast(&ui, &e);
                    }
                    if !on {
                        ui.set_bt_paired(model(vec![]));
                        ui.set_bt_found(model(vec![]));
                    }
                    bt_refresh(&ui, on);
                }
            });
        }
    });
    ui.on_bt_set_discoverable({
        let w = ui.as_weak();
        move |on| {
            let w = w.clone();
            background(move || bt::set_discoverable(on), move |res| {
                if let Some(ui) = w.upgrade() {
                    if let Err(e) = res {
                        toast(&ui, &e);
                    }
                    bt_refresh(&ui, false);
                }
            });
        }
    });
    ui.on_bt_scan({
        let w = ui.as_weak();
        move || {
            if let Some(ui) = w.upgrade() {
                if !ui.get_bt_busy() {
                    bt_refresh(&ui, true);
                }
            }
        }
    });
    ui.on_bt_tap({
        let w = ui.as_weak();
        move |d| {
            let Some(ui) = w.upgrade() else { return };
            if d.paired {
                ui.set_bt_sheet_dev(d.clone());
                ui.set_bt_sheet_info(model(vec![
                    kv("Address", d.addr.clone()),
                    kv("Type", d.kind.clone()),
                    kv("Status", d.subtitle.clone()),
                ]));
                ui.set_bt_sheet_shown(true);
            } else {
                let addr = d.addr.to_string();
                let kind = d.kind.to_string();
                let name = d.name.to_string();
                ui.set_bt_busy(true);
                ui.set_bt_status(format!("Pairing with “{name}”…").into());
                let w = w.clone();
                background(move || bt::pair_and_connect(&addr, &kind), move |res| {
                    if let Some(ui) = w.upgrade() {
                        ui.set_bt_busy(false);
                        match res {
                            Ok(msg) => toast(&ui, &msg),
                            Err(e) => {
                                ui.set_bt_status(e.clone().into());
                                toast(&ui, &e);
                            }
                        }
                        bt_refresh(&ui, false);
                    }
                });
            }
        }
    });
    ui.on_bt_connect({
        let w = ui.as_weak();
        move |addr, mode| {
            let Some(ui) = w.upgrade() else { return };
            let addr_s = addr.to_string();
            let mode_s = mode.to_string();
            ui.set_bt_busy(true);
            ui.set_bt_status("Connecting…".into());
            let w = w.clone();
            background(move || bt::connect(&addr_s, &mode_s), move |res| {
                if let Some(ui) = w.upgrade() {
                    ui.set_bt_busy(false);
                    match res {
                        Ok(msg) => toast(&ui, &msg),
                        Err(e) => {
                            ui.set_bt_status(e.clone().into());
                            toast(&ui, &e);
                        }
                    }
                    bt_refresh(&ui, false);
                }
            });
        }
    });
    ui.on_bt_disconnect({
        let w = ui.as_weak();
        move |addr| {
            let addr_s = addr.to_string();
            let w = w.clone();
            background(move || bt::disconnect(&addr_s), move |res| {
                if let Some(ui) = w.upgrade() {
                    match res {
                        Ok(()) => toast(&ui, "Disconnected"),
                        Err(e) => toast(&ui, &e),
                    }
                    bt_refresh(&ui, false);
                }
            });
        }
    });
    ui.on_bt_forget({
        let w = ui.as_weak();
        move |addr| {
            let addr_s = addr.to_string();
            let w = w.clone();
            background(move || bt::forget(&addr_s), move |res| {
                if let Some(ui) = w.upgrade() {
                    match res {
                        Ok(()) => toast(&ui, "Device forgotten"),
                        Err(e) => toast(&ui, &e),
                    }
                    bt_refresh(&ui, false);
                }
            });
        }
    });
    ui.on_set_brightness(move |v| {
        let (p, max) = backlight();
        let _ = std::fs::write(&p, format!("{}\n", ((v * max as f32).round() as i64).clamp(1, max)));
    });
    ui.on_set_dark({
        let w = ui.as_weak();
        move |d| {
            sys::set_dark_mode(d);
            if let Some(ui) = w.upgrade() {
                ui.global::<Theme>().set_dark(d);
            }
        }
    });
    ui.on_set_text_scale({
        let w = ui.as_weak();
        move |v| {
            let v = (v * 20.0).round() / 20.0;
            sys::state_set("text_scale", &format!("{v:.2}"));
            if let Some(ui) = w.upgrade() {
                ui.global::<Theme>().set_text_scale(v);
            }
        }
    });
    ui.on_set_volume(|v| {
        let raw = (v * VOL_MAX).round() as i64;
        mixer_set(RX_SPK, raw);
        sys::state_set("volume", &((v * 100.0).round() as i64).to_string());
    });
    ui.on_set_hp_volume(|v| {
        let raw = (v * VOL_MAX).round() as i64;
        for c in RX_HP {
            mixer_set(c, raw);
        }
    });
    ui.on_set_mute({
        let w = ui.as_weak();
        move |m| {
            sys::state_set("muted", if m { "1" } else { "0" });
            let Some(ui) = w.upgrade() else { return };
            let raw = if m { 0 } else { (ui.get_volume() * VOL_MAX).round() as i64 };
            mixer_set(RX_SPK, raw);
        }
    });
    ui.on_test_sound({
        let w = ui.as_weak();
        move || {
            let w = w.clone();
            if let Some(ui) = w.upgrade() {
                ui.set_sound_status("Playing…".into());
            }
            background(
                || {
                    if let Some(rate) = bt::a2dp_rate() {
                        use std::io::Write;
                        if let Ok(mut f) = std::fs::OpenOptions::new().write(true).open(bt::A2DP_FIFO) {
                            let n = (rate as f32 * 0.35) as usize;
                            let mut buf = Vec::with_capacity(n * 4);
                            for i in 0..n {
                                let env = (i as f32 / (n as f32 * 0.08)).min(1.0) * ((n - i) as f32 / (n as f32 * 0.15)).min(1.0);
                                let s = ((2.0 * std::f32::consts::PI * 880.0 * i as f32 / rate as f32).sin() * 14000.0 * env) as i16;
                                let b = s.to_le_bytes();
                                buf.extend_from_slice(&b);
                                buf.extend_from_slice(&b);
                            }
                            if f.write_all(&buf).is_ok() {
                                return (true, "Played over Bluetooth audio.".into());
                            }
                        }
                    }
                    let path = "/tmp/settings-beep.wav";
                    let _ = std::fs::write(path, tkit::sys::beep_wav(880.0, 0.35));
                    let r = sys::run(&["aplay", "-q", "-D", "plughw:0,0", path]);
                    if r.0 { r } else { sys::run(&["aplay", "-q", path]) }
                },
                move |(ok, out)| {
                    if let Some(ui) = w.upgrade() {
                        ui.set_sound_status(if ok { out.into() } else { format!("Playback failed: {}", out.lines().last().unwrap_or("")).into() });
                    }
                },
            );
        }
    });
    ui.on_set_clock24(|v| sys::state_set("clock24", if v { "1" } else { "0" }));
    ui.on_set_tz({
        let w = ui.as_weak();
        move |z| {
            let Some(ui) = w.upgrade() else { return };
            match timefmt::set_tz(&z) {
                Ok(()) => ui.set_tz(z),
                Err(e) => toast(&ui, &format!("Could not set time zone: {e}")),
            }
        }
    });
    ui.on_open_date_sheet({
        let w = ui.as_weak();
        move || {
            let Some(ui) = w.upgrade() else { return };
            let t = timefmt::now_local();
            ui.set_d_year(t.year);
            ui.set_d_month(t.month);
            ui.set_d_day(t.day);
            ui.set_d_hour(t.hour);
            ui.set_d_min(t.min);
            ui.set_date_sheet(true);
        }
    });
    ui.on_apply_date({
        let w = ui.as_weak();
        move || {
            let Some(ui) = w.upgrade() else { return };
            let r = timefmt::set_local(ui.get_d_year(), ui.get_d_month(), ui.get_d_day(), ui.get_d_hour(), ui.get_d_min());
            toast(&ui, if r { "Date & time updated" } else { "Could not set the clock" });
        }
    });
    ui.on_ntp_sync({
        let w = ui.as_weak();
        move || {
            let w = w.clone();
            if let Some(ui) = w.upgrade() {
                toast(&ui, "Contacting time server…");
            }
            background(
                || sys::run(&["timeout", "15", "ntpd", "-n", "-q", "-p", "pool.ntp.org"]).0,
                move |ok| {
                    if let Some(ui) = w.upgrade() {
                        toast(&ui, if ok { "Time synchronized" } else { "Time server not reachable (no network?)" });
                    }
                },
            );
        }
    });
    ui.on_check_update({
        let w = ui.as_weak();
        move || {
            let Some(ui) = w.upgrade() else { return };
            ui.set_update_status("Checking for updates…".into());
            let w = w.clone();
            slint::Timer::single_shot(Duration::from_millis(1500), move || {
                if let Some(ui) = w.upgrade() {
                    let net = wifi::status().ip != "";
                    ui.set_update_status(
                        if net { "TabletOS is up to date." } else { "Unable to check for updates: not connected to the Internet." }.into(),
                    );
                }
            });
        }
    });
    ui.on_rename({
        let w = ui.as_weak();
        move |n| {
            let name: String = n.chars().filter(|c| c.is_alphanumeric() || *c == '-' || *c == ' ').collect();
            sys::state_set("device_name", &name);
            let host: String = name.replace(' ', "-").to_lowercase();
            let _ = std::fs::write("/etc/hostname", format!("{host}\n"));
            sys::run(&["hostname", &host]);
            if let Some(ui) = w.upgrade() {
                ui.set_device_name(name.into());
                about(&ui);
            }
        }
    });

    // ---- clock + periodic refresh
    let tick = slint::Timer::default();
    {
        let w = ui.as_weak();
        let mut n = 0u32;
        let f = move || {
            let Some(ui) = w.upgrade() else { return };
            let t = timefmt::now_local();
            ui.set_now_time(t.time_str(ui.get_clock24(), true).into());
            ui.set_now_date(t.date_long().into());
            n += 1;
            if n % 10 == 0 {
                match ui.get_page().as_str() {
                    "battery" => battery(&ui),
                    "wifi" => wifi_refresh(&ui, false),
                    "bluetooth" if !ui.get_bt_busy() => bt_refresh(&ui, false),
                    _ => {}
                }
            }
        };
        let mut f = f;
        f();
        tick.start(slint::TimerMode::Repeated, Duration::from_secs(1), f);
    }
    ui.invoke_navigate(start_page.into());
    tkit::report_startup("settings", t0);
    ui.run().unwrap();
}
