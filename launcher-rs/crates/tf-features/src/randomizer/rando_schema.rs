//! Ports launcher/Logic/Randomizer/RandoSchema.cs.
//! (Triforce) OOTRR's settings as its own `settings-dump` describes them, so the Randomizer page draws them as OOTRR has them
//! (groups, labels, tips, choices, limits, what each depends on) and is right for whatever release ootrr.rs pins:
//!   {schema_version, string_prefix, groups:[{id,label,tip}], settings:[{id,num,label,group,kind,tag,tip,default,choices?,min?,
//!    max?,max_by?,step?,times?,max_items?,deps:[{on,is|not|in}],disabled?,legacy?,unsupported?}], menu, presets:[{id,name,tip,
//!    order,settings}]}
//! A setting whose dependencies do not hold is either left out (it means nothing then) or, when it names a "disabled" value, held
//! at that value. The values the page keeps are a plain map id -> value; what goes to OOTRR (generate's settings file) is the
//! values that differ from the defaults, after the held ones. OOTRR's menu (the dump's "menu") marks the options its build cannot
//! apply yet ("live": false), its own presets among them in 0.8.2: those values are refused, and a preset or a pasted string that
//! asks for one gets the default there, and says so (gaps).
use std::collections::{HashMap, HashSet};

use serde_json::{Map, Value};

use crate::errors::FormatError;
use crate::json;

/// A JSON object, in its order (the C#'s JsonObject).
pub type JsonObject = Map<String, Value>;

/// A group of settings: the page's heading.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct RandoGroup {
    /// Its id, which the settings name.
    pub id: String,
    /// Its heading.
    pub label: String,
    /// Its tip.
    pub tip: String,
}

/// One choice of a choice or multi setting.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct RandoChoice {
    /// The value OOTRR takes.
    pub id: String,
    /// The page's text for it.
    pub label: String,
    /// Its tip.
    pub tip: String,
}

/// One dependency: the setting on, and the values it must have (not: must not have).
#[derive(Clone, Debug, PartialEq)]
pub struct RandoDep {
    /// The setting it depends on.
    pub on: String,
    /// The values are the ones it must not have.
    pub not: bool,
    /// The values (a JSON null stands for none).
    pub values: Vec<Value>,
}

/// One of OOTRR's settings.
#[derive(Clone, Debug, PartialEq)]
pub struct RandoSetting {
    /// Its id (the settings file's key).
    pub id: String,
    /// Its number in OOTRR's list.
    pub num: i32,
    /// Its label.
    pub label: String,
    /// Its group's id.
    pub group: String,
    /// toggle, choice, multi, number or list.
    pub kind: String,
    /// OOTRR's tag for it.
    pub tag: String,
    /// Its tip.
    pub tip: String,
    /// Its default (None: no value).
    pub default: Option<Value>,
    /// A choice's or multi's values.
    pub choices: Vec<RandoChoice>,
    /// A number's lowest.
    pub min: i64,
    /// A number's highest.
    pub max: i64,
    /// A number's step (1 at least).
    pub step: i64,
    /// A number no higher than this other setting's value.
    pub max_by: Option<String>,
    /// A number that stands for a multiple: the value over times (enemy health 150 with times 100 is 1.5x). 0: a plain number.
    pub times: i64,
    /// A list's most items.
    pub max_items: i32,
    /// What it depends on.
    pub deps: Vec<RandoDep>,
    /// The value held while the dependencies do not hold (None: the setting is left out then).
    pub disabled: Option<Value>,
    /// It names a value held while its dependencies do not hold.
    pub has_disabled: bool,
    /// An old setting OOTRR still reads but no longer offers.
    pub legacy: bool,
    /// OOTRR's build does not apply it yet (its own menu marks it so).
    pub unsupported: bool,
    /// Values OOTRR's own menu marks as not working yet in this release (its "live": false options): a choice's id, or "true" /
    /// "false" for a toggle. They are refused as values, so no seed asks the build for what it cannot do.
    pub not_live: HashSet<String>,
}

impl RandoSetting {
    /// A value OOTRR's build can apply (not one its menu marks "live": false).
    pub fn is_live(&self, choice: &str) -> bool {
        !self.not_live.contains(choice)
    }
}

/// One of OOTRR's presets: the values it changes.
#[derive(Clone, Debug, PartialEq)]
pub struct RandoPreset {
    /// Its id.
    pub id: String,
    /// Its name.
    pub name: String,
    /// Its tip.
    pub tip: String,
    /// Its place in the list.
    pub order: i32,
    /// The values it names.
    pub settings: JsonObject,
}

/// How a setting shows with the values as they are: left out, held at a value (and why), or open.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum RandoState {
    /// Left out: it means nothing with these values.
    Hidden,
    /// Held at its disabled value.
    Held,
    /// Open to change.
    Open,
}

/// OOTRR's settings, as settings-dump describes them.
#[derive(Clone, Debug, Default, PartialEq)]
pub struct RandoSchema {
    /// The dump's schema_version.
    pub version: i32,
    /// What a settings string starts with ("OOTRR1-").
    pub string_prefix: String,
    /// The groups, in order.
    pub groups: Vec<RandoGroup>,
    /// The settings, in order.
    pub settings: Vec<RandoSetting>,
    /// The presets, by their order.
    pub presets: Vec<RandoPreset>,
}

fn str_of(n: Option<&Value>, key: &str) -> String {
    json::str_of(n.and_then(|n| n.get(key))).unwrap_or("").to_string()
}
fn num_of(n: Option<&Value>, key: &str, otherwise: i64) -> i64 {
    n.and_then(|n| n.get(key)).and_then(Value::as_i64).unwrap_or(otherwise)
}
fn flag(n: Option<&Value>, key: &str) -> bool {
    json::bool_of(n.and_then(|n| n.get(key))) == Some(true)
}
fn clone_node(v: Option<&Value>) -> Option<Value> {
    json::node(v).cloned()
}
fn opt_value(v: &Option<Value>) -> Value {
    v.clone().unwrap_or(Value::Null)
}
fn same(a: Option<&Value>, b: Option<&Value>) -> bool {
    json::same_opt(a, b)
}

/// "0.##": at most two decimals, half away from zero on the number's first 15 digits (as .NET formats a double with a
/// custom format), no trailing zeros.
pub(crate) fn format_0_hash_hash(x: f64) -> String {
    if !x.is_finite() {
        return x.to_string();
    }
    let neg = x < 0.0;
    let a = x.abs();
    if a == 0.0 {
        return "0".into();
    }
    let s = format!("{a:.14e}");
    let (mant, exp) = s.split_once('e').unwrap_or((&s, "0"));
    let exp: i32 = exp.parse().unwrap_or(0);
    let mut digits: Vec<u8> = mant.bytes().filter(u8::is_ascii_digit).map(|b| b - b'0').collect();
    let mut point = exp + 1; // (digits before the decimal point)
    let keep = point + 2;
    if keep < 0 {
        return "0".into();
    }
    let keep = keep as usize;
    if keep < digits.len() {
        let up = digits[keep] >= 5;
        digits.truncate(keep);
        if up {
            let mut i = keep;
            loop {
                if i == 0 {
                    digits.insert(0, 1);
                    point += 1;
                    break;
                }
                i -= 1;
                if digits[i] == 9 {
                    digits[i] = 0;
                } else {
                    digits[i] += 1;
                    break;
                }
            }
        }
    }
    let at = |i: i32| -> u8 { if i >= 0 && (i as usize) < digits.len() { digits[i as usize] } else { 0 } };
    let mut int = String::new();
    for i in 0..point.max(1) {
        let d = if point <= 0 { 0 } else { at(i) };
        int.push((b'0' + d) as char);
    }
    let int = int.trim_start_matches('0');
    let int = if int.is_empty() { "0" } else { int };
    let mut frac = String::new();
    for i in point..point + 2 {
        frac.push((b'0' + at(i)) as char);
    }
    let frac = frac.trim_end_matches('0');
    let body = if frac.is_empty() { int.to_string() } else { format!("{int}.{frac}") };
    if neg && body != "0" {
        format!("-{body}")
    } else {
        body
    }
}

impl RandoSchema {
    /// ((Triforce, 12-05) The settings-dump schema_version this launcher reads (OOTRR 0.8.2 and 0.9.0 write 1): an update to an
    /// OOTRR that writes another is refused (OotrrUpdates).
    pub const READABLE: i32 = 1;

    /// The setting with this id.
    pub fn find(&self, id: &str) -> Option<&RandoSetting> {
        self.settings.iter().find(|s| s.id == id)
    }

    /// settings-dump's JSON; FormatError for one without groups or settings.
    pub fn parse(text: &str) -> Result<RandoSchema, FormatError> {
        let root: Value = serde_json::from_str(text)
            .map_err(|e| FormatError(format!("The randomizer's settings could not be read: {e}")))?;
        let (Some(groups), Some(settings)) =
            (root.get("groups").and_then(Value::as_array), root.get("settings").and_then(Value::as_array))
        else {
            return Err(FormatError("The randomizer's settings could not be read: no groups or no settings.".into()));
        };
        if settings.is_empty() {
            return Err(FormatError("The randomizer's settings could not be read: no groups or no settings.".into()));
        }
        let gs: Vec<RandoGroup> = groups
            .iter()
            .map(|g| RandoGroup { id: str_of(Some(g), "id"), label: str_of(Some(g), "label"), tip: str_of(Some(g), "tip") })
            .filter(|g| !g.id.is_empty())
            .collect();
        let mut dead: HashMap<String, HashSet<String>> = HashMap::new();
        not_live_in(root.get("menu"), &mut dead);
        let mut ss = Vec::new();
        for s in settings {
            if s.is_null() || str_of(Some(s), "id").is_empty() {
                continue;
            }
            let deps: Vec<RandoDep> = s
                .get("deps")
                .and_then(Value::as_array)
                .map(|a| a.as_slice())
                .unwrap_or(&[])
                .iter()
                .map(|d| {
                    if let Some(any) = d.get("in").and_then(Value::as_array) {
                        return RandoDep { on: str_of(Some(d), "on"), not: false, values: any.clone() };
                    }
                    if d.as_object().is_some_and(|o| o.contains_key("not")) {
                        return RandoDep { on: str_of(Some(d), "on"), not: true, values: vec![d["not"].clone()] };
                    }
                    RandoDep { on: str_of(Some(d), "on"), not: false, values: vec![opt_value(&clone_node(d.get("is")))] }
                })
                .filter(|d| !d.on.is_empty())
                .collect();
            let id = str_of(Some(s), "id");
            let mb = str_of(Some(s), "max_by");
            ss.push(RandoSetting {
                num: num_of(Some(s), "num", 0) as i32,
                label: str_of(Some(s), "label"),
                group: str_of(Some(s), "group"),
                kind: str_of(Some(s), "kind"),
                tag: str_of(Some(s), "tag"),
                tip: str_of(Some(s), "tip"),
                default: clone_node(s.get("default")),
                choices: s
                    .get("choices")
                    .and_then(Value::as_array)
                    .map(|a| a.as_slice())
                    .unwrap_or(&[])
                    .iter()
                    .map(|c| RandoChoice { id: str_of(Some(c), "id"), label: str_of(Some(c), "label"), tip: str_of(Some(c), "tip") })
                    .collect(),
                min: num_of(Some(s), "min", 0),
                max: num_of(Some(s), "max", 0),
                step: num_of(Some(s), "step", 1).max(1),
                max_by: (!mb.is_empty()).then_some(mb),
                times: num_of(Some(s), "times", 0).max(0),
                max_items: num_of(Some(s), "max_items", 0) as i32,
                deps,
                has_disabled: json::node(s.get("disabled")).is_some(),
                disabled: clone_node(s.get("disabled")),
                legacy: flag(Some(s), "legacy"),
                unsupported: flag(Some(s), "unsupported"),
                not_live: dead.get(&id).cloned().unwrap_or_default(),
                id,
            });
        }
        let mut ps: Vec<RandoPreset> = root
            .get("presets")
            .and_then(Value::as_array)
            .map(|a| a.as_slice())
            .unwrap_or(&[])
            .iter()
            .filter_map(|p| {
                let settings = p.get("settings")?.as_object()?.clone();
                Some(RandoPreset {
                    id: str_of(Some(p), "id"),
                    name: str_of(Some(p), "name"),
                    tip: str_of(Some(p), "tip"),
                    order: num_of(Some(p), "order", 0) as i32,
                    settings,
                })
            })
            .collect();
        ps.sort_by_key(|p| p.order);
        Ok(RandoSchema {
            version: num_of(Some(&root), "schema_version", 0) as i32,
            string_prefix: str_of(Some(&root), "string_prefix"),
            groups: gs,
            settings: ss,
            presets: ps,
        })
    }

    /// What a map asks for that this release cannot apply yet, or does not know: (the setting's label, the value asked for, the
    /// value it gets). For a preset (each value it names) or a settings string read back.
    pub fn gaps(&self, asked: &JsonObject) -> Vec<(String, String, String)> {
        let mut o = Vec::new();
        for (k, v) in asked {
            if let Some(s) = self.find(k) {
                if !s.legacy && Self::clean(s, Some(v)).is_none() {
                    o.push((s.label.clone(), Self::show(s, Some(v)), Self::show(s, s.default.as_ref())));
                }
            }
        }
        o
    }

    /// The preset with this id.
    pub fn preset(&self, id: &str) -> Option<&RandoPreset> {
        self.presets.iter().find(|p| p.id == id)
    }

    /// Every setting at its default.
    pub fn defaults(&self) -> JsonObject {
        let mut o = JsonObject::new();
        for s in &self.settings {
            o.insert(s.id.clone(), opt_value(&s.default));
        }
        o
    }

    /// The defaults with a preset's values over them (a preset names only what it changes).
    pub fn with_preset(&self, id: &str) -> Result<JsonObject, FormatError> {
        let mut o = self.defaults();
        let p = self.preset(id).ok_or_else(|| FormatError(format!("The randomizer has no preset {id}.")))?;
        for (k, v) in &p.settings {
            if let Some(s) = self.find(k) {
                o.insert(k.clone(), Self::clean(s, Some(v)).unwrap_or_else(|| opt_value(&s.default)));
            }
        }
        Ok(o)
    }

    /// A saved map read back against this schema: settings it does not know are dropped, values it would refuse are the
    /// defaults, missing ones the defaults.
    pub fn adopt(&self, saved: Option<&JsonObject>) -> JsonObject {
        let mut o = self.defaults();
        let Some(saved) = saved else { return o };
        for (k, v) in saved {
            if let Some(s) = self.find(k) {
                if let Some(ok) = Self::clean(s, Some(v)) {
                    o.insert(k.clone(), ok);
                }
            }
        }
        o
    }

    /// Does one dependency hold for these values?
    fn holds(d: &RandoDep, values: &JsonObject) -> bool {
        let v = values.get(&d.on);
        let any = d.values.iter().any(|x| same(Some(x), v));
        if d.not {
            !any
        } else {
            any
        }
    }

    /// Do a setting's dependencies all hold for these values?
    pub fn deps_hold(&self, s: &RandoSetting, values: &JsonObject) -> bool {
        s.deps.iter().all(|d| Self::holds(d, values))
    }

    /// How a setting shows with these values (its dependencies read from the values as held, in one pass in order).
    pub fn state_of(&self, s: &RandoSetting, values: &JsonObject) -> RandoState {
        if self.deps_hold(s, values) {
            RandoState::Open
        } else if s.has_disabled {
            RandoState::Held
        } else {
            RandoState::Hidden
        }
    }

    /// The values as OOTRR takes them: each held setting at its held value.
    pub fn effective(&self, values: &JsonObject) -> JsonObject {
        let mut o = values.clone();
        // (a held value can make another's dependency fail: a few passes settle it, as the chain is short)
        for _ in 0..4 {
            let mut changed = false;
            for s in &self.settings {
                if s.has_disabled && !self.deps_hold(s, &o) && !same(o.get(&s.id), s.disabled.as_ref()) {
                    o.insert(s.id.clone(), opt_value(&s.disabled));
                    changed = true;
                }
            }
            if !changed {
                break;
            }
        }
        // (a number no higher than another's value (max_by) comes down to it, on its own step, when that one is lower now: the
        // value kept goes back up with it)
        for s in &self.settings {
            if s.kind == "number" && s.max_by.is_some() {
                if let Some(n) = Self::whole(o.get(&s.id)) {
                    let most = self.max_of(s, &o);
                    if n > most {
                        o.insert(s.id.clone(), Value::from(Self::snap(s, most)));
                    }
                }
            }
        }
        o
    }

    /// The highest value on a number's step that is not above v (and not below its minimum).
    pub fn snap(s: &RandoSetting, v: i64) -> i64 {
        let step = s.step.max(1);
        s.min.max(s.min + ((v - s.min) as f64 / step as f64).floor() as i64 * step)
    }

    /// The settings file for generate: the effective values that differ from the defaults (legacy settings left out).
    pub fn for_ootrr(&self, values: &JsonObject) -> JsonObject {
        let eff = self.effective(values);
        let mut o = JsonObject::new();
        // (a setting left out with the values as they are means nothing: it is not told, so it goes back to its default)
        for s in &self.settings {
            if !s.legacy && self.state_of(s, &eff) != RandoState::Hidden {
                let v = eff.get(&s.id);
                if !same(v, s.default.as_ref()) {
                    o.insert(s.id.clone(), v.cloned().unwrap_or(Value::Null));
                }
            }
        }
        o
    }

    /// The highest value a number may take with these values (max_by: no higher than another setting's value).
    pub fn max_of(&self, s: &RandoSetting, values: &JsonObject) -> i64 {
        match s.max_by.as_ref().and_then(|by| Self::whole(values.get(by))) {
            Some(by) => s.max.min(by),
            None => s.max,
        }
    }

    /// A JSON number that is a whole number (5 or 5.0); None for anything else.
    pub fn whole(v: Option<&Value>) -> Option<i64> {
        let n = v?.as_number()?;
        if let Some(l) = n.as_i64() {
            return Some(l);
        }
        let d = n.as_f64()?;
        ((d - d.round()).abs() < 1e-9 && d.abs() < 1e15).then(|| d.round() as i64)
    }

    /// A value for a setting, as the setting takes it, or None when it does not (a toggle takes true or false; a choice one of
    /// its ids; multi a list of its ids, each once; a number a whole number in its range and step; a list strings, so many at
    /// most).
    pub fn clean(s: &RandoSetting, v: Option<&Value>) -> Option<Value> {
        match s.kind.as_str() {
            "toggle" => {
                let on = v?.as_bool()?;
                s.is_live(if on { "true" } else { "false" }).then_some(Value::Bool(on))
            }
            "choice" => {
                let id = v?.as_str()?;
                (s.choices.iter().any(|x| x.id == id) && s.is_live(id)).then(|| Value::String(id.to_string()))
            }
            "multi" => {
                let m = v?.as_array()?;
                let mut picked: Vec<&str> = Vec::new();
                for x in m {
                    let xid = x.as_str()?;
                    if !s.choices.iter().any(|ch| ch.id == xid) {
                        return None;
                    }
                    if !picked.contains(&xid) {
                        picked.push(xid);
                    }
                }
                // (in the order OOTRR lists them, so a map compares equal whichever order they were ticked in)
                Some(Value::Array(
                    s.choices.iter().filter(|ch| picked.contains(&ch.id.as_str())).map(|ch| Value::String(ch.id.clone())).collect(),
                ))
            }
            "number" => {
                let n = Self::whole(v)?;
                (n >= s.min && n <= s.max && (n - s.min) % s.step == 0).then_some(Value::from(n))
            }
            "list" => {
                let a = v?.as_array()?;
                if a.len() > s.max_items.max(0) as usize {
                    return None;
                }
                let mut items = Vec::new();
                for x in a {
                    let t = x.as_str()?;
                    let len = t.encode_utf16().count();
                    if len == 0 || len > 200 {
                        return None;
                    }
                    items.push(Value::String(t.to_string()));
                }
                Some(Value::Array(items))
            }
            _ => None,
        }
    }

    /// A value as the page shows it in a row: On / Off, a choice's label, the labels ticked (or None), the number.
    pub fn show(s: &RandoSetting, v: Option<&Value>) -> String {
        let v = json::node(v);
        let text = |v: Option<&Value>| v.map(|v| json::write(v, false, json::Escape::Default)).unwrap_or_default();
        match s.kind.as_str() {
            "toggle" => (if json::bool_of(v) == Some(true) { "On" } else { "Off" }).to_string(),
            "choice" => {
                let id = json::str_of(v).unwrap_or("");
                s.choices.iter().find(|ch| ch.id == id).map(|ch| ch.label.clone()).unwrap_or_else(|| id.to_string())
            }
            "multi" | "list" => {
                let ids: Vec<&str> = v
                    .and_then(Value::as_array)
                    .map(|a| a.iter().filter_map(Value::as_str).filter(|t| !t.is_empty()).collect())
                    .unwrap_or_default();
                if ids.is_empty() {
                    return "None".into();
                }
                let labels: Vec<String> = ids
                    .iter()
                    .map(|i| s.choices.iter().find(|ch| ch.id == *i).map(|ch| ch.label.clone()).unwrap_or_else(|| i.to_string()))
                    .collect();
                if labels.len() <= 3 {
                    labels.join(", ")
                } else {
                    format!("{} and {} more", labels[..2].join(", "), labels.len() - 2)
                }
            }
            "number" => match Self::whole(v) {
                Some(n) => Self::number(s, n),
                None => text(v),
            },
            _ => text(v),
        }
    }

    /// A number as the page shows it: a multiple as 1.5x, else the number.
    pub fn number(s: &RandoSetting, n: i64) -> String {
        if s.times > 0 {
            format!("{}×", format_0_hash_hash(n as f64 / s.times as f64))
        } else {
            n.to_string()
        }
    }

    /// The preset these values are, or None (Custom).
    pub fn preset_of(&self, values: &JsonObject) -> Option<String> {
        let eff = self.effective(values);
        for p in &self.presets {
            let Ok(with) = self.with_preset(&p.id) else { continue };
            let want = self.effective(&with);
            // (what either leaves out does not count)
            if self.settings.iter().all(|s| {
                (self.state_of(s, &eff) == RandoState::Hidden && self.state_of(s, &want) == RandoState::Hidden)
                    || same(eff.get(&s.id), want.get(&s.id))
            }) {
                return Some(p.id.clone());
            }
        }
        None
    }
}

/// The menu's items with a setting's id and a view whose options say "live": false, anywhere in it: id -> those options'
/// values ("ours"; one with none stands for no value of OOTRR's and is not a choice).
fn not_live_in(n: Option<&Value>, dead: &mut HashMap<String, HashSet<String>>) {
    match n {
        Some(Value::Array(a)) => {
            for x in a {
                not_live_in(Some(x), dead);
            }
        }
        Some(Value::Object(o)) => {
            let id = json::str_of(o.get("id")).unwrap_or("");
            if !id.is_empty() {
                if let Some(opts) = o.get("view").and_then(|v| v.get("opts")).and_then(Value::as_array) {
                    for opt in opts {
                        let ours = json::str_of(opt.get("ours")).unwrap_or("");
                        if !ours.is_empty() && json::bool_of(opt.get("live")) == Some(false) {
                            dead.entry(id.to_string()).or_default().insert(ours.to_string());
                        }
                    }
                }
            }
            for v in o.values() {
                not_live_in(Some(v), dead);
            }
        }
        _ => {}
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn formats_as_net_0_hash_hash() {
        assert_eq!(format_0_hash_hash(1.5), "1.5");
        assert_eq!(format_0_hash_hash(2.0), "2");
        assert_eq!(format_0_hash_hash(0.125), "0.13");
        assert_eq!(format_0_hash_hash(1.005), "1.01");
        assert_eq!(format_0_hash_hash(0.333333), "0.33");
        assert_eq!(format_0_hash_hash(9.999), "10");
        assert_eq!(format_0_hash_hash(0.001), "0");
        assert_eq!(format_0_hash_hash(-0.5), "-0.5");
        assert_eq!(format_0_hash_hash(123.456), "123.46");
    }
}
