// ((Triforce, 12-05) The Randomizer page's Update button: OOTRR's newest release on GitHub, taken in place of the one in use, so
// every player can move to a new OOTRR without waiting for a Triforce release (Ootrr.cs keeps the built-in one as the fallback).
//   the check    api.github.com/repos/ootrando/ootrr/releases/latest (TRIFORCE_OOTRR_RELEASE_API over it: a test's own
//                server): the newest release that is no pre-release. When the page opens, at most once a day (and an hour after a
//                check that failed); and when the player asks. randomizer\ootrr-latest.json keeps the answer.
//   the update   the release's SHA256SUMS.txt; this system's file by its name (...-windows-x64-portable.zip, else
//                ...-windows-x64.zip; ...-linux-x86_64.tar.gz) at the size GitHub lists and the SHA-256 the sums give (and GitHub's
//                own digest, when it gives one, must say the same); downloaded and unpacked as Ootrr.InstallAsync does the
//                built-in one, into its own version's folder (a stopped download goes on from its .part). Then it is tried: its
//                settings-dump must be a schema this launcher reads, and it must make a throwaway seed with its own defaults. A
//                release that fails is taken away again and the one in use stays. Only then is it kept (SettingNames.Ootrr).
// Seeds made before keep the version they were made with (their triforce_rando.json says it): they are files, OOTRR is not run
// to play them.
using System.Net;
using System.Text.Json;
using System.Text.Json.Nodes;
using System.Text.RegularExpressions;

namespace Triforce.Logic;

/// <summary>A file of a release as GitHub lists it: its name, size and, when GitHub gives one, its SHA-256.</summary>
public sealed record OotrrAsset(string Name, long Size, string? Sha256);

/// <summary>A release of OOTRR as GitHub lists it: its version (the tag without its v), tag, whether it is a pre-release (or a
/// draft), and its files.</summary>
public sealed record OotrrRelease(string Version, string Tag, bool Prerelease, IReadOnlyList<OotrrAsset> Assets);

/// <summary>What the last check found (Latest: null when none was made or read) and when.</summary>
public sealed record OotrrCheck(OotrrRelease? Latest, DateTime? Checked, DateTime? Tried);

public sealed class OotrrUpdates
{
    public const string LatestApi = "https://api.github.com/repos/ootrando/ootrr/releases/latest";
    public const string SumsName = "SHA256SUMS.txt";
    /// <summary>How often the page asks GitHub by itself; and how long after a check that failed.</summary>
    public static readonly TimeSpan Every = TimeSpan.FromDays(1), Retry = TimeSpan.FromHours(1);

    readonly TriforceContext ctx;
    readonly Downloader downloader;
    public OotrrUpdates(TriforceContext ctx, Downloader? downloader = null)
    {
        this.ctx = ctx;
        this.downloader = downloader ?? new Downloader(ctx);
    }

    string? Env(string name) => ctx.Env(name) is { Length: > 0 } v ? v.Trim() : null;
    /// <summary>Where the newest release is asked for: TRIFORCE_OOTRR_RELEASE_API (a test's own answer), else GitHub's.</summary>
    public string ApiUrl => Env("TRIFORCE_OOTRR_RELEASE_API") ?? LatestApi;
    /// <summary>A release's SHA256SUMS.txt: beside its files (TRIFORCE_OOTRR_URL, as Ootrr.Url).</summary>
    public string SumsUrl(OotrrRelease r) => (Env("TRIFORCE_OOTRR_URL") is { } u ? u.TrimEnd('/') : Ootrr.Repo + "/releases/download/" + r.Tag) + "/" + SumsName;
    string CacheFile => Path.Combine(ctx.Home, Randomizer.WorkFolder, "ootrr-latest.json");

    // ---------------- GitHub's answers, read ----------------

    static string? Str(JsonNode? n, string key) => n?[key] is JsonValue v && v.TryGetValue<string>(out var s) ? s : null;
    static bool Flag(JsonNode? n, string key) => n?[key] is JsonValue v && v.TryGetValue<bool>(out var b) && b;
    static readonly Regex Hex = new("^[0-9a-f]{64}$", RegexOptions.CultureInvariant);

    /// <summary>A release from GitHub's answer (releases/latest: one release); null when it holds none, or its tag is no version
    /// (only plain numbers with dots are compared: Ootrr.ParseVersion).</summary>
    public static OotrrRelease? ParseRelease(string json)
    {
        JsonNode? root;
        try { root = JsonNode.Parse(json); } catch (JsonException) { return null; }
        if (root is JsonArray list) root = list.FirstOrDefault();
        if (root is not JsonObject o) return null;
        var tag = Str(o, "tag_name") ?? Str(o, "tag");
        if (Ootrr.ParseVersion(tag) == null) return null;
        var assets = new List<OotrrAsset>();
        foreach (var a in (o["assets"] as JsonArray ?? new JsonArray()).Take(200))
        {
            var name = Str(a, "name");
            if (name == null || !OotrrPin.GoodName(name)) continue;
            var size = a?["size"] is JsonValue sv && sv.TryGetValue<long>(out var n) ? n : 0;
            // (GitHub's own digest, "sha256:<hex>", on assets uploaded since mid 2025)
            var digest = Str(a, "digest") ?? Str(a, "sha256");
            if (digest != null && digest.StartsWith("sha256:", StringComparison.OrdinalIgnoreCase)) digest = digest.Substring(7);
            digest = digest?.Trim().ToLowerInvariant();
            assets.Add(new OotrrAsset(name, size, digest != null && Hex.IsMatch(digest) ? digest : null));
        }
        return new OotrrRelease(tag!.Trim().TrimStart('v'), tag.Trim(), Flag(o, "prerelease") || Flag(o, "draft"), assets);
    }

    static readonly Regex SumLine = new(@"^([0-9A-Fa-f]{64})\s+\*?(.+)$", RegexOptions.CultureInvariant);

    /// <summary>A SHA256SUMS.txt ("&lt;sha256&gt;  &lt;file&gt;" lines, as sha256sum writes them): file -> SHA-256 in lower case. A file
    /// listed twice with two sums is left out: which one is meant cannot be known.</summary>
    public static Dictionary<string, string> ParseSums(string text)
    {
        var o = new Dictionary<string, string>(StringComparer.Ordinal);
        var twice = new HashSet<string>(StringComparer.Ordinal);
        foreach (var raw in text.Split('\n'))
        {
            var line = raw.Trim();
            if (line.Length == 0 || line.StartsWith('#')) continue;
            var m = SumLine.Match(line);
            if (!m.Success) continue;
            var name = m.Groups[2].Value.Trim();
            if (name.StartsWith("./", StringComparison.Ordinal)) name = name.Substring(2);
            var sum = m.Groups[1].Value.ToLowerInvariant();
            if (o.TryGetValue(name, out var had) && had != sum) twice.Add(name);
            o[name] = sum;
        }
        foreach (var t in twice) o.Remove(t);
        return o;
    }

    /// <summary>This system's file of a release, by its name: Windows ...-windows-x64-portable.zip, else ...-windows-x64.zip (the
    /// program is the same, unpacked as Ootrr.cs unpacks it); Linux ...-linux-x86_64.tar.gz. Null when there is none, or two
    /// that fit.</summary>
    public static OotrrAsset? Pick(IEnumerable<OotrrAsset> assets, bool windows)
    {
        var list = assets.ToList();
        foreach (var end in windows ? new[] { "-windows-x64-portable.zip", "-windows-x64.zip" } : new[] { "-linux-x86_64.tar.gz" })
        {
            var hits = list.Where(a => a.Name.EndsWith(end, StringComparison.OrdinalIgnoreCase) && OotrrPin.GoodName(a.Name)).ToList();
            if (hits.Count == 1) return hits[0];
            if (hits.Count > 1) return null;
        }
        return null;
    }

    /// <summary>The release to offer: the newest one when it is no pre-release and newer than the version in use; else null.</summary>
    public static OotrrRelease? Newer(OotrrRelease? latest, string inUse) =>
        latest is { Prerelease: false } r && Ootrr.CompareVersions(r.Version, inUse) > 0 ? r : null;

    // ---------------- the check ----------------

    /// <summary>The last check, as kept (nothing kept: all null).</summary>
    public OotrrCheck Cached()
    {
        try
        {
            if (!File.Exists(CacheFile) || JsonNode.Parse(File.ReadAllText(CacheFile)) is not JsonObject o) return new OotrrCheck(null, null, null);
            DateTime? When(string k) => DateTime.TryParse(Str(o, k), null, System.Globalization.DateTimeStyles.RoundtripKind, out var d) ? d.ToUniversalTime() : null;
            return new OotrrCheck(o["release"] is JsonObject r ? ParseRelease(r.ToJsonString()) : null, When("checked"), When("tried"));
        }
        catch (Exception e) when (e is IOException || e is JsonException || e is UnauthorizedAccessException || e is InvalidOperationException) { return new OotrrCheck(null, null, null); }
    }

    void Keep(OotrrCheck c)
    {
        if (ctx.NoWrites || !ctx.Allowed(CacheFile)) return;
        var o = new JsonObject { ["checked"] = c.Checked?.ToString("o"), ["tried"] = c.Tried?.ToString("o") };
        if (c.Latest is { } r)
            o["release"] = new JsonObject
            {
                ["tag_name"] = r.Tag, ["prerelease"] = r.Prerelease,
                ["assets"] = new JsonArray(r.Assets.Select(a => (JsonNode?)new JsonObject { ["name"] = a.Name, ["size"] = a.Size, ["digest"] = a.Sha256 is { } h ? "sha256:" + h : null }).ToArray()),
            };
        try
        {
            Directory.CreateDirectory(Path.GetDirectoryName(CacheFile)!);
            var tmp = CacheFile + ".new";
            File.WriteAllText(tmp, o.ToJsonString());
            File.Move(tmp, CacheFile, true);
        }
        catch (Exception e) when (e is IOException || e is UnauthorizedAccessException) { ctx.Log.Write("randomizer: update check not kept: " + e.Message); }
    }

    /// <summary>Should the page ask GitHub by itself now? Not when it did within a day, nor within an hour of a check that failed.</summary>
    public bool Due(DateTime nowUtc)
    {
        var c = Cached();
        return (c.Checked is not { } d || nowUtc - d >= Every || d > nowUtc) && (c.Tried is not { } t || nowUtc - t >= Retry || t > nowUtc);
    }

    /// <summary>Asks GitHub for OOTRR's newest release and keeps the answer. Returns it (a pre-release too: Newer leaves it out).
    /// Throws OotrrException in plain words when GitHub could not be asked or its answer read.</summary>
    public async Task<OotrrRelease> CheckAsync(HttpClient http, CancellationToken token)
    {
        var before = Cached();
        var now = DateTime.UtcNow;
        Keep(before with { Tried = now });
        var json = await TextAsync(http, ApiUrl, 1 << 20, "OOTRR's newest release", token).ConfigureAwait(false);
        var r = ParseRelease(json) ?? throw new OotrrException("GitHub's answer about OOTRR's newest release could not be read.");
        Keep(new OotrrCheck(r, now, now));
        ctx.Log.Write("randomizer: OOTRR's newest release is " + r.Tag + (r.Prerelease ? " (a pre-release)" : ""));
        return r;
    }

    /// <summary>A text answer from GitHub (or a test's server), whole, in plain words when it does not come.</summary>
    async Task<string> TextAsync(HttpClient http, string url, int max, string what, CancellationToken token)
    {
        if (!url.StartsWith("https://", StringComparison.OrdinalIgnoreCase) && !(ctx.TestRoot != null && url.StartsWith("http://127.0.0.1", StringComparison.Ordinal)))
            throw new OotrrException("Not asked: " + what + " is offered over an address that is not https (" + url + ").");
        using var ask = new CancellationTokenSource(TimeSpan.FromSeconds(20));
        using var both = CancellationTokenSource.CreateLinkedTokenSource(token, ask.Token);
        try
        {
            using var request = new HttpRequestMessage(HttpMethod.Get, url);
            request.Headers.Accept.ParseAdd("application/vnd.github+json");
            using var response = await http.SendAsync(request, both.Token).ConfigureAwait(false);
            if (!response.IsSuccessStatusCode) throw new OotrrException(Refused(response, what));
            return await Downloader.TextAsync(response.Content, max, both.Token).ConfigureAwait(false);
        }
        catch (OperationCanceledException) when (!token.IsCancellationRequested)
        {
            throw new OotrrException("GitHub did not answer within 20 seconds about " + what + ". Try again later.");
        }
        catch (HttpRequestException e)
        {
            throw new OotrrException("Triforce could not reach GitHub to ask for " + what + ": are you online? (" + e.Message + ")");
        }
        catch (IOException e)
        {
            throw new OotrrException("GitHub's answer about " + what + " was cut off or too long (" + e.Message + "). Try again later.");
        }
    }

    /// <summary>Why GitHub said no, in plain words: its limit of questions an hour (a 403 or 429 that says so), nothing there, or
    /// another answer.</summary>
    static string Refused(HttpResponseMessage response, string what)
    {
        var code = (int)response.StatusCode;
        string? Header(string name) => response.Headers.TryGetValues(name, out var v) ? v.FirstOrDefault() : null;
        if (response.StatusCode == HttpStatusCode.TooManyRequests || response.StatusCode == HttpStatusCode.Forbidden && (Header("X-RateLimit-Remaining") == "0" || Header("Retry-After") != null))
        {
            var when = long.TryParse(Header("X-RateLimit-Reset"), out var reset) && reset > 0
                ? " Try again after " + DateTimeOffset.FromUnixTimeSeconds(reset).ToLocalTime().ToString("HH:mm", System.Globalization.CultureInfo.InvariantCulture) + "."
                : " Try again in an hour.";
            return "GitHub turned the question away: it answers only so many from one connection each hour (its rate limit), and this one has had them." + when;
        }
        if (response.StatusCode == HttpStatusCode.NotFound) return "GitHub has no " + what + " (it answered 404: not found).";
        return "GitHub answered " + code + " " + response.ReasonPhrase + " when asked for " + what + ". Try again later.";
    }

    // ---------------- the update ----------------

    /// <summary>Downloads, checks, unpacks and tries a release, and keeps it as the one in use. step: what it does now, for the
    /// page; progress: the download. Throws OotrrException in plain words (the version in use is then unchanged); a stopped
    /// download (OperationCanceledException) leaves its .part to go on from next time.</summary>
    public async Task<OotrrPin> UpdateAsync(HttpClient http, OotrrRelease r, Action<DownloadProgress>? progress, Action<string>? step, CancellationToken token)
    {
        var now = Ootrr.InUse(ctx);
        if (r.Prerelease) throw new OotrrException("OOTRR " + r.Version + " is a pre-release: the launcher only takes OOTRR's releases.");
        if (Ootrr.CompareVersions(r.Version, now.Version) <= 0) throw new OotrrException("OOTRR " + now.Version + " is in use already, and " + r.Version + " is not newer.");
        if (!OotrrPin.GoodTag(r.Tag, r.Version)) throw new OotrrException("OOTRR's release tag " + r.Tag + " is not its version " + r.Version + ".");
        var system = ctx.IsWindows ? "Windows (a file ending in -windows-x64-portable.zip)" : "Linux (a file ending in -linux-x86_64.tar.gz)";
        var asset = Pick(r.Assets, ctx.IsWindows) ?? throw new OotrrException("OOTRR " + r.Version + " has no download for " + system + ".");
        if (asset.Size <= 0 || asset.Size > OotrrPin.Most) throw new OotrrException("GitHub lists " + asset.Name + " at " + asset.Size + " bytes, which cannot be OOTRR's program.");
        step?.Invoke("Reading its checksums");
        var sums = ParseSums(await TextAsync(http, SumsUrl(r), 64 << 10, "OOTRR " + r.Version + "'s " + SumsName, token).ConfigureAwait(false));
        if (!sums.TryGetValue(asset.Name, out var sha)) throw new OotrrException("OOTRR " + r.Version + "'s " + SumsName + " lists no checksum for " + asset.Name + ", so the download could not be checked.");
        if (asset.Sha256 != null && asset.Sha256 != sha) throw new OotrrException("GitHub and OOTRR " + r.Version + "'s " + SumsName + " give " + asset.Name + " two different checksums.");
        var pin = new OotrrPin(r.Version, r.Tag, new OotrrFile(asset.Name, asset.Size, sha));
        var tool = new Ootrr(ctx, downloader, pin.File, pin.Version, pin.Tag);
        step?.Invoke("Downloading");
        await tool.InstallAsync(http, progress, token).ConfigureAwait(false);
        step?.Invoke("Trying it");
        string? why;
        // (stopped, or anything else gone wrong while it is tried: it goes, as one that failed)
        try { why = await TryAsync(tool, token).ConfigureAwait(false); }
        catch { Take(tool); throw; }
        if (why != null)
        {
            Take(tool);
            throw new OotrrException(why + " It was taken away again.");
        }
        Ootrr.Remember(ctx, pin);
        ctx.Log.Write("randomizer: OOTRR " + pin.Version + " is in use from now on (it was " + now.Version + ")");
        Tidy(pin.Version);
        return pin;
    }

    /// <summary>What is wrong with a release just unpacked, or null: its settings must read (a schema_version this launcher reads,
    /// settings strings that start with OOTRR), and it must make a seed with its own defaults.</summary>
    async Task<string?> TryAsync(Ootrr tool, CancellationToken token)
    {
        // (its own check folder: the page's own check may run meanwhile)
        var rando = new Randomizer(ctx, tool) { CheckName = "check-update" };
        RandoSchema s;
        try { s = await rando.SchemaAsync(token).ConfigureAwait(false); }
        catch (FormatException e) { return "OOTRR " + tool.Version + "'s settings could not be read by this launcher (" + e.Message + ")."; }
        catch (OotrrException e) { return "OOTRR " + tool.Version + " did not answer as the launcher asks it to (" + e.Message + ")."; }
        if (s.Version != RandoSchema.Readable)
            return "OOTRR " + tool.Version + " describes its settings in a way this launcher cannot read yet (its settings schema is " + s.Version +
                   "; this launcher reads " + RandoSchema.Readable + "): a Triforce update will bring it.";
        if (!s.StringPrefix.StartsWith("OOTRR", StringComparison.Ordinal))
            return "OOTRR " + tool.Version + "'s settings strings start with \"" + s.StringPrefix + "\", which this launcher does not know.";
        try
        {
            if (await rando.CheckAsync(s, s.Defaults(), token).ConfigureAwait(false) is { } says)
                return "OOTRR " + tool.Version + " could not make a seed with its own default settings (" + says + ").";
        }
        catch (OotrrException e) { return "OOTRR " + tool.Version + " could not be run (" + e.Message + ")."; }
        return null;
    }

    void Take(Ootrr tool)
    {
        try { tool.Remove(); } catch (Exception e) { ctx.Log.Write("randomizer: OOTRR " + tool.Version + "'s folder could not be taken away: " + e.Message); }
    }

    /// <summary>Goes back to the built-in release: the kept one is forgotten (its folder goes).</summary>
    public void UseBuiltin()
    {
        Ootrr.Remember(ctx, null);
        ctx.Log.Write("randomizer: the built-in OOTRR " + Ootrr.Builtin + " is in use again");
        Tidy(Ootrr.Builtin);
    }

    /// <summary>Takes away the folders of OOTRR versions no longer used (not the built-in one, not keep) and what an unpack that
    /// was stopped left (*.new). A folder whose program still runs stays, for the next time.</summary>
    public void Tidy(string keep)
    {
        var root = Path.Combine(ctx.Home, Randomizer.WorkFolder, "ootrr");
        if (!ctx.Allowed(root) || !Directory.Exists(root)) return;
        foreach (var d in Directory.GetDirectories(root))
        {
            var name = Path.GetFileName(d);
            var stale = name.EndsWith(".new", StringComparison.Ordinal) || Ootrr.ParseVersion(name) != null && name != Ootrr.Builtin && name != keep;
            if (!stale) continue;
            try { Directory.Delete(d, true); ctx.Log.Write("randomizer: " + d + " taken away"); }
            catch (Exception e) when (e is IOException || e is UnauthorizedAccessException) { ctx.Log.Write("randomizer: " + d + " stays for now: " + e.Message); }
        }
    }
}
