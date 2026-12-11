//! Ports `launcher/Logic/Guard/Space.cs`: room on a disk, asked before it is needed, and the errors the guards raise. A
//! download or an unpacking that ran out of room stopped somewhere in the middle with Windows' own words for it and left half
//! of itself behind; asked first, the player is told how much it takes and how much there is, before anything is written.

use std::fmt;

/// What a disk keeps free beyond what is about to be written to it.
pub const MARGIN: i64 = 32 << 20;

/// None when the free bytes are room for need more of them and the margin, or are not known; else the sentence that says
/// there is no room for what, how much it takes and how much is free (what it takes rounded up and what is free rounded down,
/// so the two numbers never read the same).
pub fn problem(what: &str, need: i64, free: Option<i64>, disk: &str) -> Option<String> {
    let need = need.max(0) + MARGIN;
    let f = free?;
    if f >= need {
        return None;
    }
    Some(format!(
        "There is no room for {what} on {disk}: it takes {} MB there, and {} MB are free. Make room and try again.",
        (need + (1 << 20) - 1) >> 20,
        f.max(0) >> 20
    ))
}

macro_rules! message_error {
    ($(#[$doc:meta])* $name:ident) => {
        $(#[$doc])*
        #[derive(Debug, Clone, PartialEq, Eq)]
        pub struct $name(pub String);
        impl fmt::Display for $name {
            fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
                f.write_str(&self.0)
            }
        }
        impl std::error::Error for $name {}
    };
}

message_error!(
    /// NoRoomException: there is no room for what is about to be written (problem's sentence), said before any of it is.
    NoRoom
);
message_error!(
    /// CutOffException: a download stopped before its end (the connection was cut, went silent or closed early): its part is
    /// kept, and the next try goes on from it.
    CutOff
);
message_error!(
    /// NotStartedException: the launcher an update brought could not start, and what was done about it.
    NotStarted
);

/// NoReleaseException: the release server has no release (404, an empty list, an empty tag).
#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub struct NoRelease;
impl fmt::Display for NoRelease {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        f.write_str("There is no Triforce release yet.")
    }
}
impl std::error::Error for NoRelease {}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn room() {
        assert_eq!(problem("x", 100, None, "C:\\"), None);
        assert_eq!(problem("x", 100 << 20, Some(1 << 40), "C:\\"), None);
        let p = problem("the tools", 300 << 20, Some(100 << 20), "C:\\").unwrap();
        assert_eq!(p, "There is no room for the tools on C:\\: it takes 332 MB there, and 100 MB are free. Make room and try again.");
        assert!(problem("x", -5, Some(-1), "D:\\").unwrap().contains("and 0 MB are free"));
    }
}
