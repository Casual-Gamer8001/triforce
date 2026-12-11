// JSON written as System.Text.Json writes it (the C# files' JsonObject.ToJsonString and JsonSerializer.Serialize), so the
// files this crate writes keep their bytes: the default encoder (JavaScriptEncoder.Default: everything outside ASCII, the
// HTML-sensitive characters and the double quote as \uXXXX) or the relaxed one (UnsafeRelaxedJsonEscaping: only what JSON
// itself needs), compact or indented by two spaces with the system's line end (Environment.NewLine). And the comparisons the
// C# makes with JsonNode.DeepEquals (numbers by their value: 5 and 5.0 are the same).
use serde_json::Value;

/// How strings are escaped (the C#'s JavaScriptEncoder).
#[derive(Clone, Copy, PartialEq, Eq)]
pub(crate) enum Escape {
    /// JavaScriptEncoder.Default (System.Text.Json's own).
    Default,
    /// JavaScriptEncoder.UnsafeRelaxedJsonEscaping.
    Relaxed,
}

const NL: &str = if cfg!(windows) { "\r\n" } else { "\n" };

/// The value as text: compact (ToJsonString()) or indented (WriteIndented = true).
pub(crate) fn write(v: &Value, indented: bool, escape: Escape) -> String {
    let mut o = String::new();
    put(&mut o, v, indented, escape, 0);
    o
}

fn indent(o: &mut String, depth: usize) {
    o.push_str(NL);
    for _ in 0..depth {
        o.push_str("  ");
    }
}

fn put(o: &mut String, v: &Value, indented: bool, escape: Escape, depth: usize) {
    match v {
        Value::Null => o.push_str("null"),
        Value::Bool(b) => o.push_str(if *b { "true" } else { "false" }),
        Value::Number(n) => o.push_str(&n.to_string()),
        Value::String(s) => string(o, s, escape),
        Value::Array(a) => {
            o.push('[');
            for (i, x) in a.iter().enumerate() {
                if i > 0 {
                    o.push(',');
                }
                if indented {
                    indent(o, depth + 1);
                }
                put(o, x, indented, escape, depth + 1);
            }
            if indented && !a.is_empty() {
                indent(o, depth);
            }
            o.push(']');
        }
        Value::Object(m) => {
            o.push('{');
            for (i, (k, x)) in m.iter().enumerate() {
                if i > 0 {
                    o.push(',');
                }
                if indented {
                    indent(o, depth + 1);
                }
                string(o, k, escape);
                o.push(':');
                if indented {
                    o.push(' ');
                }
                put(o, x, indented, escape, depth + 1);
            }
            if indented && !m.is_empty() {
                indent(o, depth);
            }
            o.push('}');
        }
    }
}

fn hex(o: &mut String, unit: u16) {
    o.push_str(&format!("\\u{unit:04X}"));
}

fn string(o: &mut String, s: &str, escape: Escape) {
    o.push('"');
    for c in s.chars() {
        match c {
            '\\' => o.push_str("\\\\"),
            '\n' => o.push_str("\\n"),
            '\r' => o.push_str("\\r"),
            '\t' => o.push_str("\\t"),
            '\u{8}' => o.push_str("\\b"),
            '\u{c}' => o.push_str("\\f"),
            '"' if escape == Escape::Relaxed => o.push_str("\\\""),
            c if (c as u32) < 0x20 || c as u32 == 0x7f => hex(o, c as u16),
            c if escape == Escape::Relaxed => o.push(c),
            '"' | '&' | '\'' | '+' | '<' | '>' | '`' => hex(o, c as u16),
            c if c.is_ascii() => o.push(c),
            c => {
                let mut units = [0u16; 2];
                for u in c.encode_utf16(&mut units) {
                    hex(o, *u);
                }
            }
        }
    }
    o.push('"');
}

/// JsonNode.DeepEquals: the same structure, numbers by their value (5 and 5.0 are equal), objects whatever their order.
pub(crate) fn same(a: &Value, b: &Value) -> bool {
    match (a, b) {
        (Value::Number(x), Value::Number(y)) => {
            if let (Some(i), Some(j)) = (as_i128(x), as_i128(y)) {
                return i == j;
            }
            match (x.as_f64(), y.as_f64()) {
                (Some(i), Some(j)) => i == j,
                _ => false,
            }
        }
        (Value::Array(x), Value::Array(y)) => x.len() == y.len() && x.iter().zip(y).all(|(p, q)| same(p, q)),
        (Value::Object(x), Value::Object(y)) => {
            x.len() == y.len() && x.iter().all(|(k, v)| y.get(k).is_some_and(|w| same(v, w)))
        }
        _ => a == b,
    }
}

fn as_i128(n: &serde_json::Number) -> Option<i128> {
    if let Some(i) = n.as_i64() {
        return Some(i as i128);
    }
    if let Some(u) = n.as_u64() {
        return Some(u as i128);
    }
    let f = n.as_f64()?;
    (f.fract() == 0.0 && f.abs() < 1e18).then_some(f as i128)
}

/// Option&lt;&amp;Value&gt; as the C#'s JsonNode? (a JSON null is a null node).
pub(crate) fn node(v: Option<&Value>) -> Option<&Value> {
    v.filter(|x| !x.is_null())
}

/// Option-aware DeepEquals: a missing node and a JSON null are both null.
pub(crate) fn same_opt(a: Option<&Value>, b: Option<&Value>) -> bool {
    match (node(a), node(b)) {
        (None, None) => true,
        (Some(x), Some(y)) => same(x, y),
        _ => false,
    }
}

/// A string node's text ((string?)node, JsonValue.TryGetValue&lt;string&gt;), None for anything else.
pub(crate) fn str_of(v: Option<&Value>) -> Option<&str> {
    v.and_then(Value::as_str)
}

/// A whole-number node as .NET's (long?)node / TryGetValue&lt;long&gt; reads it: an integer, or a number with no fraction.
pub(crate) fn i64_of(v: Option<&Value>) -> Option<i64> {
    let n = v?.as_number()?;
    if let Some(i) = n.as_i64() {
        return Some(i);
    }
    let f = n.as_f64()?;
    (f.fract() == 0.0 && f.abs() < 9.2e18).then_some(f as i64)
}

/// JsonNode.ToString(): a string node's text as it is, any other node as indented JSON.
pub(crate) fn node_text(v: &Value) -> String {
    match v {
        Value::String(s) => s.clone(),
        v => write(v, true, Escape::Default),
    }
}

/// A bool node's value, None for anything else.
pub(crate) fn bool_of(v: Option<&Value>) -> Option<bool> {
    v.and_then(Value::as_bool)
}

#[cfg(test)]
mod tests {
    use super::*;
    use serde_json::json;

    #[test]
    fn writes_as_system_text_json() {
        let v = json!({"a": "é<\"x\">&'+", "b": [1, 2], "c": {}, "d": [], "e": null, "f": true});
        assert_eq!(
            write(&v, false, Escape::Default),
            r#"{"a":"\u00E9\u003C\u0022x\u0022\u003E\u0026\u0027\u002B","b":[1,2],"c":{},"d":[],"e":null,"f":true}"#
        );
        assert_eq!(write(&json!({"a": "é\"\\\n"}), false, Escape::Relaxed), "{\"a\":\"é\\\"\\\\\\n\"}");
        let nl = NL;
        assert_eq!(write(&json!({"a": [1], "b": {}}), true, Escape::Default), format!("{{{nl}  \"a\": [{nl}    1{nl}  ],{nl}  \"b\": {{}}{nl}}}"));
        assert_eq!(write(&json!("😀"), false, Escape::Default), "\"\\uD83D\\uDE00\"");
    }

    #[test]
    fn numbers_compare_by_value() {
        assert!(same(&json!(5), &json!(5.0)));
        assert!(!same(&json!(5), &json!(5.5)));
        assert!(same(&json!({"a": [1, "x"]}), &json!({"a": [1.0, "x"]})));
        assert!(same_opt(None, Some(&Value::Null)));
    }
}
