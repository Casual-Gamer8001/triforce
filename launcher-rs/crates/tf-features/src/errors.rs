//! The exceptions of this crate's C# files that a caller (or a check) catches by their type, as error types to downcast
//! (`anyhow::Error::downcast_ref`). Their text is the C# exception's message.
use std::fmt;

macro_rules! message_error {
    ($(#[$doc:meta])* $name:ident) => {
        $(#[$doc])*
        #[derive(Clone, Debug, PartialEq, Eq)]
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
    /// FormatException: a text that is not what it should be (a texture pack's manifest, OOTRR's settings).
    FormatError
);
message_error!(
    /// InvalidDataException: a file whose bytes are not the ones expected (a texture pack's part, a picture too large).
    InvalidDataError
);
message_error!(
    /// ArgumentException: an argument refused (a picture's address that is not https).
    ArgumentError
);
