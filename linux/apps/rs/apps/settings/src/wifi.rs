//! Wi-Fi via wpa_cli (wpa_supplicant is started by the system), iw as scan fallback.
use tkit::sys::{read, run, sysfs};

const IF: &str = "wlan0";
const CONF: &str = "/etc/wpa_supplicant/wpa_supplicant.conf";

pub struct Status {
    pub up: bool,
    pub ssid: String,
    pub ip: String,
    pub note: String,
}

pub struct Ap {
    pub ssid: String,
    pub dbm: i32,
    pub bars: i32,
    pub secure: bool,
}

pub fn present() -> bool {
    std::path::Path::new(&sysfs("class/net/wlan0")).exists()
}

fn cli(args: &[&str]) -> (bool, String) {
    let mut v = vec!["wpa_cli", "-i", IF];
    v.extend_from_slice(args);
    let (ok, out) = run(&v);
    let ok = ok && !out.contains("FAIL") && !out.contains("Failed to connect");
    (ok, out)
}

fn supplicant_running() -> bool {
    cli(&["ping"]).1.contains("PONG")
}

fn ensure_supplicant() -> Result<(), String> {
    if supplicant_running() {
        return Ok(());
    }
    if !std::path::Path::new(CONF).exists() {
        let _ = std::fs::write(CONF, "ctrl_interface=/var/run/wpa_supplicant\nupdate_config=1\n");
    }
    run(&["ip", "link", "set", IF, "up"]);
    let (ok, out) = run(&["wpa_supplicant", "-B", "-i", IF, "-D", "nl80211,wext", "-c", CONF]);
    std::thread::sleep(std::time::Duration::from_millis(800));
    if ok && supplicant_running() {
        Ok(())
    } else {
        Err(format!("wpa_supplicant not running: {}", out.lines().last().unwrap_or("")))
    }
}

fn ip4() -> String {
    let out = run(&["ip", "-4", "-o", "addr", "show", IF]).1;
    out.split_whitespace().skip_while(|w| *w != "inet").nth(1).map(|s| s.split('/').next().unwrap_or("").to_string()).unwrap_or_default()
}

pub fn status() -> Status {
    let flags = read(&sysfs("class/net/wlan0/flags")).and_then(|s| i64::from_str_radix(s.trim().trim_start_matches("0x"), 16).ok()).unwrap_or(0);
    let up = flags & 1 == 1;
    let mut st = Status { up, ssid: String::new(), ip: String::new(), note: String::new() };
    if !up {
        return st;
    }
    let (ok, out) = cli(&["status"]);
    if ok {
        let mut state = "";
        for l in out.lines() {
            if let Some(v) = l.strip_prefix("ssid=") {
                st.ssid = v.to_string();
            } else if let Some(v) = l.strip_prefix("wpa_state=") {
                state = if v == "COMPLETED" { "ok" } else if v == "DISCONNECTED" || v == "INACTIVE" { "" } else { "busy" };
            } else if let Some(v) = l.strip_prefix("ip_address=") {
                st.ip = v.to_string();
            }
        }
        if state == "" {
            st.ssid.clear();
        } else if state == "busy" {
            st.note = "Connecting…".into();
        }
    } else {
        let link = run(&["iw", "dev", IF, "link"]).1;
        st.ssid = link.lines().find_map(|l| l.trim().strip_prefix("SSID: ").map(String::from)).unwrap_or_default();
        st.note = "wpa_supplicant is not running.".into();
    }
    if st.ip.is_empty() {
        st.ip = ip4();
    }
    st
}

fn bars(dbm: i32) -> i32 {
    match dbm {
        d if d >= -55 => 4,
        d if d >= -67 => 3,
        d if d >= -77 => 2,
        _ => 1,
    }
}

fn unescape(s: &str) -> String {
    // iw / wpa_cli print non-ASCII as \xNN
    let b = s.as_bytes();
    let mut out = Vec::new();
    let mut i = 0;
    while i < b.len() {
        if b[i] == b'\\' && i + 3 < b.len() && b[i + 1] == b'x' {
            if let Ok(v) = u8::from_str_radix(&s[i + 2..i + 4], 16) {
                out.push(v);
                i += 4;
                continue;
            }
        }
        out.push(b[i]);
        i += 1;
    }
    String::from_utf8_lossy(&out).into_owned()
}

pub fn scan() -> Result<Vec<Ap>, String> {
    let mut aps: Vec<Ap> = vec![];
    if supplicant_running() {
        cli(&["scan"]);
        std::thread::sleep(std::time::Duration::from_millis(3500));
        let out = cli(&["scan_results"]).1;
        for l in out.lines().skip(1) {
            let f: Vec<&str> = l.split('\t').collect();
            if f.len() < 5 || f[4].is_empty() {
                continue;
            }
            let dbm: i32 = f[2].parse().unwrap_or(-90);
            let dbm = if dbm > 0 { dbm - 256 } else { dbm };
            aps.push(Ap { ssid: unescape(f[4]), dbm, bars: bars(dbm), secure: f[3].contains("WPA") || f[3].contains("WEP") || f[3].contains("RSN") });
        }
    }
    if aps.is_empty() {
        let (ok, out) = run(&["iw", "dev", IF, "scan"]);
        if !ok && aps.is_empty() {
            return Err(out.lines().last().unwrap_or("iw failed").to_string());
        }
        let mut cur: Option<Ap> = None;
        for l in out.lines() {
            let t = l.trim();
            if l.starts_with("BSS ") {
                if let Some(a) = cur.take() {
                    aps.push(a);
                }
                cur = Some(Ap { ssid: String::new(), dbm: -90, bars: 1, secure: false });
            } else if let Some(a) = cur.as_mut() {
                if let Some(v) = t.strip_prefix("signal: ") {
                    a.dbm = v.split('.').next().and_then(|x| x.trim().parse().ok()).unwrap_or(-90);
                    a.bars = bars(a.dbm);
                } else if let Some(v) = t.strip_prefix("SSID: ") {
                    a.ssid = unescape(v);
                } else if t.starts_with("RSN:") || t.starts_with("WPA:") || (t.starts_with("capability:") && t.contains("Privacy")) {
                    a.secure = true;
                }
            }
        }
        if let Some(a) = cur {
            aps.push(a);
        }
    }
    aps.retain(|a| !a.ssid.is_empty() && !a.ssid.chars().all(|c| c == '\0'));
    aps.sort_by(|a, b| b.dbm.cmp(&a.dbm));
    let mut seen = std::collections::HashSet::new();
    aps.retain(|a| seen.insert(a.ssid.clone()));
    Ok(aps)
}

/// (id, ssid) of networks stored in wpa_supplicant
fn networks() -> Vec<(String, String)> {
    cli(&["list_networks"]).1.lines().skip(1).filter_map(|l| {
        let f: Vec<&str> = l.split('\t').collect();
        (f.len() >= 2).then(|| (f[0].to_string(), unescape(f[1])))
    }).collect()
}

pub fn saved() -> Vec<String> {
    networks().into_iter().map(|n| n.1).collect()
}

fn hex(s: &str) -> String {
    s.bytes().map(|b| format!("{b:02x}")).collect()
}

pub fn connect(ssid: &str, pass: Option<&str>) -> Result<String, String> {
    ensure_supplicant()?;
    let id = match networks().into_iter().find(|n| n.1 == ssid) {
        Some((id, _)) if pass.is_none() => id,
        existing => {
            if let Some((id, _)) = existing {
                cli(&["remove_network", &id]);
            }
            let (ok, out) = cli(&["add_network"]);
            let id = out.lines().last().unwrap_or("").trim().to_string();
            if !ok || id.parse::<u32>().is_err() {
                return Err("Could not add network".into());
            }
            // hex-encoded SSID avoids any quoting problems
            cli(&["set_network", &id, "ssid", &hex(ssid)]);
            match pass {
                Some(p) if !p.is_empty() => {
                    let quoted = format!("\"{p}\"");
                    if !cli(&["set_network", &id, "psk", &quoted]).0 {
                        cli(&["remove_network", &id]);
                        return Err("Invalid password".into());
                    }
                }
                _ => {
                    cli(&["set_network", &id, "key_mgmt", "NONE"]);
                }
            }
            id
        }
    };
    cli(&["enable_network", &id]);
    if !cli(&["select_network", &id]).0 {
        return Err("Could not select network".into());
    }
    cli(&["save_config"]);
    // wait for association
    let mut assoc = false;
    for _ in 0..30 {
        std::thread::sleep(std::time::Duration::from_millis(500));
        let st = cli(&["status"]).1;
        if st.contains("wpa_state=COMPLETED") {
            assoc = true;
            break;
        }
    }
    if !assoc {
        return Err(format!("Could not join “{ssid}”. Check the password."));
    }
    // DHCP: prefer dhcpcd, fall back to busybox udhcpc
    if ip4().is_empty() {
        let (ok, _) = run(&["timeout", "20", "dhcpcd", "-4", "-w", IF]);
        if !ok || ip4().is_empty() {
            run(&["timeout", "20", "udhcpc", "-i", IF, "-n", "-q", "-t", "6"]);
        }
    }
    let ip = ip4();
    if ip.is_empty() {
        Err(format!("Joined “{ssid}” but got no IP address"))
    } else {
        Ok(format!("Connected to “{ssid}” ({ip})"))
    }
}

pub fn forget(ssid: &str) {
    for (id, s) in networks() {
        if s == ssid {
            cli(&["remove_network", &id]);
        }
    }
    cli(&["save_config"]);
}

pub fn set_enabled(on: bool) {
    if on {
        run(&["ip", "link", "set", IF, "up"]);
        cli(&["enable_network", "all"]);
        cli(&["reconnect"]);
    } else {
        cli(&["disconnect"]);
        run(&["ip", "link", "set", IF, "down"]);
    }
}

pub fn details() -> Vec<(String, String)> {
    let mut v = vec![];
    let st = cli(&["status"]).1;
    let get = |k: &str| st.lines().find_map(|l| l.strip_prefix(k).map(String::from)).unwrap_or_default();
    v.push(("IP Address".into(), ip4()));
    let route = run(&["ip", "-4", "route", "show", "default"]).1;
    v.push(("Router".into(), route.split_whitespace().nth(2).unwrap_or("—").to_string()));
    let link = run(&["iw", "dev", IF, "link"]).1;
    let sig = link.lines().find_map(|l| l.trim().strip_prefix("signal: ").map(String::from)).unwrap_or_default();
    let br = link.lines().find_map(|l| l.trim().strip_prefix("tx bitrate: ").map(String::from)).unwrap_or_default();
    if !sig.is_empty() {
        v.push(("Signal".into(), sig));
    }
    if !br.is_empty() {
        v.push(("Link Speed".into(), br.split(" MBit/s").next().unwrap_or("").to_string() + " Mbps"));
    }
    let freq = get("freq=");
    if !freq.is_empty() {
        v.push(("Frequency".into(), format!("{freq} MHz")));
    }
    v.push(("Security".into(), get("key_mgmt=")));
    v.push(("BSSID".into(), get("bssid=").to_uppercase()));
    let dns: Vec<String> = read("/etc/resolv.conf").unwrap_or_default().lines().filter_map(|l| l.strip_prefix("nameserver ").map(|s| s.trim().to_string())).collect();
    v.push(("DNS".into(), if dns.is_empty() { "—".into() } else { dns.join(", ") }));
    v.retain(|(_, b)| !b.is_empty());
    v
}
