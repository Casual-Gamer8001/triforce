// (Triforce) OOTRR, the Ocarina of Time Remake Randomizer (github.com/ootrando/ootrr, GPL-3.0 as Triforce is), as the launcher's
// Randomizer page uses it: one release of its command-line program, downloaded on first use and checked against the SHA-256 this
// file names, then run for its settings (settings-dump), a seed (generate) and the seed's files (build, NX2navi's layout:
// <game>\mods\<name>\romfs, which host/mods.c reads). Nothing of OOTRR is in Triforce's source or its release.
//
//   randomizer\ootrr\<version>\ootrr(.exe)   the program, with its LICENSE, NOTICE and README, and portable.txt (OOTRR keeps its
//                                            caches in a data folder beside itself, not in the user's profile). Not in tools:
//                                            an update of the tools replaces that folder whole (11-26)
//   downloads\ootrr\<release file>      the release file while it downloads (Downloader: a stopped download goes on from its .part)
//
// A file whose hash is not the pinned one is deleted and never unpacked; only the program's own few files are taken out of it,
// flat into the folder, so nothing in the archive can reach outside it. Another OOTRR release is another pin here.
// ((Triforce, 12-05) The pin here is the built-in one: what a fresh install uses. The Randomizer page's Update button
// (OotrrUpdate.cs) takes a newer release from GitHub, checked against its own SHA256SUMS.txt, and the launcher's settings keep it
// (SettingNames.Ootrr: version, tag, file, size, SHA-256): that one is used from then on, as long as it is newer than the
// built-in one. Each version has its own folder, so a seed's work never runs on a program half replaced.)
using System.Diagnostics;
using System.Formats.Tar;
using System.IO.Compression;
using System.Security.Cryptography;
using System.Text;
using System.Text.RegularExpressions;

namespace Triforce.Logic;

/// <summary>One file of an OOTRR release for one system: its name, size and SHA-256 (from the release's SHA256SUMS.txt, which
/// GitHub's build attestation ties to the tagged source).</summary>
public sealed record OotrrFile(string Name, long Size, string Sha256);

/// <summary>((Triforce, 12-05) A release of OOTRR the launcher runs: its version (0.9.0), its tag on GitHub (v0.9.0) and its file
/// for this system. Kept in the launcher's settings as one line, "version|tag|file|size|sha256".</summary>
public sealed record OotrrPin(string Version, string Tag, OotrrFile File)
{
    static readonly Regex Name = new(@"^[A-Za-z0-9][A-Za-z0-9._-]{0,119}$", RegexOptions.CultureInvariant);
    static readonly Regex Sha = new("^[0-9a-f]{64}$", RegexOptions.CultureInvariant);
    /// <summary>The most a release file may be (OOTRR's are about 6 MB).</summary>
    public const long Most = 256L << 20;

    public string ToSetting() => string.Join("|", Version, Tag, File.Name, File.Size.ToString(System.Globalization.CultureInfo.InvariantCulture), File.Sha256);

    /// <summary>A kept line read back: null for anything that is not one (a hand-edited value, a cut-off one).</summary>
    public static OotrrPin? Parse(string? line)
    {
        var p = (line ?? "").Split('|');
        if (p.Length != 5 || Ootrr.ParseVersion(p[0]) == null || !GoodTag(p[1], p[0]) || !GoodName(p[2]) || !Sha.IsMatch(p[4])) return null;
        if (!long.TryParse(p[3], System.Globalization.NumberStyles.None, System.Globalization.CultureInfo.InvariantCulture, out var size) || size <= 0 || size > Most) return null;
        return new OotrrPin(p[0], p[1], new OotrrFile(p[2], size, p[4]));
    }

    /// <summary>A file name as a release may carry it: letters, digits, . _ -, and never "..": it becomes a file in the downloads folder.</summary>
    public static bool GoodName(string? name) => name != null && Name.IsMatch(name) && !name.Contains("..", StringComparison.Ordinal);
    /// <summary>A tag that is this version, with or without its v.</summary>
    public static bool GoodTag(string? tag, string version) => tag == version || tag == "v" + version;
}

/// <summary>What OOTRR said when it did not do what it was asked: a whole sentence for the page.</summary>
public sealed class OotrrException : Exception
{
    /// <summary>The code the program ended with, when it ran and refused; null when it never ran (not installed, not started) or
    /// the launcher itself says no.</summary>
    public int? Exit { get; }
    public OotrrException(string message, int? exit = null) : base(message) { Exit = exit; }
}

/// <summary>A run of the program: its exit code and everything it printed.</summary>
public sealed record OotrrRun(int Exit, string Out, string Err);

public sealed class Ootrr
{
    /// <summary>The built-in release: what a fresh install uses, and what the launcher goes back to. To move to another: its
    /// version, and each file's size (GitHub's asset list) and SHA-256 (its SHA256SUMS.txt; check them with
    /// `gh attestation verify &lt;file&gt; --repo ootrando/ootrr`). ((Triforce, 12-05) 0.9.0, from 0.8.2: its settings-dump has the
    /// same schema (1) and string prefix (OOTRR1-); generate and build take what they took. Its build also merges the other mods
    /// that are on into the seed, leaving out the seeds it knows (Randomizer.MarkSeeds), and writes a zip of the mod beside it,
    /// which the launcher takes away.)</summary>
    public const string Builtin = "0.9.0";
    public const string Repo = "https://github.com/ootrando/ootrr";
    public static readonly OotrrFile Windows = new("OOTRR-0.9.0-windows-x64-portable.zip", 6407550, "3bbf4adaf8c746592e28acfd32f15448830ead923f1e1a9c2a087e2face46f1d");
    public static readonly OotrrFile Linux = new("OOTRR-0.9.0-linux-x86_64.tar.gz", 6268430, "cf19121c0fd55cf538c5e24b3170ec1d91a413dcf33925c67a46dcbf1d41e8e7");
    public static OotrrPin BuiltinPin(bool windows) => new(Builtin, "v" + Builtin, windows ? Windows : Linux);

    /// <summary>The files the launcher takes out of a release (the program by its name on each system; the others as they are).</summary>
    static readonly string[] Keep = { "LICENSE", "NOTICE", "README.md", "portable.txt" };
    const string Stamp = ".triforce-ootrr";

    readonly TriforceContext ctx;
    readonly Downloader downloader;
    /// <summary>file: the release file to fetch in place of the one in use for this system (a test's own, or an update's), with
    /// its version (the built-in one when not named) and tag (v and the version when not named). Without a file: the release in
    /// use (InUse).</summary>
    public Ootrr(TriforceContext ctx, Downloader? downloader = null, OotrrFile? file = null, string? version = null, string? tag = null)
    {
        this.ctx = ctx;
        this.downloader = downloader ?? new Downloader(ctx);
        var pin = file != null ? new OotrrPin(version ?? Builtin, tag ?? "v" + (version ?? Builtin), file) : InUse(ctx);
        File = pin.File;
        Version = pin.Version;
        Tag = pin.Tag;
    }

    public OotrrFile File { get; }
    /// <summary>The version this program is (0.9.0): what a seed's marker and the page say.</summary>
    public string Version { get; }
    public string Tag { get; }
    public OotrrPin Pin => new(Version, Tag, File);
    public bool IsBuiltin => Version == Builtin;
    public string ExeName => ctx.IsWindows ? "ootrr.exe" : "ootrr";
    public string Folder => FolderOf(ctx, Version);
    public static string FolderOf(TriforceContext ctx, string version) => Path.Combine(ctx.Home, Randomizer.WorkFolder, "ootrr", version);
    /// <summary>Where the release file comes from: TRIFORCE_OOTRR_URL over GitHub's release page (a test's own server).</summary>
    public string Url => (Env("TRIFORCE_OOTRR_URL") is { } u ? u.TrimEnd('/') : Repo + "/releases/download/" + Tag) + "/" + File.Name;

    string? Env(string name) => ctx.Env(name) is { Length: > 0 } v ? v.Trim() : null;

    // ---------------- which release ----------------

    /// <summary>((Triforce, 12-05) The release kept by the Update button (the launcher's settings), when it reads as one; null when
    /// none is kept.</summary>
    public static OotrrPin? Remembered(TriforceContext ctx) => OotrrPin.Parse(ctx.Settings.Get(SettingNames.Ootrr));

    /// <summary>The release the launcher runs: the one the Update button kept when it is newer than the built-in one (a Triforce
    /// update that brings a newer one wins over an older one kept), else the built-in one.</summary>
    public static OotrrPin InUse(TriforceContext ctx) =>
        Remembered(ctx) is { } r && CompareVersions(r.Version, Builtin) > 0 ? r : BuiltinPin(ctx.IsWindows);

    /// <summary>Keeps a release as the one to run from now on (null: the built-in one again).</summary>
    public static void Remember(TriforceContext ctx, OotrrPin? pin) => ctx.Settings.Set(SettingNames.Ootrr, pin?.ToSetting() ?? "");

    static readonly Regex VersionText = new(@"^v?(\d{1,6})(\.\d{1,6}){0,3}$", RegexOptions.CultureInvariant);

    /// <summary>A version's numbers (0.10.0: 0, 10, 0; a v in front is taken), or null for one that is not plain numbers with dots
    /// (0.9.0-rc1, nightly-123: never an update).</summary>
    public static int[]? ParseVersion(string? text)
    {
        text = (text ?? "").Trim();
        if (!VersionText.IsMatch(text)) return null;
        return text.TrimStart('v').Split('.').Select(p => int.Parse(p, System.Globalization.CultureInfo.InvariantCulture)).ToArray();
    }

    /// <summary>Which version is newer, number by number (0.10.0 is newer than 0.9.0; 1.0 and 1.0.0 are the same): above 0 when a
    /// is, below 0 when b is. One that is no version is older than any.</summary>
    public static int CompareVersions(string? a, string? b)
    {
        var x = ParseVersion(a);
        var y = ParseVersion(b);
        if (x == null || y == null) return (x == null ? 0 : 1) - (y == null ? 0 : 1);
        for (var i = 0; i < Math.Max(x.Length, y.Length); i++)
        {
            var d = (i < x.Length ? x[i] : 0).CompareTo(i < y.Length ? y[i] : 0);
            if (d != 0) return d;
        }
        return 0;
    }

    // ---------------- the program ----------------

    /// <summary>The program to run: TRIFORCE_OOTRR_EXE (a test's or a developer's own: in a test run or a local build only, as it
    /// runs any program), else the downloaded one. Null before the download (or when the folder holds a program that is not the
    /// pinned release's).</summary>
    public string? Exe
    {
        get
        {
            if (Env("TRIFORCE_OOTRR_EXE") is { } own && (ctx.TestRoot != null || BuildInfo.IsDev || ctx.Env("TRIFORCE_DEV") == "1"))
                return System.IO.File.Exists(own) ? own : null;
            return Installed ? Path.Combine(Folder, ExeName) : null;
        }
    }

    public bool Have => Exe != null;

    /// <summary>((Triforce, 12-05) Is this release's program in its folder, as unpacked from its checked file (whatever
    /// TRIFORCE_OOTRR_EXE says)?</summary>
    public bool Installed => System.IO.File.Exists(Path.Combine(Folder, ExeName)) && ReadStamp() == File.Sha256;

    string? ReadStamp()
    {
        try { return System.IO.File.ReadAllText(Path.Combine(Folder, Stamp)).Trim(); } catch (Exception) { return null; }
    }

    /// <summary>Downloads the pinned release file, checks its hash and unpacks the program. progress: 0..1 of the download.</summary>
    public async Task InstallAsync(HttpClient http, Action<DownloadProgress>? progress, CancellationToken token)
    {
        if (Installed) return;
        var f = File;
        if (!OotrrPin.GoodName(f.Name)) throw new OotrrException("The randomizer's release file has a name Triforce does not take: " + f.Name + ". Nothing was installed.");
        var file = Path.Combine(ctx.DownloadsFolder, "ootrr", f.Name);
        ctx.Require(file);
        ctx.Require(Folder);
        await downloader.ToFileAsync(http, Url, file, f.Size, progress, token).ConfigureAwait(false);
        string hash;
        await using (var s = System.IO.File.OpenRead(file)) hash = Convert.ToHexStringLower(await SHA256.HashDataAsync(s, token).ConfigureAwait(false));
        if (hash != f.Sha256)
        {
            try { System.IO.File.Delete(file); } catch (Exception) { }
            throw new OotrrException("The randomizer's download is not the file Triforce expects (its SHA-256 is " + hash + "). It was deleted and nothing was installed. Try again later.");
        }
        var temp = Folder + ".new";
        if (Directory.Exists(temp)) Directory.Delete(temp, true);
        Directory.CreateDirectory(temp);
        try
        {
            // ((Triforce, 12-05) an archive that does not unpack (its hash matched, so the release itself is broken): said plainly)
            try
            {
                if (f.Name.EndsWith(".zip", StringComparison.OrdinalIgnoreCase)) UnpackZip(file, temp);
                else await UnpackTarGz(file, temp, token).ConfigureAwait(false);
            }
            catch (InvalidDataException e) { throw new OotrrException("The randomizer's download could not be unpacked (" + e.Message + "). Nothing was installed."); }
            if (!System.IO.File.Exists(Path.Combine(temp, ExeName))) throw new OotrrException("The randomizer's download holds no " + ExeName + ". Nothing was installed.");
            // (portable: OOTRR keeps its caches in a data folder beside itself, so removing the folder removes all of it)
            var portable = Path.Combine(temp, "portable.txt");
            if (!System.IO.File.Exists(portable)) System.IO.File.WriteAllText(portable, "OOTRR portable (written by Triforce's launcher)\n");
            System.IO.File.WriteAllText(Path.Combine(temp, Stamp), f.Sha256 + "\n");
            if (Directory.Exists(Folder)) Directory.Delete(Folder, true);
            Directory.Move(temp, Folder);
        }
        catch
        {
            try { Directory.Delete(temp, true); } catch (Exception) { }
            throw;
        }
        try { System.IO.File.Delete(file); } catch (Exception) { }
        ctx.Log.Write("randomizer: OOTRR " + Version + " installed in " + Folder);
    }

    /// <summary>The name a release entry is taken out under (flat, in the folder), or null for an entry that is not kept.</summary>
    internal string? KeptName(string entry)
    {
        var name = entry.Replace('\\', '/').TrimEnd('/');
        var depth = name.Count(c => c == '/');
        if (depth > 2 || name.Split('/').Any(p => p == ".." || p == ".")) return null;
        var leaf = name.Substring(name.LastIndexOf('/') + 1);
        if (leaf == ExeName) return leaf;
        return Keep.FirstOrDefault(k => string.Equals(k, leaf, StringComparison.OrdinalIgnoreCase));
    }

    void UnpackZip(string file, string to)
    {
        using var zip = ZipFile.OpenRead(file);
        foreach (var e in zip.Entries)
        {
            if (e.FullName.EndsWith('/')) continue;
            var name = KeptName(e.FullName);
            if (name == null) continue;
            if (e.Length > 256L << 20) throw new OotrrException("The randomizer's download holds a file far larger than the program. Nothing was installed.");
            e.ExtractToFile(Path.Combine(to, name), true);
        }
    }

    async Task UnpackTarGz(string file, string to, CancellationToken token)
    {
        await using var s = System.IO.File.OpenRead(file);
        await using var gz = new GZipStream(s, CompressionMode.Decompress);
        using var tar = new TarReader(gz);
        for (TarEntry? e; (e = await tar.GetNextEntryAsync(false, token).ConfigureAwait(false)) != null;)
        {
            if (e.EntryType is not (TarEntryType.RegularFile or TarEntryType.V7RegularFile)) continue;
            var name = KeptName(e.Name);
            if (name == null || e.DataStream == null) continue;
            if (e.Length > 256L << 20) throw new OotrrException("The randomizer's download holds a file far larger than the program. Nothing was installed.");
            var path = Path.Combine(to, name);
            await using (var o = System.IO.File.Create(path)) await e.DataStream.CopyToAsync(o, token).ConfigureAwait(false);
            if (!OperatingSystem.IsWindows() && name == ExeName)
                System.IO.File.SetUnixFileMode(path, UnixFileMode.UserRead | UnixFileMode.UserWrite | UnixFileMode.UserExecute |
                                                     UnixFileMode.GroupRead | UnixFileMode.GroupExecute | UnixFileMode.OtherRead | UnixFileMode.OtherExecute);
        }
    }

    /// <summary>Removes the downloaded program (the folder of this version, its data folder with it).</summary>
    public void Remove()
    {
        ctx.Require(Folder);
        if (Directory.Exists(Folder)) Directory.Delete(Folder, true);
    }

    // ---------------- running it ----------------

    /// <summary>Runs the program with these arguments (each one whole, never through a shell) in its own folder. line: each line
    /// it prints, as it prints it. Cancelling ends it. Throws OotrrException when it is not there or ends with an error, with the
    /// error it printed.</summary>
    public async Task<OotrrRun> RunAsync(IEnumerable<string> args, Action<string>? line, CancellationToken token)
    {
        var exe = Exe ?? throw new OotrrException("The randomizer is not installed yet.");
        var si = new ProcessStartInfo(exe)
        {
            UseShellExecute = false, CreateNoWindow = true, RedirectStandardOutput = true, RedirectStandardError = true,
            StandardOutputEncoding = Encoding.UTF8, StandardErrorEncoding = Encoding.UTF8,
            WorkingDirectory = Path.GetDirectoryName(Path.GetFullPath(exe))!,
        };
        foreach (var a in args) si.ArgumentList.Add(a);
        // (OOTRR's own update check and browser stay off: the launcher runs commands, never its web page)
        si.Environment["NO_COLOR"] = "1";
        using var p = new Process { StartInfo = si };
        var o = new StringBuilder();
        var e = new StringBuilder();
        // (a line handler that throws is logged: thrown on the reader's thread it would end the launcher)
        p.OutputDataReceived += (_, d) =>
        {
            if (d.Data == null) return;
            lock (o) o.AppendLine(d.Data);
            try { line?.Invoke(d.Data); } catch (Exception x) { ctx.Log.Write("randomizer: a line of its output was not taken: " + x.Message); }
        };
        p.ErrorDataReceived += (_, d) => { if (d.Data == null) return; lock (e) e.AppendLine(d.Data); };
        try { p.Start(); }
        catch (Exception x) when (x is System.ComponentModel.Win32Exception || x is IOException)
        {
            throw new OotrrException("The randomizer could not be started: " + x.Message);
        }
        p.BeginOutputReadLine();
        p.BeginErrorReadLine();
        try { await p.WaitForExitAsync(token).ConfigureAwait(false); }
        catch (OperationCanceledException)
        {
            // (it is gone before the caller takes its folders away: a build still writing would keep files open in them)
            try { p.Kill(true); p.WaitForExit(5000); } catch (Exception) { }
            throw;
        }
        p.WaitForExit();   // (the last lines of both streams are read)
        var run = new OotrrRun(p.ExitCode, o.ToString(), e.ToString());
        if (run.Exit != 0) throw new OotrrException(ErrorOf(run), run.Exit);
        return run;
    }

    /// <summary>What a failed run says: its last line on the error stream that is not a warning, else on its output.</summary>
    internal static string ErrorOf(OotrrRun run)
    {
        static string? Last(string text, bool skipWarnings) => text.Split('\n').Select(l => l.Trim()).Where(l => l.Length > 0 &&
            !(skipWarnings && l.StartsWith("warning:", StringComparison.OrdinalIgnoreCase))).LastOrDefault();
        var why = Last(run.Err, true) ?? Last(run.Out, false) ?? "it ended with code " + run.Exit;
        if (why.StartsWith("error:", StringComparison.OrdinalIgnoreCase)) why = why.Substring(6).Trim();
        return "The randomizer stopped: " + why;
    }
}
