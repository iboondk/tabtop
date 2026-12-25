//! Bluetooth via userspace BTstack daemon (/root/bt/btctl).
use std::collections::HashMap;
use std::path::Path;
use tkit::sys::{read, run, state_set};

const BTCTL: &str = "/root/bt/btctl";
const A2DP_ACTIVE: &str = "/root/bt/a2dp.active";
pub const A2DP_FIFO: &str = "/root/bt/a2dp.fifo";

pub struct Status {
    pub present: bool,
    pub powered: bool,
    pub discoverable: bool,
    pub address: String,
    pub connected: HashMap<String, String>, // addr -> "HID" | "Audio"
    pub note: String,
}

pub struct Dev {
    pub addr: String,
    pub name: String,
    pub kind: String,
    pub paired: bool,
    pub connected: bool,
    pub subtitle: String,
}

pub fn present() -> bool {
    Path::new(BTCTL).exists()
}

pub fn a2dp_rate() -> Option<u32> {
    read(A2DP_ACTIVE).and_then(|s| s.trim().parse::<u32>().ok()).filter(|&r| r >= 8000)
}

fn ctl(args: &[&str]) -> (bool, String) {
    let mut v = vec![BTCTL];
    v.extend_from_slice(args);
    run(&v)
}

fn kind_label(kind: &str) -> &'static str {
    match kind {
        "input" => "Keyboard / Mouse",
        "audio" => "Audio",
        "computer" => "Computer",
        "phone" => "Phone",
        "wearable" => "Wearable",
        "imaging" => "Imaging",
        "network" => "Network",
        _ => "Bluetooth Device",
    }
}

pub fn status() -> Status {
    if !present() {
        return Status {
            present: false,
            powered: false,
            discoverable: false,
            address: String::new(),
            connected: HashMap::new(),
            note: "Bluetooth daemon is not installed.".into(),
        };
    }
    let (ok, out) = ctl(&["status"]);
    let mut st = Status {
        present: true,
        powered: false,
        discoverable: false,
        address: String::new(),
        connected: HashMap::new(),
        note: String::new(),
    };
    if !ok {
        st.note = "Bluetooth daemon is off. Turn Bluetooth on to start it.".into();
        return st;
    }
    for l in out.lines() {
        let l = l.trim();
        if let Some(v) = l.strip_prefix("power ") {
            st.powered = v == "on";
        } else if let Some(v) = l.strip_prefix("discoverable ") {
            st.discoverable = v == "on";
        } else if let Some(v) = l.strip_prefix("address ") {
            st.address = v.to_uppercase();
        } else if let Some(rest) = l.strip_prefix("connected ") {
            let mut it = rest.split_whitespace();
            if let (Some(addr), Some(mode)) = (it.next(), it.next()) {
                let m = match mode {
                    "hid" => "HID",
                    "audio" => "Audio",
                    other => other,
                };
                st.connected.insert(addr.to_uppercase(), m.to_string());
            }
        }
    }
    st.note = if !st.powered {
        "Bluetooth is turned off.".into()
    } else if st.discoverable {
        if st.address.is_empty() {
            "Now discoverable as “TabTop”.".into()
        } else {
            format!("Now discoverable as “TabTop” · {}", st.address)
        }
    } else if !st.address.is_empty() {
        format!("Ready · {}", st.address)
    } else {
        "Ready.".into()
    };
    st
}

pub fn set_power(on: bool) -> Result<(), String> {
    if on {
        let (ok, _) = ctl(&["status"]);
        if !ok {
            let (sok, sout) = ctl(&["start"]);
            if !sok {
                return Err(sout.lines().last().unwrap_or("Could not start Bluetooth daemon").into());
            }
        }
        let (ok, out) = ctl(&["power", "on"]);
        state_set("bluetooth", if ok { "1" } else { "0" });
        if ok { Ok(()) } else { Err(out.lines().last().unwrap_or("Failed to enable Bluetooth").into()) }
    } else {
        let (ok, out) = ctl(&["power", "off"]);
        state_set("bluetooth", "0");
        if ok { Ok(()) } else { Err(out.lines().last().unwrap_or("Failed to disable Bluetooth").into()) }
    }
}

pub fn set_discoverable(on: bool) -> Result<(), String> {
    let (ok, out) = ctl(&["discoverable", if on { "on" } else { "off" }]);
    if ok { Ok(()) } else { Err(out.lines().last().unwrap_or("Failed to change discoverable mode").into()) }
}

pub fn paired(st: &Status) -> Vec<Dev> {
    if !st.powered {
        return vec![];
    }
    let (ok, out) = ctl(&["list"]);
    if !ok {
        return vec![];
    }
    let mut v = vec![];
    for l in out.lines() {
        let Some(rest) = l.trim().strip_prefix("paired ") else { continue };
        let mut parts = rest.splitn(4, ' ');
        let (Some(addr), Some(kind), Some(con), Some(name)) = (parts.next(), parts.next(), parts.next(), parts.next()) else {
            continue;
        };
        let addr_u = addr.to_uppercase();
        let connected = con == "connected" || st.connected.contains_key(&addr_u);
        let subtitle = if connected {
            match st.connected.get(&addr_u) {
                Some(m) => format!("Connected · {m}"),
                None => "Connected".into(),
            }
        } else {
            format!("Not Connected · {}", kind_label(kind))
        };
        let clean_name = if name.is_empty() || name == "(unknown)" { addr_u.clone() } else { name.to_string() };
        v.push(Dev {
            addr: addr_u,
            name: clean_name,
            kind: kind.to_string(),
            paired: true,
            connected,
            subtitle,
        });
    }
    v.sort_by(|a, b| b.connected.cmp(&a.connected).then_with(|| a.name.to_lowercase().cmp(&b.name.to_lowercase())));
    v
}

pub fn scan(secs: u32, paired_addrs: &[String]) -> Result<Vec<Dev>, String> {
    let s = secs.to_string();
    let (ok, out) = ctl(&["scan", &s]);
    if !ok && !out.contains("device ") {
        let err = out.lines().find(|l| l.starts_with("error ")).unwrap_or("Bluetooth scan failed");
        return Err(err.trim_start_matches("error ").to_string());
    }
    let mut v = vec![];
    let mut seen = std::collections::HashSet::new();
    for l in out.lines() {
        let Some(rest) = l.trim().strip_prefix("device ") else { continue };
        let mut parts = rest.splitn(3, ' ');
        let (Some(addr), Some(kind), Some(name)) = (parts.next(), parts.next(), parts.next()) else {
            continue;
        };
        let addr_u = addr.to_uppercase();
        if paired_addrs.iter().any(|p| p == &addr_u) || !seen.insert(addr_u.clone()) {
            continue;
        }
        let clean_name = if name.is_empty() || name == "(unknown)" { addr_u.clone() } else { name.to_string() };
        v.push(Dev {
            addr: addr_u,
            name: clean_name,
            kind: kind.to_string(),
            paired: false,
            connected: false,
            subtitle: kind_label(kind).to_string(),
        });
    }
    v.sort_by(|a, b| a.name.to_lowercase().cmp(&b.name.to_lowercase()));
    Ok(v)
}

fn parse_reply(out: &str) -> Result<String, String> {
    let last = out.lines().rev().find(|l| !l.trim().is_empty()).unwrap_or("").trim();
    if let Some(err) = last.strip_prefix("error ") {
        Err(err.to_string())
    } else if let Some(ok) = last.strip_prefix("ok") {
        Ok(ok.trim().to_string())
    } else if out.contains("ok ") {
        Ok(String::new())
    } else {
        Err(if last.is_empty() { "No response from Bluetooth daemon".into() } else { last.to_string() })
    }
}

pub fn connect(addr: &str, mode: &str) -> Result<String, String> {
    let (_, out) = if mode.is_empty() {
        ctl(&["connect", addr])
    } else {
        ctl(&["connect", addr, mode])
    };
    parse_reply(&out).map(|msg| {
        if msg.starts_with("hid ") {
            "Connected (Keyboard / Mouse)".into()
        } else if msg.starts_with("audio ") {
            "Connected (Bluetooth Audio)".into()
        } else {
            "Connected".into()
        }
    })
}

pub fn pair_and_connect(addr: &str, kind: &str) -> Result<String, String> {
    let (_, pout) = ctl(&["pair", addr]);
    if let Err(e) = parse_reply(&pout) {
        return Err(format!("Pairing failed: {e}"));
    }
    let mode = match kind {
        "input" => "hid",
        "audio" => "audio",
        _ => "",
    };
    match connect(addr, mode) {
        Ok(msg) => Ok(format!("Paired · {msg}")),
        Err(e) => Ok(format!("Paired (connect: {e})")),
    }
}

pub fn disconnect(addr: &str) -> Result<(), String> {
    let (_, out) = ctl(&["disconnect", addr]);
    parse_reply(&out).map(|_| ())
}

pub fn forget(addr: &str) -> Result<(), String> {
    let (_, out) = ctl(&["remove", addr]);
    parse_reply(&out).map(|_| ())
}
