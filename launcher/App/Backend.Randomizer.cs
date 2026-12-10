using System.Text.Json.Nodes;
using Triforce.Logic;

namespace Triforce.Launcher;

/// <summary>((Triforce, 11-25) The Randomizer page: OOTRR (Triforce.Logic.Ootrr, downloaded on first use and checked against its
/// pinned SHA-256) makes seeds of the game that can be beaten, from OOTRR's own settings (its settings-dump: groups, presets,
/// what depends on what), into the game folder's mods folder (Triforce.Logic.Randomizer). New seed: a preset or any setting, the
/// seed's text, cosmetics, a pasted settings string. Your seeds: one on at a time, its spoiler log (asked first), its settings
/// string, removed to mods\.removed as the Mods page does. ((Triforce, 12-05) And OOTRR's own updates: the page asks GitHub for
/// its newest release (once a day when it opens, or when asked) and offers it; Update takes it in place of the one in use
/// (Triforce.Logic.OotrrUpdates), and the built-in one stays the way back.)</summary>
public sealed partial class Backend
{
    Randomizer? rando;
    Randomizer Rando => rando ??= new Randomizer(ctx);
    RandoSchema? randoSchema;
    RandoChoices randoChoices = new();
    JsonObject randoValues = new();
    int randoSchemaV;
    bool randoLoaded, randoSchemaSent;
    CancellationTokenSource? randoCts;
    string randoLine = "", randoToolLine = "";
    double randoToolFrac;
    bool randoToolBusy;
    readonly object randoGate = new();
    /// <summary>What OOTRR says against the settings as they are (Randomizer.CheckAsync), null when it can make them.</summary>
    string? randoProblem;
    CancellationTokenSource? randoCheckCts;
    readonly SemaphoreSlim randoCheckGate = new(1, 1);
    /// <summary>Why OOTRR's settings could not be read (the page offers to try again), null when they were or no try was made.</summary>
    string? randoSchemaError;
    readonly SemaphoreSlim randoSchemaGate = new(1, 1);
    /// <summary>1 while a seed is made / OOTRR is downloaded: two clicks (each command runs on a worker of its own) start one.</summary>
    int randoMaking, randoInstalling;

    // ((Triforce, 12-05) OOTRR's updates: the newest release known (asked, or the kept answer), when it was asked, and an update
    // as it runs (one at a time), its line and its result)
    OotrrUpdates? randoUpdates;
    OotrrUpdates RandoUpdates => randoUpdates ??= new OotrrUpdates(ctx);
    OotrrRelease? randoLatest;
    DateTime? randoChecked;
    bool randoCheckedRead, randoChecking, randoUpdBad;
    int randoUpdating;
    double randoUpdFrac;
    string randoUpdLine = "", randoUpdResult = "";
    CancellationTokenSource? randoUpdCts;

    void RegisterRandomizer()
    {
        OnAsync("rando.open", _ => RandoOpen());
        OnAsync("rando.install", _ => RandoInstallAsk());
        OnAsync("rando.install.go", m => (string?)m["id"] == "go" ? RandoInstall() : Task.CompletedTask);
        On("rando.set", m => RandoSet((string?)m["id"], m["value"]));
        // (the page's choice sheets answer {id: the choice, ctx: what it was for})
        On("rando.pick", m => RandoSet((string?)m["ctx"], JsonValue.Create((string?)m["id"])));
        On("rando.preset", m => RandoPreset((string?)m["id"]));
        On("rando.preset.pick", m => RandoPreset((string?)m["id"]));
        On("rando.cos.pick", m => RandoCos((string?)m["ctx"], (string?)m["id"]));
        On("rando.reset", _ => { if (randoSchema is { } s) { lock (randoGate) randoValues = s.Defaults(); RandoKeep(); RandoCheckSoon(); } SendRando(); });
        On("rando.seed", m => RandoSeedText((string?)m["text"] ?? ""));
        On("rando.reseed", _ => { randoChoices.Seed = Randomizer.RandomSeed(); RandoKeep(); SendRando(); });
        On("rando.cos", m => RandoCos((string?)m["key"], (string?)m["value"]));
        OnAsync("rando.decode", m => RandoDecode((string?)m["text"] ?? ""));
        OnAsync("rando.make", _ => RandoMake());
        On("rando.stop", _ => { try { randoCts?.Cancel(); } catch { } });
        On("rando.use", m => RandoSeedDo((string?)m["id"], "use"));
        On("rando.off", _ => RandoAllOff());
        On("rando.remove", m => RandoSeedDo((string?)m["id"], "remove"));
        On("rando.copy", m => RandoSeedDo((string?)m["id"], "copy"));
        On("rando.folder", m => RandoSeedDo((string?)m["id"], "folder"));
        On("rando.spoiler", m =>
        {
            var id = (string?)m["id"];
            if (RandoFind(id) == null) return;
            Ask("Open the spoiler log?", "<p>It lists where every item of this seed is, and one way through the game. Open it only if you want to know.</p>",
                "rando.spoiler.go", new[] { ("no", "Keep it closed", false), ("go", "Open it", true) }, id);
        });
        On("rando.spoiler.go", m => { if ((string?)m["id"] == "go") RandoSeedDo((string?)m["ctx"], "spoiler"); });
        On("rando.page", _ => OpenLink(Ootrr.Repo));
        OnAsync("rando.update.check", _ => RandoCheckUpdate(true));
        OnAsync("rando.update", _ => RandoUpdate());
        On("rando.update.stop", _ => { try { randoUpdCts?.Cancel(); } catch { } });
        On("rando.update.notes", _ => { if (OotrrUpdates.Newer(randoLatest, Rando.Tool.Version) is { } r) OpenLink(Ootrr.Repo + "/releases/tag/" + Uri.EscapeDataString(r.Tag)); });
        On("rando.builtin", _ =>
        {
            if (Rando.Tool.IsBuiltin || Volatile.Read(ref randoUpdating) == 1) return;
            Ask("Use the built-in OOTRR?", "<p>The launcher goes back to <b>OOTRR " + H(Ootrr.Builtin) + "</b>, the version this Triforce release comes with, and forgets " +
                "<b>OOTRR " + H(Rando.Tool.Version) + "</b>. Your seeds stay as they are. The Update button can take the newer one again.</p>",
                "rando.builtin.go", new[] { ("no", "Keep " + Rando.Tool.Version, false), ("go", "Use " + Ootrr.Builtin, true) });
        });
        OnAsync("rando.builtin.go", m => (string?)m["id"] == "go" ? RandoUseBuiltin() : Task.CompletedTask);
    }

    // ---------------- state ----------------

    /// <summary>The page's state. The settings' descriptions (labels, tips, choices) go once per program, the values each time.</summary>
    JsonObject RandoPageState(bool withSchema)
    {
        var g = GameDir;
        var tool = Rando.Tool;
        var o = new JsonObject
        {
            ["tool"] = new JsonObject
            {
                ["have"] = tool.Have, ["version"] = tool.Version, ["size"] = Size(tool.File.Size), ["busy"] = randoToolBusy,
                ["frac"] = randoToolFrac, ["line"] = randoToolLine, ["upd"] = RandoUpdState(tool),
            },
            ["game"] = g != null, ["busy"] = randoCts != null, ["line"] = randoLine, ["schemaV"] = randoSchemaV, ["problem"] = randoProblem,
            ["schemaError"] = randoSchemaError, ["maxSeed"] = Randomizer.MaxSeed,
            ["seed"] = randoChoices.Seed,
            ["cos"] = new JsonObject { ["music"] = randoChoices.Cosmetics.Music, ["sfx"] = randoChoices.Cosmetics.Sfx, ["colors"] = randoChoices.Cosmetics.Colors, ["title"] = randoChoices.Cosmetics.Title },
        };
        var s = randoSchema;
        // ((Triforce, 12-05) none read yet (or OOTRR just changed): the page forgets the one it had)
        if (s == null && withSchema) o["schema"] = null;
        if (s != null)
        {
            JsonObject values;
            lock (randoGate) values = (JsonObject)randoValues.DeepClone();
            var eff = s.Effective(values);
            var rows = new JsonObject();
            foreach (var x in s.Settings)
            {
                if (x.Legacy) continue;
                var st = s.StateOf(x, eff);
                var row = new JsonObject
                {
                    ["st"] = st switch { RandoState.Open => "open", RandoState.Held => "held", _ => "hidden" },
                    ["v"] = eff[x.Id]?.DeepClone(), ["show"] = RandoSchema.Show(x, eff[x.Id]),
                };
                if (x.Kind == "number") row["max"] = s.MaxOf(x, eff);
                if (st == RandoState.Held) row["why"] = "Set by " + string.Join(", ", x.Deps.Select(d => s.Find(d.On)?.Label ?? d.On).Distinct());
                rows[x.Id] = row;
            }
            o["rows"] = rows;
            o["preset"] = s.PresetOf(values);
            o["changed"] = s.ForOotrr(values).Count;
            if (withSchema)
            {
                o["schema"] = new JsonObject
                {
                    ["prefix"] = s.StringPrefix,
                    ["groups"] = new JsonArray(s.Groups.Select(x => (JsonNode)new JsonObject { ["id"] = x.Id, ["label"] = x.Label, ["tip"] = x.Tip }).ToArray()),
                    ["presets"] = new JsonArray(s.Presets.Select(x => (JsonNode)new JsonObject { ["id"] = x.Id, ["name"] = x.Name, ["tip"] = x.Tip }).ToArray()),
                    ["settings"] = new JsonArray(s.Settings.Where(x => !x.Legacy && x.Kind != "list").Select(x =>
                    {
                        var j = new JsonObject
                        {
                            ["id"] = x.Id, ["label"] = x.Label, ["group"] = x.Group, ["kind"] = x.Kind, ["tip"] = x.Tip, ["tag"] = x.Tag,
                            ["unsupported"] = x.Unsupported,
                        };
                        if (x.Choices.Count > 0)
                            j["choices"] = new JsonArray(x.Choices.Select(c => (JsonNode)new JsonObject { ["id"] = c.Id, ["label"] = c.Label, ["tip"] = c.Tip, ["live"] = x.IsLive(c.Id) }).ToArray());
                        if (x.Kind == "toggle" && !x.IsLive("true")) j["noOn"] = true;
                        if (x.Kind == "number") { j["min"] = x.Min; j["max"] = x.Max; j["step"] = x.Step; if (x.Times > 0) j["times"] = x.Times; }
                        return (JsonNode)j;
                    }).ToArray()),
                };
                randoSchemaSent = true;
            }
        }
        o["seeds"] = RandoSeedsState(g);
        o["note"] = g == null ? "Build the game first: seeds go into its mods folder." : "";
        return o;
    }

    JsonArray RandoSeedsState(string? g)
    {
        var arr = new JsonArray();
        if (g == null) return arr;
        List<RandoSeed> seeds;
        try { seeds = Rando.Seeds(g); } catch (Exception e) { Log.Write("randomizer: seeds: " + e.Message); return arr; }
        foreach (var x in seeds.OrderByDescending(x => x.Made ?? DateTime.MinValue))
        {
            var parts = new List<string> { x.Mod.On ? "On" : "Off" };
            if (x.Preset.Length > 0) parts.Add(x.Preset);
            if (x.NetPlay) parts.Add("from a NetPlay lobby");
            if (x.Made is { } d) parts.Add("made " + d.ToLocalTime().ToString("d MMM yyyy, HH:mm", System.Globalization.CultureInfo.InvariantCulture));
            if (x.Version.Length > 0) parts.Add("OOTRR " + x.Version);
            if (x.Mod.OffAbove != null) parts.Add("off with its folder " + x.Mod.OffAbove);
            arr.Add(new JsonObject
            {
                ["id"] = x.Mod.Rel, ["seed"] = x.Seed, ["on"] = x.Mod.On, ["sub"] = string.Join(" · ", parts),
                ["settings"] = x.Settings, ["spoiler"] = File.Exists(x.Spoiler),
                ["cos"] = string.Join(", ", new[] { x.Cosmetics.Music != "off" ? "music " + x.Cosmetics.Music : "", x.Cosmetics.Sfx != "off" ? "sounds " + x.Cosmetics.Sfx : "",
                                                  x.Cosmetics.Colors != "off" ? "colors " + x.Cosmetics.Colors : "" }.Where(t => t.Length > 0)),
            });
        }
        return arr;
    }

    void SendRando(bool withSchema = false)
    {
        JsonObject state;
        try { state = RandoPageState(withSchema || !randoSchemaSent); }
        // (the note is text: the page escapes it)
        catch (Exception e) { Log.Write("randomizer: " + e); state = new JsonObject { ["note"] = e.Message, ["seeds"] = new JsonArray() }; }
        SendState(new JsonObject { ["rando"] = state });
    }

    void RandoKeep()
    {
        // ((Triforce, 11-26) one save at a time: the page's commands run on workers of their own, and two saves wrote one .new file)
        lock (randoGate)
        {
            randoChoices.Values = randoSchema != null ? randoSchema.ForOotrr(randoValues) : randoChoices.Values;
            try { Rando.SaveChoices(randoChoices); } catch (Exception e) { Log.Write("randomizer: " + e.Message); }
        }
    }

    /// <summary>The page opened: the kept choices, and OOTRR's settings once it is installed (read once a run).</summary>
    async Task RandoOpen()
    {
        if (!randoLoaded)
        {
            randoChoices = Rando.LoadChoices();
            if (randoChoices.Seed.Length == 0) randoChoices.Seed = Randomizer.RandomSeed();
            randoLoaded = true;
        }
        // (a seed stopped by the launcher's close left its hidden build folder: it goes now, while no seed is made)
        if (GameDir is { } g && Volatile.Read(ref randoMaking) == 0) Rando.LeftOvers(Mods.FolderOf(g));
        await RandoLoadSchema();
        SendRando(true);
        RandoAutoCheck();
    }

    async Task RandoLoadSchema()
    {
        if (randoSchema != null || !Rando.Tool.Have) return;
        // (the page opened twice at once, or the download's end and an open: one read)
        await randoSchemaGate.WaitAsync();
        try
        {
            if (randoSchema != null) return;
            var s = await Rando.SchemaAsync(CancellationToken.None);
            lock (randoGate)
            {
                randoSchema = s;
                // (the kept values are the ones that differed from the defaults: they go over this release's defaults; the first
                // time, OOTRR's first preset)
                randoValues = randoChoices.Values == null && s.Presets.Count > 0 ? s.WithPreset(s.Presets[0].Id) : s.Adopt(randoChoices.Values);
                randoSchemaV++;
                randoSchemaError = null;
            }
            RandoCheckSoon();
        }
        catch (Exception e) when (e is not OperationCanceledException)
        {
            Log.Write("randomizer: settings: " + e);
            randoSchemaError = e.Message;
            Toast("The randomizer's settings could not be read: " + H(e.Message), "error");
        }
        finally { randoSchemaGate.Release(); }
    }

    /// <summary>The seed's text, as typed: no longer than a seed may be, no line breaks.</summary>
    void RandoSeedText(string text)
    {
        var t = new string(text.Where(c => !char.IsControl(c)).ToArray()).Trim();
        if (t.Length > Randomizer.MaxSeed) { t = t.Substring(0, Randomizer.MaxSeed).Trim(); Toast("A seed is " + Randomizer.MaxSeed + " letters at most: the rest was left out."); }
        randoChoices.Seed = t;
        RandoKeep();
        SendRando();
    }

    // ---------------- installing OOTRR ----------------

    Task RandoInstallAsk()
    {
        if (Rando.Tool.Have || randoToolBusy) return Task.CompletedTask;
        Ask("Get the randomizer",
            "<p>Triforce's randomizer is <b>OOTRR</b>, the Ocarina of Time Remake Randomizer by its own team (free software, GPL-3.0, as Triforce is).</p>" +
            "<p><b>" + H(Rando.Tool.File.Name) + "</b>, " + Size(Rando.Tool.File.Size) + ", is downloaded from its release on GitHub, checked against the fingerprint " +
            "Triforce knows for it, and unpacked into the launcher's tools folder. It reads your game files on this PC only; nothing is uploaded.</p>",
            "rando.install.go", new[] { ("no", "Not now", false), ("go", "Download", true) });
        return Task.CompletedTask;
    }

    async Task RandoInstall()
    {
        if (Rando.Tool.Have || Volatile.Read(ref randoUpdating) == 1 || Interlocked.CompareExchange(ref randoInstalling, 1, 0) != 0) return;
        randoToolBusy = true; randoToolFrac = 0; randoToolLine = "Downloading";
        SendRando();
        var last = DateTime.MinValue;
        try
        {
            await Rando.Tool.InstallAsync(http, p =>
            {
                randoToolFrac = p.Fraction; randoToolLine = "Downloading, " + (int)(p.Fraction * 100) + " %";
                if ((DateTime.UtcNow - last).TotalMilliseconds < 400) return;
                last = DateTime.UtcNow;
                SendRando();
                if (pageScreen == "char") SendChar();
            }, CancellationToken.None);
            randoToolLine = "Reading its settings";
            SendRando();
            // ((Triforce, 12-05) the folders of OOTRR versions no longer used (an older built-in one) go)
            RandoUpdates.Tidy(Rando.Tool.Version);
            await RandoLoadSchema();
            Toast("<b>&#9670;</b> The randomizer is ready · OOTRR " + H(Rando.Tool.Version), "success");
            Sfx("success");
        }
        catch (Exception e) when (e is OotrrException || e is HttpRequestException || e is IOException || e is UnauthorizedAccessException || e is InvalidOperationException || e is TaskCanceledException || e is NoRoomException || e is InvalidDataException)
        {
            Log.Write("randomizer: install: " + e);
            Toast("The randomizer could not be installed: " + H(e.Message), "error");
        }
        finally
        {
            randoToolBusy = false; randoToolLine = ""; Interlocked.Exchange(ref randoInstalling, 0); SendRando(true);
            // ((Triforce, 11-29) the Character page uses the same program for Link's colors)
            if (pageScreen == "char") _ = CharOpen(); else SendChar();
        }
    }

    // ---------------- OOTRR's updates ----------------

    /// <summary>((Triforce, 12-05) The update line's state: the newer release (null when none is known), whether the built-in one is
    /// in use, an update as it runs, the last result, and when GitHub was last asked.</summary>
    JsonObject RandoUpdState(Ootrr tool)
    {
        if (!randoCheckedRead)
        {
            // (the kept answer, once a run: the page shows what is known before it asks again)
            randoCheckedRead = true;
            try { var c = RandoUpdates.Cached(); randoLatest ??= c.Latest; randoChecked ??= c.Checked; } catch (Exception e) { Log.Write("randomizer: update check: " + e.Message); }
        }
        var newer = OotrrUpdates.Newer(randoLatest, tool.Version);
        return new JsonObject
        {
            ["latest"] = newer?.Version, ["builtin"] = Ootrr.Builtin, ["isBuiltin"] = tool.IsBuiltin, ["busy"] = Volatile.Read(ref randoUpdating) == 1,
            ["frac"] = randoUpdFrac, ["line"] = randoUpdLine, ["checking"] = randoChecking, ["result"] = randoUpdResult, ["bad"] = randoUpdBad,
            ["checked"] = randoChecked is { } d ? When(d) : "",
        };
    }

    static string When(DateTime utc)
    {
        var l = utc.ToLocalTime();
        return (l.Date == DateTime.Now.Date ? "today" : l.ToString("d MMM", System.Globalization.CultureInfo.InvariantCulture)) + ", " + l.ToString("HH:mm", System.Globalization.CultureInfo.InvariantCulture);
    }

    /// <summary>When the page opens: GitHub is asked by itself at most once a day (OotrrUpdates.Due), in the background, once
    /// OOTRR is there to be updated.</summary>
    void RandoAutoCheck()
    {
        if (!Rando.Tool.Have || randoChecking || Volatile.Read(ref randoUpdating) == 1) return;
        try { if (!RandoUpdates.Due(DateTime.UtcNow)) return; } catch (Exception e) { Log.Write("randomizer: update check: " + e.Message); return; }
        _ = RandoCheckUpdate(false);
    }

    /// <summary>Asks GitHub for OOTRR's newest release. asked: the player pressed Check for updates (the result line says what
    /// came of it; a check of its own says nothing when it fails, as a PC offline is no news).</summary>
    async Task RandoCheckUpdate(bool asked)
    {
        if (randoChecking || Volatile.Read(ref randoUpdating) == 1) return;
        randoChecking = true;
        if (asked) { randoUpdResult = ""; randoUpdBad = false; }
        SendRando();
        try
        {
            var r = await RandoUpdates.CheckAsync(http, CancellationToken.None);
            randoLatest = r;
            randoChecked = DateTime.UtcNow;
            var inUse = Rando.Tool.Version;
            if (asked)
                randoUpdResult = OotrrUpdates.Newer(r, inUse) is { } n ? "OOTRR " + n.Version + " is out."
                    : "OOTRR " + inUse + " is the newest" + (r.Prerelease ? " release (" + r.Version + " is a pre-release, which the launcher leaves out)." : ".");
        }
        catch (OotrrException e)
        {
            Log.Write("randomizer: update check: " + e.Message);
            if (asked) { randoUpdResult = "Could not check: " + e.Message; randoUpdBad = true; }
        }
        finally { randoChecking = false; SendRando(); }
    }

    /// <summary>Update: the newer release downloaded, checked, tried and taken in place of the one in use; the page's settings
    /// read again from it. Not while a seed is made or Link's colors are applied (they run the program).</summary>
    async Task RandoUpdate()
    {
        var tool = Rando.Tool;
        if (OotrrUpdates.Newer(randoLatest, tool.Version) is not { } r) { Toast("OOTRR " + H(tool.Version) + " is the newest Triforce knows of. Check for updates to ask again."); return; }
        if (randoCts != null || Volatile.Read(ref randoMaking) == 1) { Toast("Wait for the seed being made.", "error"); return; }
        if (Volatile.Read(ref randoInstalling) == 1) return;
        if (Volatile.Read(ref charApplying) == 1 || charCalBusy) { Toast("Wait for the Character page to finish with Link's colors.", "error"); return; }
        if (Interlocked.CompareExchange(ref randoUpdating, 1, 0) != 0) return;
        var old = tool.Version;
        using var cts = randoUpdCts = new CancellationTokenSource();
        randoUpdFrac = 0; randoUpdLine = "Starting"; randoUpdResult = ""; randoUpdBad = false;
        SendRando();
        var last = DateTime.MinValue;
        try
        {
            var pin = await RandoUpdates.UpdateAsync(http, r, p =>
            {
                randoUpdFrac = p.Fraction; randoUpdLine = "Downloading OOTRR " + r.Version + ", " + (int)(p.Fraction * 100) + " %";
                if ((DateTime.UtcNow - last).TotalMilliseconds < 400) return;
                last = DateTime.UtcNow;
                SendRando();
            }, s => { randoUpdLine = s == "Downloading" ? "Downloading OOTRR " + r.Version : s == "Trying it" ? "Trying OOTRR " + r.Version : s; SendRando(); }, cts.Token);
            RandoToolChanged();
            randoUpdLine = "Reading its settings";
            SendRando();
            await RandoLoadSchema();
            randoUpdResult = "Updated from " + old + ". Seeds you made before keep the OOTRR they were made with.";
            Toast("<b>&#9670;</b> OOTRR " + H(pin.Version) + " is in use", "success");
            Sfx("success");
        }
        catch (OperationCanceledException) { randoUpdResult = "Stopped. The download goes on from where it stopped next time."; }
        catch (Exception e) when (e is OotrrException || e is HttpRequestException || e is IOException || e is UnauthorizedAccessException || e is InvalidOperationException || e is InvalidDataException)
        {
            Log.Write("randomizer: update: " + e);
            randoUpdResult = "Not updated: " + e.Message + " OOTRR " + old + " stays in use.";
            randoUpdBad = true;
            Toast("OOTRR was not updated · " + H(e.Message), "error");
        }
        finally
        {
            randoUpdCts = null; randoUpdLine = ""; randoUpdFrac = 0;
            Interlocked.Exchange(ref randoUpdating, 0);
            SendRando(true);
            if (pageScreen == "char") _ = CharOpen(); else SendChar();
        }
    }

    /// <summary>Back to the built-in OOTRR: the kept one forgotten, the page's settings read again from the built-in one (its
    /// download first, when it is not there: the page offers it).</summary>
    async Task RandoUseBuiltin()
    {
        if (Rando.Tool.IsBuiltin) return;
        if (randoCts != null || Volatile.Read(ref randoMaking) == 1) { Toast("Wait for the seed being made.", "error"); return; }
        if (Volatile.Read(ref charApplying) == 1 || charCalBusy) { Toast("Wait for the Character page to finish with Link's colors.", "error"); return; }
        if (Interlocked.CompareExchange(ref randoUpdating, 1, 0) != 0) return;
        try
        {
            var was = Rando.Tool.Version;
            RandoToolChanged();
            // (the next Randomizer made reads the settings: the built-in release from now on)
            RandoUpdates.UseBuiltin();
            randoUpdResult = "Back to the built-in OOTRR " + Ootrr.Builtin + " (from " + was + ").";
            randoUpdBad = false;
            await RandoLoadSchema();
        }
        catch (Exception e) when (e is IOException || e is UnauthorizedAccessException || e is InvalidOperationException)
        {
            Log.Write("randomizer: built-in: " + e);
            randoUpdResult = e.Message; randoUpdBad = true;
        }
        finally
        {
            Interlocked.Exchange(ref randoUpdating, 0);
            SendRando(true);
            if (pageScreen == "char") _ = CharOpen(); else SendChar();
        }
    }

    /// <summary>OOTRR changed: what was read from the old one goes (its settings, its check, the Character page's calibration);
    /// the settings as they are are kept first, as the differences from the old defaults, and go over the new ones.</summary>
    void RandoToolChanged()
    {
        try { randoCheckCts?.Cancel(); } catch { }
        RandoKeep();
        lock (randoGate) randoSchema = null;
        rando = null; linkColors = null; charCal = null;
        randoSchemaSent = false; randoProblem = null; randoSchemaError = null;
    }

    // ---------------- the settings ----------------

    void RandoSet(string? id, JsonNode? value)
    {
        var s = randoSchema;
        if (s == null || id == null || s.Find(id) is not { } x) return;
        if (x.Legacy) return;
        var v = RandoSchema.Clean(x, value);
        if (v == null)
        {
            var asked = value is JsonValue jv && jv.TryGetValue<string>(out var sid) ? sid : value?.ToJsonString() ?? "";
            Toast(!x.IsLive(asked) ? "OOTRR " + H(Rando.Tool.Version) + " cannot apply <b>" + H(RandoSchema.Show(x, value)) + "</b> for " + H(x.Label) + " yet."
                : "That value does not fit " + H(x.Label) + ".", "error");
            SendRando();
            return;
        }
        if (x.Kind == "number" && RandoSchema.Whole(v) is { } n)
        {
            JsonObject now;
            lock (randoGate) now = s.Effective(randoValues);
            if (n > s.MaxOf(x, now)) v = JsonValue.Create(RandoSchema.Snap(x, s.MaxOf(x, now)));
        }
        lock (randoGate) randoValues[id] = v;
        RandoKeep();
        RandoCheckSoon();
        SendRando();
    }

    /// <summary>Asks OOTRR, a moment after the last change, whether it can make the settings as they are; the card says what it
    /// refuses and Make the seed waits until it can.</summary>
    void RandoCheckSoon()
    {
        var s = randoSchema;
        if (s == null || !Rando.Tool.Have) return;
        try { randoCheckCts?.Cancel(); } catch { }
        var cts = randoCheckCts = new CancellationTokenSource();
        JsonObject values;
        lock (randoGate) values = (JsonObject)randoValues.DeepClone();
        _ = Task.Run(async () =>
        {
            try
            {
                await Task.Delay(250, cts.Token);
                await randoCheckGate.WaitAsync(cts.Token);
                string? says;
                try { says = await Rando.CheckAsync(s, values, cts.Token); }
                finally { randoCheckGate.Release(); }
                if (cts.IsCancellationRequested) return;
                if (says != randoProblem) { randoProblem = says; SendRando(); }
            }
            catch (OperationCanceledException) { }
            catch (Exception e) { Log.Write("randomizer: check: " + e.Message); }
        });
    }

    void RandoPreset(string? id)
    {
        var s = randoSchema;
        if (s == null || id == null || s.Presets.All(p => p.Id != id)) return;
        lock (randoGate) randoValues = s.WithPreset(id);
        RandoKeep();
        RandoCheckSoon();
        var p = s.Presets.First(x => x.Id == id);
        var gaps = s.Gaps(p.Settings);
        Toast("Settings: <b>" + H(p.Name) + "</b>" + (gaps.Count == 0 ? "" : " · " + H(string.Join("; ", gaps.Select(g => g.Setting + " is " + g.Gets + " (" + g.Asked + " needs a newer OOTRR)")))));
        SendRando();
    }

    void RandoCos(string? key, string? value)
    {
        var c = randoChoices.Cosmetics;
        randoChoices.Cosmetics = (key switch
        {
            "music" => c with { Music = value ?? "off" },
            "sfx" => c with { Sfx = value ?? "off" },
            "colors" => c with { Colors = value ?? "off" },
            "title" => c with { Title = value == "on" },
            _ => c,
        }).Clean();
        RandoKeep();
        SendRando();
    }

    async Task RandoDecode(string text)
    {
        var s = randoSchema;
        if (s == null) { Toast("Get the randomizer first.", "error"); return; }
        try
        {
            var (values, warnings) = await Rando.DecodeAsync(s, text, CancellationToken.None);
            lock (randoGate) randoValues = values;
            RandoKeep();
            RandoCheckSoon();
            Toast(warnings.Count == 0 ? "Settings taken from the string"
                : "Settings taken from the string · " + H(string.Join("; ", warnings.Take(3))) + (warnings.Count > 3 ? " · and " + (warnings.Count - 3) + " more (the launcher's log has them)" : ""),
                warnings.Count == 0 ? "success" : null);
            foreach (var w in warnings) Log.Write("randomizer: settings string: " + w);
        }
        catch (OotrrException e) { Toast(H(e.Message), "error"); }
        SendRando();
    }

    // ---------------- making a seed ----------------

    async Task RandoMake()
    {
        var s = randoSchema;
        if (s == null) { Toast("Get the randomizer first.", "error"); return; }
        if (GameDir is not { } game) { Toast("Build the game first: seeds go into its mods folder.", "error"); return; }
        // ((Triforce, 11-26) a build or an update rewrites the romfs a seed is made from, and reads the mods folder)
        if (RefusedWhileBuilding()) { SendRando(); return; }
        if (Volatile.Read(ref randoUpdating) == 1) { Toast("Wait for OOTRR's update to finish.", "error"); return; }
        if (Interlocked.CompareExchange(ref randoMaking, 1, 0) != 0) return;
        try { await RandoMakeOne(s, game); }
        finally { Interlocked.Exchange(ref randoMaking, 0); }
    }

    async Task RandoMakeOne(RandoSchema s, string game)
    {
        if (randoChoices.Seed.Length == 0) randoChoices.Seed = Randomizer.RandomSeed();
        JsonObject values;
        lock (randoGate) values = (JsonObject)randoValues.DeepClone();
        // (what OOTRR says now, not what an earlier check said: a check may be on its way)
        string? says;
        await randoCheckGate.WaitAsync();
        try { says = await Rando.CheckAsync(s, values, CancellationToken.None); }
        catch (Exception e) when (e is OotrrException || e is IOException || e is UnauthorizedAccessException) { says = null; Log.Write("randomizer: check before make: " + e.Message); }
        finally { randoCheckGate.Release(); }
        if (says != null)
        {
            randoProblem = says;
            Toast("OOTRR cannot make these settings yet: " + H(says), "error");
            SendRando();
            return;
        }
        var preset = s.Preset(s.PresetOf(values) ?? "")?.Name ?? "Custom";
        var used = randoChoices.Seed;
        using var cts = randoCts = new CancellationTokenSource();
        randoLine = "Starting";
        SendRando();
        var last = DateTime.MinValue;
        try
        {
            var made = await Rando.MakeAsync(game, s, values, used, randoChoices.Cosmetics, l =>
            {
                randoLine = l;
                if ((DateTime.UtcNow - last).TotalMilliseconds < 300) return;
                last = DateTime.UtcNow;
                SendRando();
            }, cts.Token, preset);
            var wins = made.Shared.Where(x => x.Wins).ToList();
            var msg = "<b>&#9670;</b> Seed <b>" + H(made.Seed.Seed) + "</b> is on · start a <b>new game</b> in an empty file";
            if (wins.Count > 0) msg += " · " + H(string.Join(", ", wins.Select(x => x.Name))) + " " + (wins.Count == 1 ? "changes" : "change") + " some of the same files and " + (wins.Count == 1 ? "wins" : "win") + " them: the seed may not work (chests that stay shut) while " + (wins.Count == 1 ? "it is" : "they are") + " on (Mods page)";
            Toast(msg, "success");
            Sfx("success");
            // (the next seed gets a new text: the one just used is kept with its seed. One typed while this one was made stays)
            if (randoChoices.Seed == used) randoChoices.Seed = Randomizer.RandomSeed();
            RandoKeep();
            SendState(new JsonObject { ["randoMade"] = made.Seed.Mod.Rel });
        }
        catch (OperationCanceledException) { Toast("Stopped · no seed was made"); }
        catch (Exception e) when (e is OotrrException || e is ModsException || e is IOException || e is UnauthorizedAccessException || e is InvalidOperationException)
        {
            Log.Write("randomizer: make: " + e);
            Toast(H(e.Message), "error");
        }
        finally { randoCts = null; randoLine = ""; SendRando(); RefreshHome(); }
    }

    // ---------------- your seeds ----------------

    /// <summary>The seed text of the seed that is on in a game folder, or null (the home screen's line).</summary>
    string? RandoSeedOn(string game)
    {
        try { return Rando.Seeds(game).FirstOrDefault(x => x.Mod.On)?.Seed; }
        catch (Exception e) { Log.Write("randomizer: " + e.Message); return null; }
    }

    RandoSeed? RandoFind(string? id) => id != null && GameDir is { } g ? Rando.Seeds(g).FirstOrDefault(x => x.Mod.Rel == id) : null;

    void RandoSeedDo(string? id, string what)
    {
        if (GameDir is not { } game) return;
        if (what is "use" or "remove" && RefusedWhileBuilding()) { SendRando(); return; }
        var x = RandoFind(id);
        if (x == null) { Toast("That seed is no longer in the mods folder.", "error"); SendRando(); return; }
        try
        {
            switch (what)
            {
                case "use":
                    Rando.Use(game, x);
                    Toast("Seed <b>" + H(x.Seed) + "</b> is on · its saves are the ones you make with it on", "success");
                    break;
                case "remove":
                    if (randoCts != null) { Toast("Wait for the seed being made.", "error"); return; }
                    Rando.Remove(game, x);
                    Toast("Seed <b>" + H(x.Seed) + "</b> is removed. Its folder is kept in mods" + Path.DirectorySeparatorChar + Mods.Removed + ".", "success");
                    break;
                case "copy":
                    if (x.Settings.Length == 0) { Toast("This seed has no settings string.", "error"); return; }
                    Copy(x.Settings);
                    break;
                case "folder":
                    OpenPlace(x.Mod.Path);
                    break;
                case "spoiler":
                    RandoOpenFile(x.Spoiler);
                    break;
            }
        }
        catch (Exception e) when (e is ModsException || e is IOException || e is InvalidOperationException) { Toast(H(e.Message), "error"); }
        SendRando();
        if (what is "use" or "remove") RefreshHome();   // (the Play screen says which seed is on)
    }

    void RandoAllOff()
    {
        if (GameDir is not { } game || RefusedWhileBuilding()) { SendRando(); return; }
        try { Rando.Off(game); Toast("Every seed is off: the game is the game as it comes", "success"); }
        catch (Exception e) when (e is ModsException || e is IOException || e is InvalidOperationException) { Toast(H(e.Message), "error"); }
        SendRando();
        RefreshHome();
    }

    /// <summary>A text file in the system's own program for it. A test run opens nothing: it says so instead.</summary>
    void RandoOpenFile(string file)
    {
        if (!File.Exists(file)) { Toast("That file is not there: " + H(file), "error"); return; }
        if (ctx.TestRoot != null) { Toast("Test run: no window opens. " + H(file)); Log.Write("open file (test run, not opened): " + file); return; }
        try
        {
            if (OperatingSystem.IsWindows()) System.Diagnostics.Process.Start(new System.Diagnostics.ProcessStartInfo(file) { UseShellExecute = true })?.Dispose();
            else
            {
                var si = new System.Diagnostics.ProcessStartInfo(LinuxPlatform.XdgOpen) { UseShellExecute = false };
                si.ArgumentList.Add(file);
                System.Diagnostics.Process.Start(si)?.Dispose();
            }
        }
        catch (Exception e) { Log.Write("open " + file + ": " + e.Message); Toast("The file could not be opened: " + H(file), "error"); }
    }
}
