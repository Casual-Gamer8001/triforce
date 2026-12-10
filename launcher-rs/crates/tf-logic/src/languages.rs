//! Ports `launcher/Logic/Languages.cs`: the game's languages.

/// One of the game's languages: the code make_game.py takes (--language) and writes to language.txt, its name in English
/// (make_game.py LANGUAGES) and in itself (old Strings.cs).
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct GameLanguage {
    /// The code ("en-US").
    pub code: &'static str,
    /// Its name in English.
    pub english_name: &'static str,
    /// Its name in itself.
    pub native_name: &'static str,
}

const fn lang(code: &'static str, english_name: &'static str, native_name: &'static str) -> GameLanguage {
    GameLanguage { code, english_name, native_name }
}

/// The 16 codes, identical in make_game.py LANGUAGES (nx2/make_game.py:60-63) and the old Strings.cs All.
pub const ALL: [GameLanguage; 16] = [
    lang("en-US", "English (US)", "English (US)"),
    lang("en-GB", "English (UK)", "English (UK)"),
    lang("fr", "French (France)", "Français"),
    lang("fr-CA", "French (Canada)", "Français (Canada)"),
    lang("de", "German", "Deutsch"),
    lang("it", "Italian", "Italiano"),
    lang("es", "Spanish (Spain)", "Español (España)"),
    lang("es-419", "Spanish (Latin America)", "Español (Latinoamérica)"),
    lang("pt-BR", "Portuguese (Brazil)", "Português (Brasil)"),
    lang("nl", "Dutch", "Nederlands"),
    lang("pl", "Polish", "Polski"),
    lang("ru", "Russian", "Русский"),
    lang("ja", "Japanese", "日本語"),
    lang("ko", "Korean", "한국어"),
    lang("zh-Hans", "Chinese (Simplified)", "简体中文"),
    lang("zh-Hant", "Chinese (Traditional)", "繁體中文"),
];

/// The language of a code (exact), None when the game has no such language.
pub fn find(code: Option<&str>) -> Option<GameLanguage> {
    let code = code?;
    ALL.iter().copied().find(|l| l.code == code)
}

/// The language closest to the system's own (old Strings.cs Default): the exact one, then the same family, else English (US).
/// name: a culture name ("de-AT"); when none is given, LANG's (the C# ran with invariant globalization, whose culture says
/// nothing: LANG=de_AT.UTF-8 does).
pub fn default(name: Option<&str>) -> GameLanguage {
    let mut name = name.unwrap_or("").to_string();
    if name.is_empty() {
        if let Ok(lang) = std::env::var("LANG") {
            if !lang.is_empty() {
                name = lang.split('.').next().unwrap_or("").replace('_', "-");
            }
        }
    }
    if let Some(pick) = ALL.iter().find(|l| l.code.eq_ignore_ascii_case(&name)) {
        return *pick;
    }
    let lower = name.to_ascii_lowercase();
    if lower.starts_with("zh") {
        let hant = name.contains("TW") || name.contains("HK") || name.contains("Hant");
        return find(Some(if hant { "zh-Hant" } else { "zh-Hans" })).unwrap_or(ALL[0]);
    }
    if lower.starts_with("es-") && !name.eq_ignore_ascii_case("es-ES") {
        return find(Some("es-419")).unwrap_or(ALL[0]);
    }
    if lower.starts_with("pt") {
        return find(Some("pt-BR")).unwrap_or(ALL[0]);
    }
    let two = name.split('-').next().unwrap_or("").to_lowercase();
    ALL.iter().copied().find(|l| l.code == two).unwrap_or(ALL[0])
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn defaults() {
        assert_eq!(default(Some("de-AT")).code, "de");
        assert_eq!(default(Some("fr-CA")).code, "fr-CA");
        assert_eq!(default(Some("fr-BE")).code, "fr");
        assert_eq!(default(Some("zh-TW")).code, "zh-Hant");
        assert_eq!(default(Some("zh-CN")).code, "zh-Hans");
        assert_eq!(default(Some("es-MX")).code, "es-419");
        assert_eq!(default(Some("es-ES")).code, "es");
        assert_eq!(default(Some("pt-PT")).code, "pt-BR");
        assert_eq!(default(Some("en-gb")).code, "en-GB");
        assert_eq!(default(Some("xx-YY")).code, "en-US");
        assert_eq!(ALL.len(), 16);
        assert!(find(Some("ja")).is_some() && find(Some("JA")).is_none() && find(None).is_none());
    }
}
