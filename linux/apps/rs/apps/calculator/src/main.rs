// Calculator: iOS-like round keys, basic + scientific pad (landscape).
slint::include_modules!();

use slint::ComponentHandle;
use std::cell::RefCell;
use std::rc::Rc;

#[derive(Default)]
struct Calc {
    expr: String,  // committed part, e.g. "12+(3×"
    entry: String, // number being typed / last result
    just_eval: bool,
    mem: f64,
    rad: bool,
    error: bool,
}

fn is_op(c: char) -> bool {
    matches!(c, '+' | '−' | '×' | '÷' | '^')
}

// ---------------------------------------------------------------- evaluator
struct Parser<'a> {
    s: &'a [char],
    i: usize,
}

impl Parser<'_> {
    fn peek(&self) -> Option<char> {
        self.s.get(self.i).copied()
    }
    fn expr(&mut self) -> Result<f64, ()> {
        let mut v = self.term()?;
        while let Some(c) = self.peek() {
            if c == '+' || c == '−' {
                self.i += 1;
                let r = self.term()?;
                v = if c == '+' { v + r } else { v - r };
            } else {
                break;
            }
        }
        Ok(v)
    }
    fn term(&mut self) -> Result<f64, ()> {
        let mut v = self.power()?;
        while let Some(c) = self.peek() {
            if c == '×' || c == '÷' {
                self.i += 1;
                let r = self.power()?;
                v = if c == '×' { v * r } else { v / r };
            } else if c == '(' {
                v *= self.power()?; // implicit multiplication
            } else {
                break;
            }
        }
        Ok(v)
    }
    fn power(&mut self) -> Result<f64, ()> {
        let b = self.unary()?;
        if self.peek() == Some('^') {
            self.i += 1;
            let e = self.power()?;
            return Ok(b.powf(e));
        }
        Ok(b)
    }
    fn unary(&mut self) -> Result<f64, ()> {
        if self.peek() == Some('−') || self.peek() == Some('-') {
            self.i += 1;
            return Ok(-self.unary()?);
        }
        self.atom()
    }
    fn atom(&mut self) -> Result<f64, ()> {
        match self.peek() {
            Some('(') => {
                self.i += 1;
                let v = self.expr()?;
                if self.peek() == Some(')') {
                    self.i += 1;
                }
                Ok(v)
            }
            Some(c) if c.is_ascii_digit() || c == '.' => {
                let st = self.i;
                while let Some(c) = self.peek() {
                    let prev = if self.i > st { self.s[self.i - 1] } else { ' ' };
                    if c.is_ascii_digit() || c == '.' || c == 'e' || ((c == '-' || c == '+') && prev == 'e') {
                        self.i += 1;
                    } else {
                        break;
                    }
                }
                let t: String = self.s[st..self.i].iter().collect();
                t.parse().map_err(|_| ())
            }
            _ => Err(()),
        }
    }
}

fn eval(s: &str) -> Option<f64> {
    let mut s: String = s.replace(',', "");
    // close open parentheses
    let open = s.matches('(').count().saturating_sub(s.matches(')').count());
    s.push_str(&")".repeat(open));
    while s.ends_with(is_op) {
        s.pop();
    }
    if s.is_empty() {
        return Some(0.0);
    }
    let chars: Vec<char> = s.chars().collect();
    let mut p = Parser { s: &chars, i: 0 };
    let v = p.expr().ok()?;
    (p.i == chars.len()).then_some(v)
}

// ---------------------------------------------------------------- formatting
fn group(int: &str) -> String {
    let (sign, digits) = if let Some(d) = int.strip_prefix('-') { ("-", d) } else { ("", int) };
    let mut out = String::new();
    for (i, c) in digits.chars().enumerate() {
        if i > 0 && (digits.len() - i) % 3 == 0 {
            out.push(',');
        }
        out.push(c);
    }
    format!("{sign}{out}")
}

fn fmt_num(v: f64) -> String {
    if !v.is_finite() {
        return "Error".into();
    }
    if v == 0.0 {
        return "0".into();
    }
    let a = v.abs();
    if a >= 1e15 || a < 1e-9 {
        let s = format!("{:.9e}", v);
        let (m, e) = s.split_once('e').unwrap();
        let m = m.trim_end_matches('0').trim_end_matches('.');
        return format!("{m}e{e}");
    }
    let digits = 12 - (a.log10().floor() as i32 + 1).max(1);
    let s = format!("{:.*}", digits.max(0) as usize, v);
    let s = if s.contains('.') { s.trim_end_matches('0').trim_end_matches('.').to_string() } else { s };
    raw_display(&s)
}

fn raw_display(s: &str) -> String {
    if s.contains('e') {
        return s.to_string();
    }
    match s.split_once('.') {
        Some((i, f)) => format!("{}.{}", group(i), f),
        None => group(s),
    }
}

fn fact(n: f64) -> f64 {
    if n < 0.0 || n.fract() != 0.0 || n > 170.0 {
        return f64::NAN;
    }
    (1..=n as u64).fold(1.0, |a, b| a * b as f64)
}

impl Calc {
    fn value(&self) -> f64 {
        if self.entry.is_empty() {
            eval(&self.expr).unwrap_or(0.0)
        } else {
            self.entry.parse().unwrap_or(0.0)
        }
    }
    fn set_entry(&mut self, v: f64) {
        self.entry = if v.is_finite() { format!("{}", v) } else { "NaN".into() };
        if !v.is_finite() {
            self.error = true;
        }
    }
    fn key(&mut self, k: &str) {
        if self.error && k != "AC" {
            self.clear();
        }
        let angle = |x: f64, rad: bool| if rad { x } else { x.to_radians() };
        let inv = |x: f64, rad: bool| if rad { x } else { x.to_degrees() };
        match k {
            "AC" => self.clear(),
            "⌫" => {
                if self.just_eval {
                    self.clear();
                } else if !self.entry.is_empty() {
                    self.entry.pop();
                } else {
                    self.expr.pop();
                }
            }
            "0" | "1" | "2" | "3" | "4" | "5" | "6" | "7" | "8" | "9" | "." => {
                if self.just_eval {
                    self.clear();
                }
                if k == "." && self.entry.contains('.') {
                    return;
                }
                if self.entry.chars().filter(|c| c.is_ascii_digit()).count() >= 15 {
                    return;
                }
                if self.entry == "0" && k != "." {
                    self.entry.clear();
                }
                if self.entry.is_empty() && k == "." {
                    self.entry.push('0');
                }
                if self.expr.ends_with(')') {
                    self.expr.push('×');
                }
                self.entry.push_str(k);
            }
            "+" | "−" | "×" | "÷" | "xʸ" => {
                let op = if k == "xʸ" { "^" } else { k };
                if self.just_eval {
                    self.expr.clear();
                    self.just_eval = false;
                }
                if !self.entry.is_empty() {
                    self.expr.push_str(&self.entry);
                    self.entry.clear();
                } else if self.expr.ends_with(is_op) {
                    self.expr.pop();
                } else if self.expr.is_empty() || self.expr.ends_with('(') {
                    if op != "−" {
                        self.expr.push('0');
                    }
                }
                self.expr.push_str(op);
            }
            "(" => {
                if self.just_eval {
                    self.clear();
                }
                if !self.entry.is_empty() {
                    self.expr.push_str(&self.entry);
                    self.entry.clear();
                    self.expr.push('×');
                }
                self.expr.push('(');
            }
            ")" => {
                if self.expr.matches('(').count() > self.expr.matches(')').count() {
                    self.expr.push_str(&self.entry);
                    self.entry.clear();
                    self.expr.push(')');
                }
            }
            "=" => {
                let full = format!("{}{}", self.expr, self.entry);
                match eval(&full) {
                    Some(v) => {
                        self.expr = full;
                        self.set_entry(v);
                        self.just_eval = true;
                    }
                    None => self.error = true,
                }
            }
            "±" => {
                if self.entry.is_empty() {
                    self.set_entry(-self.value());
                } else if let Some(e) = self.entry.strip_prefix('-') {
                    self.entry = e.to_string();
                } else {
                    self.entry.insert(0, '-');
                }
            }
            "EE" => {
                if !self.entry.is_empty() && !self.entry.contains('e') {
                    self.entry.push_str("e");
                }
            }
            "rad" => self.rad = !self.rad,
            "mc" => self.mem = 0.0,
            "m+" => self.mem += self.value(),
            "mr" => {
                let m = self.mem;
                if self.just_eval {
                    self.clear();
                }
                self.set_entry(m)
            }
            "π" | "e" | "Rand" => {
                if self.just_eval {
                    self.clear();
                }
                let v = match k {
                    "π" => std::f64::consts::PI,
                    "e" => std::f64::consts::E,
                    _ => {
                        let t = std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH).unwrap().subsec_nanos();
                        (t.wrapping_mul(2654435761) % 1_000_000) as f64 / 1e6
                    }
                };
                if self.expr.ends_with(')') {
                    self.expr.push('×');
                }
                self.set_entry(v);
            }
            f => {
                let x = self.value();
                let r = self.rad;
                let v = match f {
                    "%" => x / 100.0,
                    "x²" => x * x,
                    "√" => x.sqrt(),
                    "1/x" => 1.0 / x,
                    "eˣ" => x.exp(),
                    "10ˣ" => 10f64.powf(x),
                    "ln" => x.ln(),
                    "log" => x.log10(),
                    "x!" => fact(x),
                    "sin" => angle(x, r).sin(),
                    "cos" => angle(x, r).cos(),
                    "tan" => angle(x, r).tan(),
                    "asin" => inv(x.asin(), r),
                    "acos" => inv(x.acos(), r),
                    "atan" => inv(x.atan(), r),
                    _ => return,
                };
                // round tiny float noise (sin(π) etc.)
                let v = if v.abs() < 1e-13 { 0.0 } else { v };
                if self.just_eval {
                    self.expr.clear();
                    self.just_eval = false;
                }
                self.set_entry(v);
            }
        }
    }
    fn clear(&mut self) {
        let (mem, rad) = (self.mem, self.rad);
        *self = Calc { mem, rad, ..Default::default() };
    }
    fn show(&self, ui: &AppWindow) {
        let disp = if self.error {
            "Error".to_string()
        } else if !self.entry.is_empty() {
            if self.just_eval || self.entry.contains("e") && self.entry.parse::<f64>().is_ok() && !self.entry.ends_with('e') {
                fmt_num(self.entry.parse().unwrap_or(0.0))
            } else if self.entry.parse::<f64>().map(|v| v.abs() >= 1e15 || (v != 0.0 && v.abs() < 1e-9) || self.entry.len() > 17).unwrap_or(false) {
                fmt_num(self.entry.parse().unwrap_or(0.0))
            } else {
                raw_display(&self.entry)
            }
        } else if self.expr.is_empty() {
            "0".into()
        } else {
            // preview of what has been typed so far
            let mut e = self.expr.clone();
            while e.ends_with(is_op) {
                e.pop();
            }
            eval(&e).map(fmt_num).unwrap_or_else(|| "0".into())
        };
        ui.set_display(disp.into());
        let mut ex = self.expr.replace('^', "^");
        if self.just_eval {
            ex.push_str(" =");
        }
        ui.set_expr(ex.into());
        ui.set_pending_op(
            if self.entry.is_empty() && !self.just_eval { self.expr.chars().last().filter(|c| is_op(*c)).map(|c| c.to_string()).unwrap_or_default() } else { String::new() }.into(),
        );
        ui.set_rad(self.rad);
        ui.set_memory_flag(if self.mem != 0.0 { "M".into() } else { "".into() });
    }
}

fn main() {
    let t0 = std::time::Instant::now();
    tkit::init_sized("Calculator", "calculator", 780, 560).expect("display");
    let ui = AppWindow::new().unwrap();
    tkit::theme_setup!(ui, Theme);
    let calc = Rc::new(RefCell::new(Calc { rad: false, ..Default::default() }));
    calc.borrow().show(&ui);
    ui.on_key({
        let w = ui.as_weak();
        let calc = calc.clone();
        move |k| {
            let mut c = calc.borrow_mut();
            c.key(k.as_str());
            if let Some(ui) = w.upgrade() {
                c.show(&ui);
            }
        }
    });
    tkit::report_startup("calculator", t0);
    ui.run().unwrap();
}
