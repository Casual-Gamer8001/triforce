// ((Triforce, 12-05) The launcher's seasonal look. The page (ui/season.js, season.css) dresses for the season the launcher
// names in its hello: Christmas from December 1 to January 6 by the PC's own date (the crest in its Santa hat, a few soft
// flakes, a warm light behind the crest, crimson and pine beside the gold). TRIFORCE_SEASON overrides the date, for testing
// and for anyone who wants it off: christmas (or xmas) shows it any day, off (or none, 0) never.
namespace Triforce.Logic;

public static class Season
{
    public const string Christmas = "christmas";

    /// <summary>The season the launcher dresses for at local time now: "christmas", or "" for none. env: TRIFORCE_SEASON's
    /// value (christmas / xmas, off / none / 0; anything else, or nothing, goes by the date).</summary>
    public static string Current(DateTime now, string? env)
    {
        switch ((env ?? "").Trim().ToLowerInvariant())
        {
            case "christmas": case "xmas": return Christmas;
            case "off": case "none": case "0": return "";
        }
        return now.Month == 12 || (now.Month == 1 && now.Day <= 6) ? Christmas : "";
    }

    /// <summary>The season now, from this PC's clock and TRIFORCE_SEASON.</summary>
    public static string Now() => Current(DateTime.Now, Environment.GetEnvironmentVariable("TRIFORCE_SEASON"));
}
