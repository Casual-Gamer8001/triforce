//! JSON written as Python's `json.dump` writes it with its defaults (", " and ": " between items, every character past
//! ASCII as \uXXXX), so that a file this tool writes is the file nup.py writes.

/// A string as json.dumps writes it (ensure_ascii).
pub fn string(s: &str) -> String {
    let mut out = String::with_capacity(s.len() + 2);
    out.push('"');
    for c in s.chars() {
        match c {
            '"' => out.push_str("\\\""),
            '\\' => out.push_str("\\\\"),
            '\n' => out.push_str("\\n"),
            '\r' => out.push_str("\\r"),
            '\t' => out.push_str("\\t"),
            '\u{8}' => out.push_str("\\b"),
            '\u{c}' => out.push_str("\\f"),
            c if (c as u32) < 0x20 || (c as u32) > 0x7e => {
                let mut units = [0u16; 2];
                for u in c.encode_utf16(&mut units) {
                    out.push_str(&format!("\\u{:04x}", u));
                }
            }
            c => out.push(c),
        }
    }
    out.push('"');
    out
}

/// nup.py's zs_checked.json: {"files": n, "damaged": [paths]}.
pub fn zs_checked(files: u64, damaged: &[String]) -> String {
    let list: Vec<String> = damaged.iter().map(|d| string(d)).collect();
    format!("{{\"files\": {}, \"damaged\": [{}]}}", files, list.join(", "))
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn as_python_writes_it() {
        // (the backslash as \x5c: an escape written out here would be taken for the character it names)
        assert_eq!(zs_checked(3, &["a/b.zs".into(), "c\u{e9}.zs".into()]), "{\"files\": 3, \"damaged\": [\"a/b.zs\", \"c\x5cu00e9.zs\"]}");
        assert_eq!(string("\u{1f600}"), "\"\x5cud83d\x5cude00\"");
        assert_eq!(zs_checked(0, &[]), r#"{"files": 0, "damaged": []}"#);
        assert_eq!(string("x\"y\\"), r#""x\"y\\""#);
        assert_eq!(string("\u{7f}"), r#""\u007f""#);
    }
}
