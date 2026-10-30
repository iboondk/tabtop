//! Wall-clock helpers without tzdata: fixed-offset zones "UTC+02:00".
//! Settings writes /etc/localtime as a TZif file and remembers the name in state "tz".
use std::time::{SystemTime, UNIX_EPOCH};

#[derive(Clone, Copy, Debug, Default)]
pub struct Tm {
    pub year: i32,
    pub month: i32,
    pub day: i32,
    pub hour: i32,
    pub min: i32,
    pub sec: i32,
    pub wday: i32, // 0 = Sunday
}

pub const MONTHS: [&str; 12] = ["January", "February", "March", "April", "May", "June", "July", "August", "September", "October", "November", "December"];
pub const DAYS: [&str; 7] = ["Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday"];

pub fn days_from_civil(y: i32, m: i32, d: i32) -> i64 {
    let y = if m <= 2 { y - 1 } else { y } as i64;
    let era = if y >= 0 { y } else { y - 399 } / 400;
    let yoe = y - era * 400;
    let m = m as i64;
    let doy = (153 * (if m > 2 { m - 3 } else { m + 9 }) + 2) / 5 + d as i64 - 1;
    let doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    era * 146097 + doe - 719468
}

pub fn civil_from_days(z: i64) -> (i32, i32, i32) {
    let z = z + 719468;
    let era = if z >= 0 { z } else { z - 146096 } / 146097;
    let doe = z - era * 146097;
    let yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    let y = yoe + era * 400;
    let doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    let mp = (5 * doy + 2) / 153;
    let d = doy - (153 * mp + 2) / 5 + 1;
    let m = if mp < 10 { mp + 3 } else { mp - 9 };
    ((if m <= 2 { y + 1 } else { y }) as i32, m as i32, d as i32)
}

pub fn days_in_month(y: i32, m: i32) -> i32 {
    match m {
        2 => if (y % 4 == 0 && y % 100 != 0) || y % 400 == 0 { 29 } else { 28 },
        4 | 6 | 9 | 11 => 30,
        _ => 31,
    }
}

/// Weekday of a civil date (0 = Sunday)
pub fn weekday(y: i32, m: i32, d: i32) -> i32 {
    ((days_from_civil(y, m, d) + 4).rem_euclid(7)) as i32
}

pub fn tm_from_unix(t: i64) -> Tm {
    let days = t.div_euclid(86400);
    let s = t.rem_euclid(86400);
    let (year, month, day) = civil_from_days(days);
    Tm { year, month, day, hour: (s / 3600) as i32, min: (s / 60 % 60) as i32, sec: (s % 60) as i32, wday: ((days + 4).rem_euclid(7)) as i32 }
}

pub fn unix_now() -> i64 {
    SystemTime::now().duration_since(UNIX_EPOCH).map(|d| d.as_secs() as i64).unwrap_or(0)
}

pub fn unix_now_f() -> f64 {
    SystemTime::now().duration_since(UNIX_EPOCH).map(|d| d.as_secs_f64()).unwrap_or(0.0)
}

/// "UTC+02:00" -> +120 minutes
pub fn parse_tz(name: &str) -> Option<i32> {
    let r = name.strip_prefix("UTC")?;
    if r.is_empty() {
        return Some(0);
    }
    let sign = if r.starts_with('-') { -1 } else { 1 };
    let r = &r[1..];
    let (h, m) = r.split_once(':').unwrap_or((r, "0"));
    Some(sign * (h.parse::<i32>().ok()? * 60 + m.parse::<i32>().ok()?))
}

pub fn tz_name(mins: i32) -> String {
    if mins == 0 {
        return "UTC".into();
    }
    format!("UTC{}{:02}:{:02}", if mins < 0 { '-' } else { '+' }, mins.abs() / 60, mins.abs() % 60)
}

pub fn tz_names() -> Vec<String> {
    let mut v: Vec<i32> = (-12..=14).map(|h| h * 60).collect();
    v.extend([-570, -210, 210, 270, 330, 345, 390, 570, 630]);
    v.sort();
    v.into_iter().map(tz_name).collect()
}

pub fn current_tz_name() -> String {
    crate::sys::state_get("tz").filter(|s| parse_tz(s).is_some()).unwrap_or_else(|| tz_name(system_offset_mins()))
}

/// Local UTC offset: the zone chosen in Settings, else what libc derives from /etc/localtime / TZ.
pub fn offset_mins() -> i32 {
    if let Some(m) = crate::sys::state_get("tz").and_then(|s| parse_tz(&s)) {
        return m;
    }
    system_offset_mins()
}

pub fn system_offset_mins() -> i32 {
    let t: libc::time_t = unix_now() as libc::time_t;
    let mut tm: libc::tm = unsafe { std::mem::zeroed() };
    unsafe { libc::localtime_r(&t, &mut tm) };
    (tm.tm_gmtoff / 60) as i32
}

pub fn now_local() -> Tm {
    tm_from_unix(unix_now() + offset_mins() as i64 * 60)
}

/// A minimal TZif v2 file for a fixed UTC offset (musl reads /etc/localtime).
pub fn tzif(mins: i32) -> Vec<u8> {
    let abbr = if mins == 0 { "UTC".to_string() } else { format!("{}{:02}{}", if mins < 0 { '-' } else { '+' }, mins.abs() / 60, if mins % 60 != 0 { format!("{:02}", mins.abs() % 60) } else { String::new() }) };
    let posix = if mins == 0 { "UTC0".to_string() } else {
        let m = -mins; // POSIX sign is inverted
        format!("<{abbr}>{}{}{}", if m < 0 { "-" } else { "" }, m.abs() / 60, if m % 60 != 0 { format!(":{:02}", m.abs() % 60) } else { String::new() })
    };
    let mut block = Vec::new();
    let hdr = |v: &mut Vec<u8>, ver: u8| {
        v.extend_from_slice(b"TZif");
        v.push(ver);
        v.extend_from_slice(&[0u8; 15]);
        for c in [0u32, 0, 0, 0, 1, abbr.len() as u32 + 1] {
            v.extend_from_slice(&c.to_be_bytes());
        }
        v.extend_from_slice(&(mins * 60).to_be_bytes());
        v.push(0);
        v.push(0);
        v.extend_from_slice(abbr.as_bytes());
        v.push(0);
    };
    hdr(&mut block, b'2');
    hdr(&mut block, b'2');
    block.push(b'\n');
    block.extend_from_slice(posix.as_bytes());
    block.push(b'\n');
    block
}

pub fn set_tz(name: &str) -> Result<(), String> {
    let mins = parse_tz(name).ok_or("bad zone")?;
    let _ = std::fs::remove_file("/etc/localtime");
    std::fs::write("/etc/localtime", tzif(mins)).map_err(|e| e.to_string())?;
    crate::sys::state_set("tz", name);
    Ok(())
}

/// Set the system clock from local wall time (uses busybox date with UTC to avoid tz caching).
pub fn set_local(y: i32, mo: i32, d: i32, h: i32, mi: i32) -> bool {
    let d = d.min(days_in_month(y, mo));
    let t = days_from_civil(y, mo, d) * 86400 + h as i64 * 3600 + mi as i64 * 60 - offset_mins() as i64 * 60;
    let tm = tm_from_unix(t);
    let s = format!("{:04}-{:02}-{:02} {:02}:{:02}:00", tm.year, tm.month, tm.day, tm.hour, tm.min);
    let ok = crate::sys::run(&["date", "-u", "-s", &s]).0;
    if ok {
        crate::sys::run(&["hwclock", "-w", "-u"]);
    }
    ok
}

impl Tm {
    pub fn time_str(&self, h24: bool, secs: bool) -> String {
        let s = if secs { format!(":{:02}", self.sec) } else { String::new() };
        if h24 {
            format!("{:02}:{:02}{}", self.hour, self.min, s)
        } else {
            let h = if self.hour % 12 == 0 { 12 } else { self.hour % 12 };
            format!("{}:{:02}{} {}", h, self.min, s, if self.hour < 12 { "AM" } else { "PM" })
        }
    }
    pub fn date_long(&self) -> String {
        format!("{}, {} {} {}", DAYS[self.wday as usize], self.day, MONTHS[(self.month - 1) as usize], self.year)
    }
}
