use std::time::Instant;
slint::slint! {
    import { Switch, Slider, ScrollView } from "std-widgets.slint";
    export component Hello inherits Window {
        default-font-family: "Inter Variable";
        default-font-size: 17px;
        background: #F2F2F7;
        callback shown();
        ScrollView {
            VerticalLayout {
                padding: 20px; spacing: 6px;
                Text { text: "Hello"; font-size: 34px; font-weight: 700; }
                for i in 20: Rectangle { height: 44px; background: white; border-radius: 12px;
                    Text { x: 16px; text: "Row " + i; } }
                Switch { text: "Switch"; }
                Slider { value: 40; }
            }
        }
    }
}
fn main() {
    let t0 = Instant::now();
    tkit::init("Hello", "hello").unwrap();
    let ui = Hello::new().unwrap();
    slint::Timer::single_shot(std::time::Duration::from_millis(0), move || {
        eprintln!("first-frame-loop {:.2}s", t0.elapsed().as_secs_f32());
    });
    slint::Timer::single_shot(std::time::Duration::from_millis(1500), move || {
        eprintln!("rss {} kB", tkit::sys::self_rss_kb());
        if std::env::var("HOLD").is_err() { let _ = slint::quit_event_loop(); }
    });
    ui.run().unwrap();
}
