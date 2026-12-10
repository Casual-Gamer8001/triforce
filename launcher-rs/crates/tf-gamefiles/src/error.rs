//! The exceptions of `launcher/Core/GameFiles` that callers tell apart (`catch (Exception e) when (e is IOException ||
//! e is InvalidDataException ...)`), as one error type with a kind. Every error this crate returns is an
//! [`anyhow::Error`] holding either a [`GameFilesError`] or a [`std::io::Error`] (what the file system said);
//! [`kind`], [`is`] and [`is_io`] answer the C# `is` tests.

use std::fmt;

/// Which C# exception an error stands for.
#[derive(Clone, Copy, Debug, PartialEq, Eq, Hash)]
pub enum ErrorKind {
    /// `InvalidDataException`: a damaged or crafted file, refused with a reason.
    InvalidData,
    /// `NotSupportedException`: a format or codec this code does not handle.
    NotSupported,
    /// `FileNotFoundException` (an `IOException`).
    FileNotFound,
    /// `DirectoryNotFoundException` (an `IOException`).
    DirectoryNotFound,
    /// `EndOfStreamException` (an `IOException`).
    EndOfStream,
    /// `ArgumentException`.
    Argument,
    /// `IndexOutOfRangeException` / `ArgumentOutOfRangeException`: a read past the end of the data where the C# did not
    /// check first (it threw; this code says so instead of panicking).
    OutOfRange,
    /// `KeyNotFoundException`.
    KeyNotFound,
    /// `InvalidOperationException`.
    InvalidOperation,
    /// `FormatException` (a colour that is not hex digits).
    Format,
    /// `ZstdException`: zstd refused the data (not an `IOException` in C#).
    Zstd,
}

/// An error of this crate: its kind (the C# exception type) and its message (the C# one).
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct GameFilesError {
    /// The C# exception type it stands for.
    pub kind: ErrorKind,
    /// The message, as the C# exception's `Message`.
    pub message: String,
}

impl GameFilesError {
    /// An error of that kind with that message.
    pub fn new(kind: ErrorKind, message: impl Into<String>) -> Self {
        GameFilesError { kind, message: message.into() }
    }
}

impl fmt::Display for GameFilesError {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        f.write_str(&self.message)
    }
}

impl std::error::Error for GameFilesError {}

/// The kind of the first [`GameFilesError`] in the error's chain (None for an I/O error or any other).
pub fn kind(e: &anyhow::Error) -> Option<ErrorKind> {
    e.chain().find_map(|c| c.downcast_ref::<GameFilesError>()).map(|g| g.kind)
}

/// Whether the error is of that kind (C# `e is XException`).
pub fn is(e: &anyhow::Error, k: ErrorKind) -> bool {
    kind(e) == Some(k)
}

/// Whether the error is one C# counts as an `IOException`: what the file system said, a missing file or folder, or a file
/// that ends early.
pub fn is_io(e: &anyhow::Error) -> bool {
    e.chain().any(|c| {
        c.downcast_ref::<std::io::Error>().is_some()
            || matches!(
                c.downcast_ref::<GameFilesError>().map(|g| g.kind),
                Some(ErrorKind::FileNotFound | ErrorKind::DirectoryNotFound | ErrorKind::EndOfStream)
            )
    })
}

/// An error of that kind, as an `anyhow::Error`.
pub(crate) fn err(kind: ErrorKind, message: impl Into<String>) -> anyhow::Error {
    anyhow::Error::new(GameFilesError::new(kind, message))
}

pub(crate) fn invalid_data(message: impl Into<String>) -> anyhow::Error {
    err(ErrorKind::InvalidData, message)
}

pub(crate) fn not_supported(message: impl Into<String>) -> anyhow::Error {
    err(ErrorKind::NotSupported, message)
}

pub(crate) fn argument(message: impl Into<String>) -> anyhow::Error {
    err(ErrorKind::Argument, message)
}

/// .NET's message for an index past an array.
pub(crate) fn out_of_range() -> anyhow::Error {
    err(ErrorKind::OutOfRange, "Index was outside the bounds of the array.")
}

/// A zstd error code as the `ZstdException` ZstdSharp throws for it (the message is zstd's own name for the code).
pub(crate) fn zstd_code(code: usize) -> anyhow::Error {
    err(ErrorKind::Zstd, zstd::zstd_safe::get_error_name(code))
}

/// An error of a zstd stream (the `zstd` crate gives `io::Error`s): an input that ends inside a frame is an
/// `EndOfStreamException` as ZstdSharp's stream throws, zstd's own refusals a `ZstdException`, the rest as they are.
pub(crate) fn zstd_stream(e: std::io::Error) -> anyhow::Error {
    match e.kind() {
        std::io::ErrorKind::UnexpectedEof => err(ErrorKind::EndOfStream, "Premature end of stream"),
        std::io::ErrorKind::Other => err(ErrorKind::Zstd, e.to_string()),
        _ => anyhow::Error::new(e),
    }
}

/// A snapshot of an error that can be handed out again (C# `Lazy<T>` keeps a factory's exception and throws it on every
/// later use).
#[derive(Clone, Debug)]
pub(crate) enum Kept {
    Game(GameFilesError),
    Io(std::io::ErrorKind, String),
    Other(String),
}

impl Kept {
    pub(crate) fn of(e: &anyhow::Error) -> Kept {
        if let Some(g) = e.downcast_ref::<GameFilesError>() {
            Kept::Game(g.clone())
        } else if let Some(io) = e.downcast_ref::<std::io::Error>() {
            Kept::Io(io.kind(), io.to_string())
        } else {
            Kept::Other(format!("{e:#}"))
        }
    }

    pub(crate) fn error(&self) -> anyhow::Error {
        match self {
            Kept::Game(g) => anyhow::Error::new(g.clone()),
            Kept::Io(k, m) => anyhow::Error::new(std::io::Error::new(*k, m.clone())),
            Kept::Other(m) => anyhow::anyhow!("{m}"),
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn kinds_and_io() {
        let e = invalid_data("bad");
        assert!(is(&e, ErrorKind::InvalidData));
        assert!(!is_io(&e));
        assert_eq!(e.to_string(), "bad");
        let nf = err(ErrorKind::FileNotFound, "gone");
        assert!(is_io(&nf));
        let io = anyhow::Error::new(std::io::Error::other("disk"));
        assert!(is_io(&io) && kind(&io).is_none());
        let kept = Kept::of(&nf).error();
        assert!(is(&kept, ErrorKind::FileNotFound) && kept.to_string() == "gone");
    }
}
