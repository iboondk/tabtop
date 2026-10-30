// Power: small sheet with Lock / Restart / Shut Down (busybox reboot -f / poweroff -f after sync).
slint::include_modules!();
use slint::ComponentHandle;

fn main() {
    let t0 = std::time::Instant::now();
    std::env::set_var("TK_GEOMETRY", "520x230");
    std::env::set_var("TK_WINTYPE", "dialog");
    tkit::init("Power", "power").expect("display");
    let ui = AppWindow::new().unwrap();
    tkit::theme_setup!(ui, Theme);
    let w = ui.as_weak();
    ui.on_act(move |a| {
        let Some(ui) = w.upgrade() else { return };
        match a.as_str() {
            "lock" => {
                let _ = slint::quit_event_loop();
                tkit::sys::spawn_detached("/root/ui/bin/shellctl lock");
            }
            "restart" | "poweroff" => {
                ui.set_busy(if a == "restart" { "Restarting…".into() } else { "Shutting down…".into() });
                let cmd = if a == "restart" { "reboot" } else { "poweroff" };
                slint::Timer::single_shot(std::time::Duration::from_millis(300), move || {
                    tkit::sys::run(&["sync"]);
                    if std::env::var("POWER_DRY_RUN").is_ok() {
                        eprintln!("dry run: {cmd} -f");
                        let _ = slint::quit_event_loop();
                        return;
                    }
                    tkit::sys::run(&[cmd, "-f"]);
                });
            }
            _ => {
                let _ = slint::quit_event_loop();
            }
        }
    });
    tkit::report_startup("power", t0);
    ui.run().unwrap();
}
