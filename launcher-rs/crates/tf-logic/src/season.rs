//! Ports `launcher/Logic/Season.cs` ((Triforce, 12-05)): the launcher's seasonal look. The page (ui/season.js, season.css)
//! dresses for the season the launcher names in its hello: Christmas from December 1 to January 6 by the PC's own date (the
//! crest in its Santa hat, a few soft flakes, a warm light behind the crest, crimson and pine beside the gold).
//! TRIFORCE_SEASON overrides the date, for testing and for anyone who wants it off: christmas (or xmas) shows it any day, off
//! (or none, 0) never.

use chrono::{Datelike, NaiveDateTime};

/// Christmas's name in the hello.
pub const CHRISTMAS: &str = "christmas";

/// The season the launcher dresses for at local time `now`: "christmas", or "" for none. env: TRIFORCE_SEASON's value
/// (christmas / xmas, off / none / 0; anything else, or nothing, goes by the date).
pub fn current(now: NaiveDateTime, env: Option<&str>) -> &'static str {
    match env.unwrap_or("").trim().to_lowercase().as_str() {
        "christmas" | "xmas" => return CHRISTMAS,
        "off" | "none" | "0" => return "",
        _ => {}
    }
    if now.month() == 12 || (now.month() == 1 && now.day() <= 6) { CHRISTMAS } else { "" }
}

/// The season now, from this PC's clock and TRIFORCE_SEASON.
pub fn now() -> &'static str {
    current(chrono::Local::now().naive_local(), std::env::var("TRIFORCE_SEASON").ok().as_deref())
}
