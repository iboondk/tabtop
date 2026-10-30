// Activity Monitor: processes, CPU per core, memory pressure. Reads /proc directly every 2 s.
slint::include_modules!();

use slint::{ComponentHandle, Model, ModelRc, VecModel};
use std::cell::RefCell;
use std::collections::HashMap;
use std::rc::Rc;
use std::time::Duration;
use tkit::sys::{human_bytes, read};

#[derive(Clone)]
struct P {
    pid: i32,
    name: String,
    cmd: String,
    ticks: u64,
    rss: u64,
    threads: i32,
    state: String,
    kernel: bool,
    cpu: f32,
}

#[derive(Default)]
struct Sampler {
    prev_ticks: HashMap<i32, u64>,
    prev_cpu: Vec<(u64, u64)>, // per core (busy, total); index 0 = aggregate
}

fn cpu_lines() -> Vec<(u64, u64)> {
    read("/proc/stat")
        .unwrap_or_default()
        .lines()
        .filter(|l| l.starts_with("cpu"))
        .map(|l| {
            let v: Vec<u64> = l.split_whitespace().skip(1).filter_map(|x| x.parse().ok()).collect();
            let total: u64 = v.iter().take(8).sum();
            let idle = v.get(3).copied().unwrap_or(0) + v.get(4).copied().unwrap_or(0);
            (total - idle, total)
        })
        .collect()
}

fn page_kb() -> u64 {
    (unsafe { libc::sysconf(libc::_SC_PAGESIZE) } as u64 / 1024).max(1)
}

fn read_procs() -> Vec<P> {
    let pk = page_kb();
    let mut v = vec![];
    let Ok(dir) = std::fs::read_dir("/proc") else { return v };
    for e in dir.flatten() {
        let Ok(pid) = e.file_name().to_string_lossy().parse::<i32>() else { continue };
        let Some(stat) = read(&format!("/proc/{pid}/stat")) else { continue };
        // name is inside parentheses and may contain spaces
        let (Some(a), Some(b)) = (stat.find('('), stat.rfind(')')) else { continue };
        let comm = stat[a + 1..b].to_string();
        let f: Vec<&str> = stat[b + 2..].split_whitespace().collect();
        if f.len() < 22 {
            continue;
        }
        let ticks = f[11].parse::<u64>().unwrap_or(0) + f[12].parse::<u64>().unwrap_or(0);
        let threads = f[17].parse().unwrap_or(1);
        let rss = f[21].parse::<u64>().unwrap_or(0) * pk * 1024;
        let cmdline = std::fs::read(format!("/proc/{pid}/cmdline")).unwrap_or_default();
        let kernel = cmdline.is_empty();
        let cmd = String::from_utf8_lossy(&cmdline).replace('\0', " ").trim().to_string();
        // nicer names: basename of argv0 when comm is truncated
        let mut name = comm.clone();
        if !kernel {
            let argv0 = cmd.split(' ').next().unwrap_or("");
            let base = argv0.rsplit('/').next().unwrap_or("");
            if base.len() > name.len() && base.starts_with(&name) {
                name = base.to_string();
            }
            // app run via /opt/apps/<id>/...
            if let Some(i) = cmd.find("/opt/apps/") {
                if let Some(id) = cmd[i + 10..].split('/').next() {
                    if name == "sh" || name.starts_with("python") {
                        name = id.to_string();
                    }
                }
            }
        }
        v.push(P { pid, name, cmd, ticks, rss, threads, state: f[0].to_string(), kernel, cpu: 0.0 });
    }
    v
}

fn main() {
    let t0 = std::time::Instant::now();
    tkit::init_sized("Activity Monitor", "activity", 1000, 640).expect("display");
    let ui = AppWindow::new().unwrap();
    tkit::theme_setup!(ui, Theme);

    let sampler = Rc::new(RefCell::new(Sampler::default()));
    let last: Rc<RefCell<Vec<P>>> = Rc::new(RefCell::new(vec![]));
    let rows = Rc::new(VecModel::<Proc>::default());
    ui.set_procs(ModelRc::from(rows.clone()));

    let present = {
        let ui = ui.as_weak();
        let last = last.clone();
        let rows = rows.clone();
        move || {
            let Some(ui) = ui.upgrade() else { return };
            let mut v: Vec<P> = last.borrow().clone();
            let show_k = ui.get_show_kernel();
            let filt = ui.get_filter().to_lowercase();
            v.retain(|p| (show_k || !p.kernel) && (filt.is_empty() || p.name.to_lowercase().contains(&filt) || p.pid.to_string() == filt));
            match ui.get_sort_index() {
                1 => v.sort_by(|a, b| b.cpu.partial_cmp(&a.cpu).unwrap().then(b.rss.cmp(&a.rss))),
                2 => v.sort_by(|a, b| a.name.to_lowercase().cmp(&b.name.to_lowercase())),
                _ => v.sort_by(|a, b| b.rss.cmp(&a.rss).then(a.pid.cmp(&b.pid))),
            }
            let new: Vec<Proc> = v
                .iter()
                .map(|p| Proc {
                    pid: p.pid,
                    name: p.name.clone().into(),
                    cmd: p.cmd.clone().into(),
                    cpu: format!("{:.1}", p.cpu).into(),
                    cpu_f: p.cpu,
                    mem: if p.rss == 0 { "—".into() } else { human_bytes(p.rss).into() },
                    mem_f: p.rss as f32,
                    threads: p.threads,
                    state: p.state.clone().into(),
                    kernel: p.kernel,
                })
                .collect();
            // update in place to keep the list scroll position
            let n = rows.row_count();
            for (i, r) in new.iter().enumerate() {
                if i < n {
                    if rows.row_data(i).as_ref() != Some(r) {
                        rows.set_row_data(i, r.clone());
                    }
                } else {
                    rows.push(r.clone());
                }
            }
            for _ in new.len()..n {
                rows.remove(rows.row_count() - 1);
            }
            ui.set_nprocs(format!("{}", last.borrow().len()).into());
        }
    };
    let present = Rc::new(present);

    let sample = {
        let ui = ui.as_weak();
        let sampler = sampler.clone();
        let last = last.clone();
        let present = present.clone();
        move || {
            let Some(ui) = ui.upgrade() else { return };
            let mut s = sampler.borrow_mut();
            // CPU
            let cpus = cpu_lines();
            let ncpu = (cpus.len().saturating_sub(1)).max(1);
            let mut fr = vec![];
            for (i, (busy, total)) in cpus.iter().enumerate() {
                let (pb, pt) = s.prev_cpu.get(i).copied().unwrap_or((0, 0));
                let f = if *total > pt { (busy - pb.min(*busy)) as f32 / (total - pt) as f32 } else { 0.0 };
                fr.push(f.clamp(0.0, 1.0));
            }
            let total_delta = cpus.first().map(|c| c.1).unwrap_or(0).saturating_sub(s.prev_cpu.first().map(|c| c.1).unwrap_or(0));
            s.prev_cpu = cpus;
            ui.set_cpu_total(fr.first().copied().unwrap_or(0.0));
            ui.set_cores(ModelRc::from(Rc::new(VecModel::from(fr.iter().skip(1).copied().collect::<Vec<f32>>()))));
            // processes
            let mut procs = read_procs();
            let wall = total_delta as f32 / ncpu as f32; // jiffies of one core
            let mut next = HashMap::new();
            for p in procs.iter_mut() {
                if let Some(prev) = s.prev_ticks.get(&p.pid) {
                    if wall > 0.0 {
                        p.cpu = (p.ticks.saturating_sub(*prev)) as f32 / wall * 100.0;
                    }
                }
                next.insert(p.pid, p.ticks);
            }
            s.prev_ticks = next;
            *last.borrow_mut() = procs;
            drop(s);
            // memory
            let mi = read("/proc/meminfo").unwrap_or_default();
            let g = |k: &str| mi.lines().find(|l| l.starts_with(k)).and_then(|l| l.split_whitespace().nth(1)?.parse::<u64>().ok()).unwrap_or(0) * 1024;
            let (tot, cached, buf) = (g("MemTotal:"), g("Cached:"), g("Buffers:"));
            let avail = if mi.contains("MemAvailable:") { g("MemAvailable:") } else { g("MemFree:") + buf + cached };
            let (st, sf) = (g("SwapTotal:"), g("SwapFree:"));
            let used = tot.saturating_sub(avail);
            ui.set_mem_used(human_bytes(used).into());
            ui.set_mem_total(human_bytes(tot).into());
            ui.set_mem_cached(human_bytes(cached + buf).into());
            ui.set_swap(if st == 0 { "None".into() } else { human_bytes(st - sf).into() });
            ui.set_mem_frac(if tot > 0 { used as f32 / tot as f32 } else { 0.0 });
            let af = if tot > 0 { avail as f32 / tot as f32 } else { 1.0 };
            ui.set_pressure(if af < 0.12 { 2 } else if af < 0.28 { 1 } else { 0 });
            let la = read("/proc/loadavg").unwrap_or_default();
            ui.set_load(la.split_whitespace().take(3).collect::<Vec<_>>().join("  ").into());
            present();
        }
    };
    sample();
    let timer = slint::Timer::default();
    timer.start(slint::TimerMode::Repeated, Duration::from_secs(2), sample);

    ui.on_resort({
        let p = present.clone();
        move |_| p()
    });
    ui.on_filter_changed({
        let p = present.clone();
        move |_| p()
    });
    ui.on_set_kernel({
        let p = present.clone();
        let w = ui.as_weak();
        move |v| {
            if let Some(ui) = w.upgrade() {
                ui.set_show_kernel(v);
            }
            p()
        }
    });
    ui.on_kill({
        let w = ui.as_weak();
        move |pid, force| {
            let r = unsafe { libc::kill(pid, if force { libc::SIGKILL } else { libc::SIGTERM }) };
            let Some(ui) = w.upgrade() else { return };
            let msg = if r == 0 { format!("Sent {} to {}", if force { "SIGKILL" } else { "SIGTERM" }, pid) } else { format!("Could not signal {pid}") };
            ui.set_toast(msg.into());
            ui.set_selected_pid(-1);
            let w2 = w.clone();
            slint::Timer::single_shot(Duration::from_millis(2200), move || {
                if let Some(ui) = w2.upgrade() {
                    ui.set_toast("".into());
                }
            });
        }
    });
    tkit::report_startup("activity", t0);
    ui.run().unwrap();
}
