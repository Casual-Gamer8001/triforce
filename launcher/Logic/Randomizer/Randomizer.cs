// (Triforce) The Randomizer page's seeds: made with OOTRR (Ootrr.cs) from the built game folder's own romfs and put in its mods
// folder as one mod each, so the game, the Mods page and a player arranging folders by hand all see the same thing:
//   <game>\mods\Randomizer <seed>\romfs\...                the seed's game files (OOTRR's build, NX2navi's layout)
//   <game>\mods\Randomizer <seed>\ootrr\seed.ootrr          the seed file (its settings string inside), spoiler.txt, settings.json
//   <game>\mods\Randomizer <seed>\triforce_rando.json       what the page lists it by: seed, settings string, OOTRR's version
//   <game>\mods\Randomizer <seed>\triforce_mod.json         its name, author and page on the Mods page
// ((Triforce, 11-30) The folder is "~Randomizer <seed>": the ~ sorts the seed after every other mod (host/mods.c: of two mods
// that carry a file, the one whose name sorts last wins it). A seed's event tables (RSDB EventSetting, GameAnalyzedEventInfo)
// register the events its chests, boss keys and Epona run; a mod that carried its own copies and sorted after "Randomizer" took
// them over, and the seed's chests did not open and its boss warp did nothing (ticket 1576351134820470917, "Song of Time Age
// Swap"). A seed made before is "Randomizer <seed>": Use gives it the ~ when it switches it on.)
// The game reads only romfs (and exefs, cheats) under a mod, so the other files lie there unread. One seed is on at a time: making
// or choosing one switches the others off (ModManager's rename, "-" in front). Nothing is made while the game runs.
using System.Security.Cryptography;
using System.Text.Json;
using System.Text.Json.Nodes;

namespace Triforce.Logic;

/// <summary>The cosmetics OOTRR applies at build time (its --music, --sfx, --colors, --no-title-logo).</summary>
public sealed record RandoCosmetics(string Music = "off", string Sfx = "off", string Colors = "off", bool Title = true)
{
    public static readonly string[] Shuffles = { "off", "grouped", "anywhere" };
    public static readonly string[] ColorModes = { "off", "random" };
    public RandoCosmetics Clean() => new(Shuffles.Contains(Music) ? Music : "off", Shuffles.Contains(Sfx) ? Sfx : "off", ColorModes.Contains(Colors) ? Colors : "off", Title);
}

/// <summary>A seed in the mods folder. NetPlay: a randomizer lobby's seed, built here from its seed file alone (ApplyAsync).</summary>
public sealed record RandoSeed(Mod Mod, string Seed, string Settings, string Version, DateTime? Made, RandoCosmetics Cosmetics, string Preset = "", bool NetPlay = false)
{
    public string Files => Path.Combine(Mod.Path, Randomizer.FilesFolder);
    public string Spoiler => Path.Combine(Files, "spoiler.txt");
    public string SeedFile => Path.Combine(Files, "seed.ootrr");
}

/// <summary>A seed just made: it, and the mods that are on and carry some of its files (Wins: that mod sorts after it, so the game
/// takes that mod's copy).</summary>
public sealed record RandoMade(RandoSeed Seed, IReadOnlyList<(string Name, int Files, bool Wins)> Shared);

/// <summary>((NetPlay) What ApplyAsync did with a randomizer lobby's seed file: Ok, the seed on (Seed: its text), or Why not, in
/// one line. GameRuns: the game still ran when the wait for it ended, so nothing is started over it.</summary>
public sealed record RandoApplied(bool Ok, string Seed, string Why, bool GameRuns);

/// <summary>What the page keeps between runs: the settings, the seed text and the cosmetics (randomizer\choices.json in the launcher's folder).</summary>
public sealed class RandoChoices
{
    public JsonObject? Values { get; set; }
    public string Seed { get; set; } = "";
    public RandoCosmetics Cosmetics { get; set; } = new();
}

public sealed class Randomizer
{
    public const string Marker = "triforce_rando.json";
    public const string FilesFolder = "ootrr";
    public const string Prefix = "Randomizer ";
    /// <summary>In front of a seed's folder: it sorts after every other mod's (~ comes after the letters and digits, as the game
    /// compares names).</summary>
    public const string Last = "~";

    readonly TriforceContext ctx;
    public Ootrr Tool { get; }
    public ModManager Manager { get; }
    public Randomizer(TriforceContext ctx, Ootrr? tool = null, ModManager? mods = null)
    {
        this.ctx = ctx;
        Tool = tool ?? new Ootrr(ctx);
        Manager = mods ?? new ModManager(ctx);
    }

    // ---------------- the settings OOTRR has ----------------

    /// <summary>OOTRR's settings, from the installed program (settings-dump).</summary>
    public async Task<RandoSchema> SchemaAsync(CancellationToken token)
    {
        var run = await Tool.RunAsync(new[] { "settings-dump", "--compact" }, null, token).ConfigureAwait(false);
        return RandoSchema.Parse(run.Out);
    }

    /// <summary>A settings string (OOTRR1-...) read by OOTRR into values over the defaults, and what it warned about.</summary>
    public async Task<(JsonObject Values, IReadOnlyList<string> Warnings)> DecodeAsync(RandoSchema schema, string text, CancellationToken token)
    {
        text = text.Trim();
        if (text.Length == 0 || text.Length > 4000 || text.Any(char.IsWhiteSpace))
            throw new OotrrException("That is not a settings string: one comes as a single word that starts with " + (schema.StringPrefix.Length > 0 ? schema.StringPrefix : "OOTRR") + ".");
        OotrrRun run;
        try { run = await Tool.RunAsync(new[] { "settings-dump", "--decode", text, "--compact" }, null, token).ConfigureAwait(false); }
        catch (OotrrException e) when (e.Exit != null)
        {
            // ((Triforce, 12-05) OOTRR read the string and said no: often a string from another OOTRR version. Said so, in its words)
            var why = e.Message.StartsWith(Stopped, StringComparison.Ordinal) ? e.Message.Substring(Stopped.Length) : e.Message;
            throw new OotrrException("OOTRR " + Tool.Version + " could not read that settings string (" + why.TrimEnd('.') + "). A string made with another " +
                                     "OOTRR version may not fit this one: ask for one made with OOTRR " + Tool.Version + ", or set the settings by hand.", e.Exit);
        }
        JsonNode? root;
        try { root = JsonNode.Parse(run.Out); } catch (JsonException) { throw new OotrrException("The randomizer's answer could not be read."); }
        var warnings = (root?["warnings"] as JsonArray ?? new JsonArray()).Select(w => w?.ToString() ?? "").Where(w => w.Length > 0).ToList();
        var raw = root?["settings"] as JsonObject;
        // (what this OOTRR cannot apply yet, or would refuse: the default there, and said)
        if (raw != null) warnings.AddRange(schema.Gaps(raw).Select(g => g.Setting + ": " + g.Asked + " cannot be used with OOTRR " + Tool.Version + ", so it is " + g.Gets));
        return (schema.Adopt(raw), warnings);
    }

    string? checkedFor, checkedSays;
    /// <summary>((Triforce, 12-05) The check's folder under the randomizer's: an update tries a new OOTRR in its own.</summary>
    public string CheckName { get; init; } = "check";
    /// <summary>How Ootrr.ErrorOf begins what a failed run says.</summary>
    const string Stopped = "The randomizer stopped: ";

    /// <summary>Can OOTRR make a seed with these settings? It places a throwaway seed (a fraction of a second: generate only, no
    /// build), so what it refuses is said before anything is written: null when it can, else what it says, in the settings' own
    /// words (Friendly). OOTRR 0.8.2 refused three of its own five presets this way. The answer is kept for the same settings, when
    /// OOTRR gave one: a program that could not be run throws (OotrrException without Exit) and is asked again next time.</summary>
    public async Task<string?> CheckAsync(RandoSchema schema, JsonObject values, CancellationToken token)
    {
        var settings = schema.ForOotrr(values).ToJsonString();
        if (settings == checkedFor) return checkedSays;
        var work = Path.Combine(ctx.Home, WorkFolder, CheckName);
        ctx.Require(work);
        Directory.CreateDirectory(work);
        var file = Path.Combine(work, "settings.json");
        await File.WriteAllTextAsync(file, settings, token).ConfigureAwait(false);
        string? says = null;
        try { await Tool.RunAsync(new[] { "generate", file, "check", Path.Combine(work, "check.ootrr") }, null, token).ConfigureAwait(false); }
        catch (OotrrException e) when (e.Exit != null) { says = Friendly(schema, e.Message.StartsWith(Stopped, StringComparison.Ordinal) ? e.Message.Substring(Stopped.Length) : e.Message); }
        (checkedFor, checkedSays) = (settings, says);
        return says;
    }

    static readonly System.Text.RegularExpressions.Regex IsValue = new(@"\b([a-z][a-z0-9_]*) is ([a-z0-9_]+)", System.Text.RegularExpressions.RegexOptions.CultureInvariant);
    static readonly System.Text.RegularExpressions.Regex Only = new(@"\(only ([a-z0-9_, ]+?) (and ([a-z0-9_]+) )?(works?)\)", System.Text.RegularExpressions.RegexOptions.CultureInvariant);

    /// <summary>OOTRR's "bridge is stones, which this build cannot apply yet (only vanilla and dungeons work)" with the setting's and
    /// its choices' labels: "Rainbow Bridge is Stones, which ... (only Vanilla and Rewards work)".</summary>
    public static string Friendly(RandoSchema schema, string message)
    {
        var m = IsValue.Match(message);
        if (!m.Success || schema.Find(m.Groups[1].Value) is not { } s) return message;
        string Label(string id) => s.Choices.FirstOrDefault(c => c.Id == id.Trim())?.Label ?? id.Trim();
        var o = message.Substring(0, m.Index) + s.Label + " is " + Label(m.Groups[2].Value) + message.Substring(m.Index + m.Length);
        return Only.Replace(o, x =>
        {
            var list = x.Groups[1].Value.Split(',', StringSplitOptions.RemoveEmptyEntries | StringSplitOptions.TrimEntries).Select(Label).ToList();
            if (x.Groups[3].Success) list.Add(Label(x.Groups[3].Value));
            return "(only " + (list.Count > 1 ? string.Join(", ", list.Take(list.Count - 1)) + " and " + list[^1] : list.FirstOrDefault() ?? "") + " " + x.Groups[4].Value + ")";
        });
    }

    // ---------------- what the page keeps ----------------

    /// <summary>The launcher's own folder for the randomizer (in its folder, beside tools: Uninstaller.OwnFolders): the kept choices,
    /// the check's throwaway seed, each seed's work while it is made.</summary>
    public const string WorkFolder = "randomizer";
    string ChoicesFile => Path.Combine(ctx.Home, WorkFolder, "choices.json");

    public RandoChoices LoadChoices()
    {
        try
        {
            if (!File.Exists(ChoicesFile)) return new RandoChoices();
            // (a file that is not an object of objects, written by hand or cut short, is no choices: the defaults)
            if (JsonNode.Parse(File.ReadAllText(ChoicesFile)) is not JsonObject root) return new RandoChoices();
            var cos = root["cosmetics"] as JsonObject;
            string S(JsonObject? n, string k, string otherwise) => n?[k] is JsonValue v && v.TryGetValue<string>(out var s) ? s : otherwise;
            return new RandoChoices
            {
                Values = root["values"] as JsonObject is { } vals ? (JsonObject)vals.DeepClone() : null,
                Seed = S(root, "seed", "") is var seed && seed.Length <= MaxSeed && !seed.Any(char.IsControl) ? seed.Trim() : "",
                Cosmetics = new RandoCosmetics(S(cos, "music", "off"), S(cos, "sfx", "off"), S(cos, "colors", "off"),
                    !(cos?["title"] is JsonValue t && t.TryGetValue<bool>(out var on) && !on)).Clean(),
            };
        }
        catch (Exception e) when (e is IOException || e is JsonException || e is UnauthorizedAccessException || e is InvalidOperationException)
        {
            ctx.Log.Write("randomizer: " + ChoicesFile + " could not be read: " + e.Message);
            return new RandoChoices();
        }
    }

    public void SaveChoices(RandoChoices c)
    {
        if (ctx.NoWrites || !ctx.Allowed(ChoicesFile)) return;
        var o = new JsonObject
        {
            ["values"] = c.Values?.DeepClone(),
            ["seed"] = c.Seed,
            ["cosmetics"] = new JsonObject { ["music"] = c.Cosmetics.Music, ["sfx"] = c.Cosmetics.Sfx, ["colors"] = c.Cosmetics.Colors, ["title"] = c.Cosmetics.Title },
        };
        try
        {
            Directory.CreateDirectory(Path.GetDirectoryName(ChoicesFile)!);
            var tmp = ChoicesFile + ".new";
            File.WriteAllText(tmp, o.ToJsonString(new JsonSerializerOptions { WriteIndented = true }));
            File.Move(tmp, ChoicesFile, true);
        }
        catch (Exception e) when (e is IOException || e is UnauthorizedAccessException) { ctx.Log.Write("randomizer: choices not kept: " + e.Message); }
    }

    // ---------------- seeds ----------------

    /// <summary>A seed text for a new seed: eight letters and digits that read clearly (no 0/O, 1/I).</summary>
    public static string RandomSeed()
    {
        const string abc = "ABCDEFGHJKLMNPQRSTUVWXYZ23456789";
        return string.Concat(Enumerable.Range(0, 8).Select(_ => abc[RandomNumberGenerator.GetInt32(abc.Length)]));
    }

    /// <summary>A seed text as a folder may carry it (OOTRR takes a mod name of letters, digits, space, _ - ! . and at most 64 of them;
    /// the game leaves out a folder that starts with - or _).</summary>
    public static string FolderName(string seed)
    {
        var chars = seed.Trim().Select(c => char.IsAsciiLetterOrDigit(c) || c == '-' || c == '!' ? c : c == ' ' || c == '_' || c == '.' ? ' ' : '-').ToArray();
        var clean = string.Join(" ", new string(chars).Split(' ', StringSplitOptions.RemoveEmptyEntries)).Trim('-', ' ');
        while (clean.Contains("--")) clean = clean.Replace("--", "-");
        if (clean.Length == 0) clean = "seed";
        var name = Last + Prefix + clean;
        return name.Length <= 60 ? name : name.Substring(0, 60).TrimEnd(' ', '-');
    }

    /// <summary>The name a seed's folder takes when it is switched on: a seed made before 11-30 ("Randomizer &lt;seed&gt;", which
    /// another mod could sort after) gets the ~ in front; null for one that keeps its name (one that has it, or one numbered on
    /// the Mods page: that order is the player's).</summary>
    public static string? OnName(string folder)
    {
        var (_, number, name) = Mods.Parse(folder);
        return number == null && name.StartsWith(Prefix, StringComparison.Ordinal) ? Last + name : null;
    }

    /// <summary>A folder name for a new seed that no folder of the mods folder has yet, on or off (" 2", " 3" ... after it).</summary>
    internal static string FreeName(string mods, string name)
    {
        bool Taken(string n) => new[] { n, "-" + n, "_" + n }.Any(x => Directory.Exists(Path.Combine(mods, x)) || File.Exists(Path.Combine(mods, x)));
        if (!Taken(name)) return name;
        for (var k = 2; ; k++) if (!Taken(name + " " + k)) return name + " " + k;
    }

    /// <summary>The seeds in a game folder's mods folder, in the game's order.</summary>
    public List<RandoSeed> Seeds(string game)
    {
        var list = new List<RandoSeed>();
        foreach (var m in Manager.ListGame(game, false))
            if (Read(m) is { } s) list.Add(s);
        return list;
    }

    static RandoSeed? Read(Mod m)
    {
        try
        {
            var file = Path.Combine(m.Path, Marker);
            if (!File.Exists(file)) return null;
            if (JsonNode.Parse(File.ReadAllText(file)) is not JsonObject r) return null;
            // (the file lies in a folder anyone can write to: its texts are kept short, and the cosmetics are only the known ones)
            string S(string k, int max = 400) => r[k] is JsonValue v && v.TryGetValue<string>(out var s) ? (s.Length <= max ? s : s.Substring(0, max)) : "";
            DateTime? made = DateTime.TryParse(S("made"), null, System.Globalization.DateTimeStyles.RoundtripKind, out var d) ? d : null;
            return new RandoSeed(m, S("seed", MaxSeed), S("settings", 8000), S("ootrr", 40), made,
                new RandoCosmetics(S("music"), S("sfx"), S("colors"), !(r["title"] is JsonValue t && t.TryGetValue<bool>(out var on) && !on)).Clean(), S("preset", 80),
                r["netplay"] is JsonValue n && n.TryGetValue<bool>(out var lobby) && lobby);
        }
        catch (Exception e) when (e is IOException || e is JsonException || e is UnauthorizedAccessException || e is InvalidOperationException) { return null; }
    }

    static readonly string[] RomfsNeeds = { "Pack", "Banc", "Event", "System" };
    /// <summary>The folder a seed is built in before it gets its name: a dot in front, so neither the game (host/mods.c) nor the
    /// Mods page looks at it. A build stopped by anything (Stop, the launcher closed, the PC off) leaves only such a folder, and
    /// the next seed takes it away: a half-made seed is never one the game loads.</summary>
    public const string Making = ".making-";
    /// <summary>The room a seed needs in the mods folder (a seed is 80 to 90 MB; with music or sounds shuffled, more).</summary>
    public const long Room = 400L << 20;
    /// <summary>The longest seed text taken.</summary>
    public const int MaxSeed = 200;

    /// <summary>Makes a seed and puts it in the game's mods folder, on, with every other seed off. preset: the name its settings
    /// go by (a preset's, or Custom), kept with it. progress: a line for the page as OOTRR works.</summary>
    public async Task<RandoMade> MakeAsync(string game, RandoSchema schema, JsonObject values, string seed, RandoCosmetics cos, Action<string>? progress, CancellationToken token, string? preset = null)
    {
        seed = seed.Trim();
        if (seed.Length == 0) seed = RandomSeed();
        if (seed.Length > MaxSeed) throw new OotrrException("That seed is too long: " + MaxSeed + " letters at most.");
        if (seed.Any(char.IsControl)) throw new OotrrException("A seed cannot hold line breaks or other control characters.");
        // ((NetPlay) one seed at a time: a lobby's seed is made by a launcher without a window, into the same mods folder)
        using var busy = TryBusy() ?? throw new OotrrException(Busy);
        return await BuildAsync(game, seed, cos, preset ?? "", false, async (work, seedFile) =>
        {
            var settingsFile = Path.Combine(work, "settings.json");
            await File.WriteAllTextAsync(settingsFile, schema.ForOotrr(values).ToJsonString(new JsonSerializerOptions { WriteIndented = true }), token).ConfigureAwait(false);
            progress?.Invoke("Placing the items");
            await Tool.RunAsync(new[] { "generate", settingsFile, seed, seedFile, "--spoiler", Path.Combine(work, "spoiler.txt") }, null, token).ConfigureAwait(false);
        }, progress, token).ConfigureAwait(false);
    }

    /// <summary>Builds a seed into the game's mods folder and switches it on, every other seed off: what Make and ApplyAsync share.
    /// place(work, seedFile) puts the seed file the build reads into the work folder (Make: OOTRR generates it, with settings.json
    /// and spoiler.txt beside it, which the seed keeps when they are there). The caller holds the lock (TryBusy). netPlay: a
    /// lobby's seed, said so in its marker.</summary>
    async Task<RandoMade> BuildAsync(string game, string seed, RandoCosmetics cos, string preset, bool netPlay, Func<string, string, Task> place, Action<string>? progress, CancellationToken token)
    {
        cos = cos.Clean();
        var romfs = NeedRomfs(game);
        if (Manager.GameRuns(game)) throw new OotrrException("Close the game first: it reads its mods when it starts.");
        if (!Tool.Have) throw new OotrrException("The randomizer is not installed yet.");
        var mods = Mods.FolderOf(game);
        ctx.Require(mods);
        Directory.CreateDirectory(mods);
        if (ctx.SpaceProblem("The seed", Room, mods) is { } room) throw new OotrrException(room);
        Sweep(mods);
        MarkSeeds(game);
        var staging = Making + Guid.NewGuid().ToString("N").Substring(0, 10);
        var building = Path.Combine(mods, staging);
        var work = Path.Combine(ctx.Home, WorkFolder, "work", Guid.NewGuid().ToString("N").Substring(0, 12));
        ctx.Require(work);
        Directory.CreateDirectory(work);
        string folder;
        try
        {
            var settingsFile = Path.Combine(work, "settings.json");
            var seedFile = Path.Combine(work, "seed.ootrr");
            var spoiler = Path.Combine(work, "spoiler.txt");
            await place(work, seedFile).ConfigureAwait(false);
            if (!File.Exists(seedFile)) throw new OotrrException("The randomizer made no seed file.");
            string settingsString = "", generator = "";
            try
            {
                var sf = JsonNode.Parse(await File.ReadAllTextAsync(seedFile, token).ConfigureAwait(false));
                settingsString = sf?["settings"]?.ToString() ?? "";
                generator = sf?["generator"]?.ToString() ?? "";
            }
            catch (JsonException) { }

            progress?.Invoke("Writing the seed's game files");
            var args = new List<string> { "build", seedFile, romfs, mods, staging, "--host", "nx2navi", "--music", cos.Music, "--sfx", cos.Sfx, "--colors", cos.Colors };
            if (!cos.Title) args.Add("--no-title-logo");
            await Tool.RunAsync(args, l => { if (l.Trim() is { Length: > 0 } t && t.Length < 200) progress?.Invoke(t); }, token).ConfigureAwait(false);
            // ((Triforce, 12-05) OOTRR 0.9 writes a zip of the mod beside it, in the mods folder: the seed is the folder)
            TakeZip(building);
            if (!Directory.Exists(Path.Combine(building, "romfs")) || !Directory.EnumerateFiles(Path.Combine(building, "romfs"), "*", SearchOption.AllDirectories).Any())
                throw new OotrrException("The randomizer wrote no game files for the seed.");
            // (an empty exefs folder from the build carries nothing: it goes, so the Mods page does not list one)
            var exefs = Path.Combine(building, "exefs");
            if (Directory.Exists(exefs) && !Directory.EnumerateFileSystemEntries(exefs).Any()) Directory.Delete(exefs);

            var files = Path.Combine(building, FilesFolder);
            Directory.CreateDirectory(files);
            File.Copy(seedFile, Path.Combine(files, "seed.ootrr"), true);
            if (File.Exists(settingsFile)) File.Copy(settingsFile, Path.Combine(files, "settings.json"), true);
            if (File.Exists(spoiler)) File.Copy(spoiler, Path.Combine(files, "spoiler.txt"), true);
            var opts = new JsonSerializerOptions { WriteIndented = true, Encoder = System.Text.Encodings.Web.JavaScriptEncoder.UnsafeRelaxedJsonEscaping };
            var marker = new JsonObject
            {
                ["seed"] = seed, ["settings"] = settingsString, ["ootrr"] = Tool.Version, ["generator"] = generator, ["preset"] = preset,
                ["made"] = DateTime.UtcNow.ToString("o"), ["music"] = cos.Music, ["sfx"] = cos.Sfx, ["colors"] = cos.Colors, ["title"] = cos.Title,
            };
            if (netPlay) marker["netplay"] = true;
            await File.WriteAllTextAsync(Path.Combine(building, Marker), marker.ToJsonString(opts), token).ConfigureAwait(false);
            await File.WriteAllTextAsync(Path.Combine(building, "triforce_mod.json"), new JsonObject
            {
                ["name"] = "Randomizer · " + seed, ["author"] = "OOTRR " + Tool.Version, ["page"] = Ootrr.Repo,
            }.ToJsonString(opts), token).ConfigureAwait(false);
            token.ThrowIfCancellationRequested();
            // (whole, it gets its name, off: "-" in front. Use then switches the other seeds off before this one on, so the game
            // never finds two seeds on, even when a folder cannot be renamed. A folder of that name made meanwhile: the next free one)
            folder = Path.Combine(mods, "-" + FreeName(mods, FolderName(seed)));
            Directory.Move(building, folder);
        }
        finally
        {
            if (Directory.Exists(building))
                try { Directory.Delete(building, true); } catch (Exception e) { ctx.Log.Write("randomizer: half-made " + building + " left (the game does not read it): " + e.Message); }
            TakeZip(building);
            try { Directory.Delete(work, true); } catch (Exception) { }
        }

        var what = (netPlay ? "netplay seed " : "seed ") + seed;
        var mine = Manager.ListGame(game, false).FirstOrDefault(m => SamePlace(m.Path, folder))
                   ?? throw new OotrrException("The seed's folder is not where it was written: " + folder);
        var s = Read(mine) ?? throw new OotrrException("The seed's folder has no " + Marker + ".");
        string on;
        try { on = Use(game, s); }
        catch (Exception e) when (e is ModsException || e is IOException || e is UnauthorizedAccessException)
        {
            ctx.Log.Write("randomizer: " + what + " made in " + folder + ", left off: " + e.Message);
            throw new OotrrException("Seed " + seed + " is made, but it stays off: " + e.Message + " Turn it on in Your seeds once that is fixed.");
        }
        ctx.Log.Write("randomizer: " + what + " made in " + on);
        var now = Seeds(game).FirstOrDefault(x => SamePlace(x.Mod.Path, on)) ?? throw new OotrrException("The seed's folder is not where it was switched on: " + on);
        return new RandoMade(now, Shared(game, now.Mod.Rel));
    }

    static bool SamePlace(string a, string b) =>
        string.Equals(Path.GetFullPath(a).TrimEnd('\\', '/'), Path.GetFullPath(b).TrimEnd('\\', '/'), OperatingSystem.IsWindows() ? StringComparison.OrdinalIgnoreCase : StringComparison.Ordinal);

    /// <summary>The game folder's romfs, which OOTRR builds a seed from: OotrrException when it is not all there.</summary>
    static string NeedRomfs(string game)
    {
        var romfs = Path.Combine(game, "romfs");
        if (!RomfsNeeds.All(d => Directory.Exists(Path.Combine(romfs, d))))
            throw new OotrrException("The game folder has no complete romfs folder, which the randomizer reads. Build the game again first.");
        return romfs;
    }

    /// <summary>Takes away what a stopped build left in the mods folder (.making-*): never a folder the game reads. The page calls
    /// it when it opens (while no seed is made), Make before each seed. ((NetPlay) Not while another launcher makes a seed
    /// (TryBusy): those folders are its build's.)</summary>
    public void LeftOvers(string mods)
    {
        if (!ctx.Allowed(mods) || !Directory.Exists(mods)) return;
        using var busy = TryBusy();
        if (busy == null) { ctx.Log.Write("randomizer: another launcher is making a seed: the build folders in " + mods + " stay"); return; }
        Sweep(mods);
    }

    void Sweep(string mods)
    {
        if (!ctx.Allowed(mods) || !Directory.Exists(mods)) return;
        try
        {
            foreach (var d in Directory.GetDirectories(mods, Making + "*"))
                try { Directory.Delete(d, true); ctx.Log.Write("randomizer: a stopped build's " + d + " taken away"); }
                catch (Exception e) { ctx.Log.Write("randomizer: " + d + " could not be taken away: " + e.Message); }
            // ((Triforce, 12-05) and the zip OOTRR 0.9 writes beside a build (.making-*.zip, .zip.part while it writes it))
            foreach (var f in Directory.GetFiles(mods, Making + "*"))
                try { File.Delete(f); ctx.Log.Write("randomizer: a build's " + f + " taken away"); }
                catch (Exception e) { ctx.Log.Write("randomizer: " + f + " could not be taken away: " + e.Message); }
        }
        catch (Exception e) when (e is IOException || e is UnauthorizedAccessException) { }
    }

    /// <summary>((NetPlay) The file a launcher holds, shared with nobody, while it makes a seed (in the randomizer's folder: one for
    /// the install, whichever game folder).</summary>
    const string BusyFile = "making.lock";
    /// <summary>What Make says while another launcher holds it.</summary>
    const string Busy = "A NetPlay lobby's seed is being made for the game right now. Make yours once it is done (a minute or two).";

    /// <summary>((NetPlay) The lock of making a seed, held until it is disposed: the page's Make and a lobby's seed applied by a
    /// launcher without a window (ApplyAsync, Startup.ApplySeed) can run at the same time, and both build into the mods folder
    /// (a build first takes every .making-* folder away). Null while another launcher holds it. One that cannot be made at all
    /// refuses nobody (as SaveLock).</summary>
    public IDisposable? TryBusy()
    {
        var file = Path.Combine(ctx.Home, WorkFolder, BusyFile);
        try
        {
            ctx.Require(file);
            Directory.CreateDirectory(Path.GetDirectoryName(file)!);
            return new FileStream(file, FileMode.OpenOrCreate, FileAccess.ReadWrite, FileShare.None);
        }
        // (ERROR_SHARING_VIOLATION, ERROR_LOCK_VIOLATION; EWOULDBLOCK from flock)
        catch (IOException e) when ((e.HResult & 0xFFFF) == 32 || (e.HResult & 0xFFFF) == 33 || !OperatingSystem.IsWindows() && (e.HResult & 0xFFFF) == 11) { return null; }
        catch (Exception e)
        {
            ctx.Log.Write("randomizer: " + file + " could not be made (" + e.Message + "): seeds are made without the lock");
            return Stream.Null;
        }
    }

    /// <summary>((Triforce, 12-05) Takes away the zip OOTRR 0.9's build writes beside a mod it builds (&lt;mod&gt;.zip, and its .zip.part
    /// while it is written).</summary>
    void TakeZip(string mod)
    {
        foreach (var f in new[] { mod + ".zip", mod + ".zip.part" })
            try { if (File.Exists(f)) File.Delete(f); }
            catch (Exception e) when (e is IOException || e is UnauthorizedAccessException) { ctx.Log.Write("randomizer: " + f + " could not be taken away: " + e.Message); }
    }

    /// <summary>The words OOTRR's own builds write in a seed's mod.json, by which its build knows a seed (it merges every other mod
    /// that is on into the seed it builds, but never another seed).</summary>
    public const string SeedDetails = "OOTRR randomizer seed";
    public const string OotrrModJson = "mod.json";

    /// <summary>((Triforce, 12-05) OOTRR 0.9's build merges the other mods that are on into the seed it builds, and leaves out the
    /// ones it knows as seeds: a mod.json that says so (its own builds write one). A seed made with an older OOTRR has none, and
    /// the seed that is on while the next one is built would be merged into it, mixing two seeds: each seed that is on and has
    /// no mod.json is given one, in OOTRR's words. The game does not read it.</summary>
    public void MarkSeeds(string game)
    {
        foreach (var s in Seeds(game).Where(x => x.Mod.On))
        {
            var file = Path.Combine(s.Mod.Path, OotrrModJson);
            if (File.Exists(file) || !ctx.Allowed(file)) continue;
            var version = s.Version.Length > 0 ? s.Version : "unknown";
            try
            {
                File.WriteAllText(file, new JsonObject
                {
                    ["id"] = "local/triforce-seed", ["name"] = s.Mod.Folder, ["version"] = version,
                    ["details"] = SeedDetails + " " + s.Seed + ", built with OOTRR " + version + " (marked by Triforce's launcher).",
                }.ToJsonString(new JsonSerializerOptions { WriteIndented = true }));
                ctx.Log.Write("randomizer: " + file + " written, so the next build does not merge this seed");
            }
            catch (Exception e) when (e is IOException || e is UnauthorizedAccessException) { ctx.Log.Write("randomizer: " + file + " not written: " + e.Message); }
        }
    }

    /// <summary>The mods that are on and carry some of a seed's files, and whether each wins them.</summary>
    public IReadOnlyList<(string Name, int Files, bool Wins)> Shared(string game, string rel)
    {
        var on = Manager.ListGame(game, true).Where(m => m.On).ToList();
        var mod = on.FirstOrDefault(m => m.Rel == rel);
        if (mod == null) return Array.Empty<(string, int, bool)>();
        // (Mods.Shared says whether the seed wins; here it is whether the other mod does)
        return Mods.Shared(mod, on, Mods.Conflicts(on)).Select(x => (x.Other.Info?.Name is { Length: > 0 } n ? n : x.Other.Name, x.Files, !x.Wins)).ToList();
    }

    /// <summary>Switches a seed on and every other seed off, the others first: a rename that fails leaves no two seeds on. Returns
    /// the seed's folder now.</summary>
    public string Use(string game, RandoSeed seed)
    {
        var mods = Mods.FolderOf(game);
        foreach (var other in Seeds(game).Where(x => x.Mod.On && x.Mod.Rel != seed.Mod.Rel)) Manager.SetOn(mods, other.Mod, false);
        // (switching the others off renames only their folders: this one is where it was)
        var now = Seeds(game).FirstOrDefault(x => x.Mod.Rel == seed.Mod.Rel) ?? seed;
        return now.Mod.On ? now.Mod.Path : Manager.SetOn(mods, now.Mod, true, OnName(now.Mod.Folder));
    }

    /// <summary>Switches every seed off: the game is the plain game again.</summary>
    public void Off(string game)
    {
        var mods = Mods.FolderOf(game);
        foreach (var s in Seeds(game).Where(x => x.Mod.On)) Manager.SetOn(mods, s.Mod, false);
    }

    /// <summary>Takes a seed out: its folder goes to mods\.removed, as the Mods page's Remove does.</summary>
    public void Remove(string game, RandoSeed seed) => Manager.Remove(Mods.FolderOf(game), seed.Mod);

    // ---------------- (NetPlay) a lobby's seed ----------------

    /// <summary>((NetPlay) What ApplyAsync leaves beside the game for its next start: "ok &lt;seed&gt;" or "failed &lt;why&gt;", one line
    /// (UTF-8, LF).</summary>
    public const string NetPlayResult = "netplay_seed_result.txt";
    /// <summary>The most a lobby's seed file may be (OOTRR 0.9's is 14 KB with the default settings).</summary>
    public const int MaxSeedFile = 128 << 10;
    /// <summary>How long ApplyAsync waits for the game that handed the seed over to close (it closes itself), and for a seed another
    /// launcher makes to be done.</summary>
    public TimeSpan GameWait { get; init; } = TimeSpan.FromSeconds(60);
    public TimeSpan BusyWait { get; init; } = TimeSpan.FromMinutes(5);

    /// <summary>A lobby's seed file as the game saved it: its bytes (built from as they are) and what it says.</summary>
    sealed record LobbySeed(byte[] Bytes, string Seed, string Settings, string Generator);

    void Note(string text) => ctx.Log.Write("randomizer: netplay seed " + text);

    /// <summary>((NetPlay) A randomizer lobby's seed on this PC. Only the seed file travels (its seed.ootrr; a built seed is 88 MB): the
    /// game saves it beside itself, hands it to the launcher and closes, and here it is built as Make builds a seed, with this PC's
    /// OOTRR and the player's own cosmetics (the page's kept choices), and switched on, every other seed off. In order: the file
    /// checked (Lobby); the game closed (it may still be closing: up to GameWait); one seed at a time (TryBusy); a seed whose
    /// ootrr\seed.ootrr is the same file, on or off, switched on as it is; else OOTRR installed when it is not (as the page's Get
    /// the randomizer) and the seed built, marked "netplay", with no preset and no spoiler. Whatever happens,
    /// &lt;game&gt;\netplay_seed_result.txt says so for the game's next start. Never throws: what went wrong is in the result.</summary>
    public async Task<RandoApplied> ApplyAsync(string game, string seedFile, Action<string>? progress, CancellationToken token)
    {
        Note("file " + seedFile + " for " + game);
        var result = Path.Combine(game, NetPlayResult);
        try { if (File.Exists(result) && ctx.Allowed(result)) File.Delete(result); }
        catch (Exception e) when (e is IOException || e is UnauthorizedAccessException) { Note("result " + result + " not taken away: " + e.Message); }
        LobbySeed? lobby = null;
        string? why = null;
        var runs = false;
        try
        {
            try
            {
                lobby = Lobby(seedFile);
                Note(lobby.Seed + ": " + lobby.Bytes.Length + " bytes, made by " + (lobby.Generator.Length > 0 ? lobby.Generator : "an OOTRR it does not name") + ", settings " + lobby.Settings);
            }
            catch (OotrrException e) { why = e.Message; Note("file refused: " + why); }
            // (waited for even when the file is refused: the game is started again only once it is gone)
            runs = !await GameClosedAsync(game, token).ConfigureAwait(false);
            if (runs) why ??= "Close the game first: it still ran " + Took(GameWait) + " after it handed the seed over.";
            if (why == null) await UseOrBuildAsync(game, lobby!, progress, token).ConfigureAwait(false);
        }
        catch (OperationCanceledException) { why = "Making the seed took too long, and it was stopped."; }
        catch (Exception e) when (e is OotrrException || e is ModsException || e is IOException || e is UnauthorizedAccessException || e is InvalidOperationException
                                  || e is HttpRequestException || e is NoRoomException || e is InvalidDataException || e is JsonException)
        {
            why = e.Message;
        }
        // (anything else too: with no window, the result file is all the game hears of it)
        catch (Exception e) { ctx.Log.Write("randomizer: netplay seed: " + e); why = e.Message; }
        var line = why == null ? "ok " + lobby!.Seed : "failed " + OneLine(why);
        WriteResult(result, line);
        return new RandoApplied(why == null, lobby?.Seed ?? "", why == null ? "" : OneLine(why), runs);
    }

    /// <summary>((NetPlay) A lobby's seed file read and checked: at most MaxSeedFile, JSON in OOTRR's seed format ("format":
    /// "ootrr-seed"), a seed text a seed may have and a settings string. OotrrException: why not, in one line.</summary>
    static LobbySeed Lobby(string file)
    {
        byte[] bytes;
        try
        {
            var info = new FileInfo(file);
            if (!info.Exists) throw new OotrrException("The lobby's seed file is not there: " + file);
            if (info.Length > MaxSeedFile) throw new OotrrException("The lobby's seed file is " + ((info.Length + 1023) >> 10) + " KB, more than a seed file can be (" + (MaxSeedFile >> 10) + " KB).");
            bytes = File.ReadAllBytes(file);
        }
        catch (Exception e) when (e is IOException || e is UnauthorizedAccessException || e is ArgumentException || e is NotSupportedException)
        {
            throw new OotrrException("The lobby's seed file could not be read: " + e.Message);
        }
        if (bytes.Length > MaxSeedFile) throw new OotrrException("The lobby's seed file is more than a seed file can be (" + (MaxSeedFile >> 10) + " KB).");
        const string notJson = "The lobby's seed file is not a seed: it does not read as JSON.";
        try
        {
            // (a BOM in front is taken; the bytes are built from as they are)
            var bom = bytes.Length >= 3 && bytes[0] == 0xEF && bytes[1] == 0xBB && bytes[2] == 0xBF ? 3 : 0;
            using var doc = JsonDocument.Parse(bytes.AsMemory(bom));
            var r = doc.RootElement;
            if (r.ValueKind != JsonValueKind.Object) throw new OotrrException(notJson);
            string? S(string k) => r.TryGetProperty(k, out var v) && v.ValueKind == JsonValueKind.String ? v.GetString() : null;
            var format = S("format");
            if (format != "ootrr-seed")
                throw new OotrrException("The lobby's seed file is not an OOTRR seed: " + (format == null ? "it names no format." : "its format is \"" + OneLine(format.Length <= 40 ? format : format.Substring(0, 40)) + "\", not ootrr-seed."));
            var seed = S("seed") ?? "";
            if (seed.Trim().Length == 0) throw new OotrrException("The lobby's seed file names no seed.");
            if (seed.Length > MaxSeed || seed.Any(char.IsControl)) throw new OotrrException("The lobby's seed text is not one a seed can have (" + MaxSeed + " letters at most, no line breaks).");
            var settings = S("settings") ?? throw new OotrrException("The lobby's seed file has no settings string.");
            return new LobbySeed(bytes, seed, settings, S("generator") ?? "");
        }
        catch (Exception e) when (e is JsonException || e is InvalidOperationException || e is ArgumentException) { throw new OotrrException(notJson); }
    }

    /// <summary>((NetPlay) Waits up to GameWait for the game of a folder to end: false when it still runs.</summary>
    async Task<bool> GameClosedAsync(string game, CancellationToken token)
    {
        if (!Manager.GameRuns(game)) return true;
        Note("waits for the game to close");
        var since = DateTime.UtcNow;
        while (Manager.GameRuns(game))
        {
            if (DateTime.UtcNow - since >= GameWait) { Note("waited " + Took(GameWait) + ": the game still runs"); return false; }
            await Task.Delay(250, token).ConfigureAwait(false);
        }
        Note("the game closed after " + (int)(DateTime.UtcNow - since).TotalSeconds + " s");
        return true;
    }

    /// <summary>((NetPlay) The lobby's seed on, under the lock: the same seed found here, or built.</summary>
    async Task UseOrBuildAsync(string game, LobbySeed lobby, Action<string>? progress, CancellationToken token)
    {
        var busy = TryBusy();
        if (busy == null)
        {
            Note(lobby.Seed + ": waits for the seed another launcher is making");
            for (var since = DateTime.UtcNow; (busy = TryBusy()) == null;)
            {
                if (DateTime.UtcNow - since >= BusyWait)
                    throw new OotrrException("Another seed was being made on this PC (the Randomizer page), and it was not done after " + Took(BusyWait) + ".");
                await Task.Delay(500, token).ConfigureAwait(false);
            }
        }
        using (busy)
        {
            // (made here before, for this lobby or another, on or off: the same file is the same seed, switched on as it is)
            var same = Seeds(game).OrderByDescending(x => x.Mod.On).FirstOrDefault(x => SameFile(x.SeedFile, lobby.Bytes));
            if (same != null)
            {
                Note(lobby.Seed + ": the same seed is here already, switched on without a build: " + Use(game, same));
                return;
            }
            if (!Tool.Have)
            {
                // (a game folder OOTRR cannot build in is said before a download for nothing)
                NeedRomfs(game);
                Note(lobby.Seed + ": OOTRR " + Tool.Version + " is not installed: downloading " + Tool.File.Name);
                try
                {
                    using var http = Downloader.CreateHttp();
                    await Tool.InstallAsync(http, null, token).ConfigureAwait(false);
                }
                catch (Exception e) when (e is HttpRequestException || e is IOException || e is UnauthorizedAccessException || e is InvalidDataException || e is NoRoomException
                                          || e is InvalidOperationException || e is TaskCanceledException && !token.IsCancellationRequested)
                {
                    throw new OotrrException("The randomizer (OOTRR " + Tool.Version + ") could not be installed: " + e.Message);
                }
                new OotrrUpdates(ctx).Tidy(Tool.Version);
            }
            var cos = LoadChoices().Cosmetics;
            // (a seed from another OOTRR version may still build: tried, and said when it does not)
            var from = GeneratorVersion(lobby.Generator);
            var other = from != null && Ootrr.CompareVersions(from, Tool.Version) != 0;
            Note(lobby.Seed + ": built with OOTRR " + Tool.Version + (other ? " (the lobby's seed is from OOTRR " + from + ")" : "") + ", music " + cos.Music +
                 ", sounds " + cos.Sfx + ", colors " + cos.Colors + (cos.Title ? "" : ", no title logo"));
            RandoMade made;
            try { made = await BuildAsync(game, lobby.Seed, cos, "", true, (_, file) => File.WriteAllBytesAsync(file, lobby.Bytes, token), progress, token).ConfigureAwait(false); }
            catch (OotrrException e) when (other && e.Exit != null)
            {
                throw new OotrrException(e.Message.TrimEnd() + " (The lobby's seed is from OOTRR " + from + "; this PC has OOTRR " + Tool.Version + ".)", e.Exit);
            }
            foreach (var (name, files, wins) in made.Shared)
                Note(lobby.Seed + ": " + name + " is on and carries " + files + " of its files" + (wins ? ", and the game takes that mod's" : ""));
        }
    }

    /// <summary>The version in a seed file's generator ("ootrr-core 0.9.0"), or null.</summary>
    static string? GeneratorVersion(string generator)
    {
        var last = generator.Split(' ', StringSplitOptions.RemoveEmptyEntries).LastOrDefault();
        return Ootrr.ParseVersion(last) != null ? last!.TrimStart('v') : null;
    }

    static bool SameFile(string path, byte[] bytes)
    {
        try { return new FileInfo(path) is { Exists: true } f && f.Length == bytes.Length && File.ReadAllBytes(path).AsSpan().SequenceEqual(bytes); }
        catch (Exception e) when (e is IOException || e is UnauthorizedAccessException) { return false; }
    }

    static string Took(TimeSpan t) => t.TotalSeconds >= 120 ? (int)t.TotalMinutes + " minutes" : (int)t.TotalSeconds + " s";

    /// <summary>A reason as the result's one line: line breaks and other control characters as spaces, 500 letters at most.</summary>
    static string OneLine(string text)
    {
        var t = string.Join(" ", new string(text.Select(c => char.IsControl(c) || c == '\u2028' || c == '\u2029' ? ' ' : c).ToArray()).Split(' ', StringSplitOptions.RemoveEmptyEntries));
        if (t.Length == 0) return "The seed could not be made.";
        return t.Length <= 500 ? t : t.Substring(0, 500).TrimEnd();
    }

    /// <summary>The result line for the game: UTF-8 without a BOM, LF, written whole (a .new file moved over it).</summary>
    void WriteResult(string file, string line)
    {
        try
        {
            ctx.Require(file);
            var part = file + ".new";
            File.WriteAllText(part, line + "\n", new System.Text.UTF8Encoding(false));
            File.Move(part, file, true);
            Note("result in " + file + ": " + line);
        }
        catch (Exception e) when (e is IOException || e is UnauthorizedAccessException || e is InvalidOperationException || e is ArgumentException || e is NotSupportedException)
        {
            Note("result not written in " + file + " (" + e.Message + "): " + line);
        }
    }
}
