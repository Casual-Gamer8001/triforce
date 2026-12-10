using System.Diagnostics;
using System.Formats.Tar;
using System.IO.Compression;
using System.Security.Cryptography;
using System.Text;
using System.Text.Json.Nodes;
using Triforce.Logic;
using static Triforce.LogicTests.T;

namespace Triforce.LogicTests;

/// <summary>((Triforce, 11-25) A stand-in for OOTRR's program (this test program, copied in as ootrr.exe): settings-dump, its
/// --decode, generate and build, as OOTRR 0.8.2 answers them, with what it was asked written to ootrr-calls.txt beside it.
/// A seed text "fail" makes generate fail; "slow" makes build wait (to be stopped), a file of its build held open; ((NetPlay)
/// "failbuild" makes build fail, as OOTRR refusing a seed file from another version would).</summary>
static class FakeOotrr
{
    public const string Schema = """
    {"schema_version":1,"string_prefix":"OOTRR1-",
     "groups":[{"id":"world","label":"World","tip":"How the world starts."},{"id":"goal","label":"Goals","tip":""},{"id":"starting","label":"Starting items","tip":""}],
     "settings":[
      {"id":"open_forest","num":3,"label":"Kokiri Forest","group":"world","kind":"choice","tag":"common","tip":"t","default":"closed","choices":[{"id":"open","label":"Open"},{"id":"closed","label":"Closed"}],"deps":[]},
      {"id":"open_kakariko","num":4,"label":"Kakariko Gate","group":"world","kind":"choice","tag":"common","tip":"t","default":"closed","choices":[{"id":"open","label":"Open"},{"id":"closed","label":"Closed"}],"deps":[{"on":"open_forest","is":"open"}],"disabled":"closed"},
      {"id":"open_door_of_time","num":5,"label":"Door of Time (old)","group":"world","kind":"toggle","tag":"common","tip":"t","default":false,"deps":[],"legacy":true},
      {"id":"starting_age","num":2,"label":"Starting Age","group":"world","kind":"choice","tag":"core","tip":"t","default":"child","choices":[{"id":"child","label":"Child"},{"id":"adult","label":"Adult"}],"deps":[],"unsupported":true},
      {"id":"bridge","num":24,"label":"Rainbow Bridge","group":"goal","kind":"choice","tag":"core","tip":"t","default":"vanilla","choices":[{"id":"open","label":"Open"},{"id":"vanilla","label":"Vanilla"},{"id":"dungeons","label":"Rewards"},{"id":"tokens","label":"Tokens"}],"deps":[]},
      {"id":"bridge_rewards","num":27,"label":"Rewards for the bridge","group":"goal","kind":"number","tag":"common","tip":"t","default":9,"min":0,"max":9,"deps":[{"on":"bridge","is":"dungeons"}]},
      {"id":"skip_ganon_trials","num":30,"label":"Skip trials","group":"goal","kind":"toggle","tag":"common","tip":"t","default":false,"deps":[]},
      {"id":"trials","num":31,"label":"Trials","group":"goal","kind":"number","tag":"common","tip":"t","default":6,"min":0,"max":6,"deps":[{"on":"skip_ganon_trials","is":false}]},
      {"id":"triforce_count","num":33,"label":"Pieces","group":"goal","kind":"number","tag":"common","tip":"t","default":30,"min":1,"max":999,"deps":[]},
      {"id":"triforce_goal","num":34,"label":"Pieces needed","group":"goal","kind":"number","tag":"common","tip":"t","default":20,"min":1,"max":999,"max_by":"triforce_count","deps":[]},
      {"id":"door_song","num":134,"label":"Door song","group":"world","kind":"toggle","tag":"common","tip":"t","default":true,"deps":[{"on":"bridge","not":"open"},{"on":"bridge","not":"tokens"}]},
      {"id":"early_beds","num":77,"label":"Beds","group":"world","kind":"toggle","tag":"common","tip":"t","default":false,"deps":[{"on":"bridge","in":["vanilla","dungeons"]}]},
      {"id":"enemy_health","num":110,"label":"Enemy health","group":"goal","kind":"number","tag":"common","tip":"t","default":100,"min":50,"max":500,"step":10,"times":100,"deps":[]},
      {"id":"starting_items","num":36,"label":"Starting items","group":"starting","kind":"multi","tag":"common","tip":"t","default":[],"choices":[{"id":"ocarina","label":"Ocarina"},{"id":"bow","label":"Bow"},{"id":"hookshot","label":"Hookshot"},{"id":"hover_boots","label":"Hover Boots"}],"deps":[]},
      {"id":"disabled_locations","num":13,"label":"Excluded","group":"starting","kind":"list","tag":"core","tip":"t","default":[],"max_items":2,"deps":[]}
     ],
     "menu":[{"id":"win","label":"Logic","sections":[{"label":"Goal","items":[{"id":"bridge","view":{"label":"Bridge","opts":[{"label":"Open","ours":"open","live":false},{"label":"Vanilla","ours":"vanilla","live":true},{"label":"Trigger-Dungeons","ours":"","live":false}],"kind":"pick"}},{"stub":"Win Condition","kind":"choice"}]}]}],
     "presets":[{"id":"default","name":"Default","tip":"d","order":0,"settings":{}},{"id":"easy","name":"Easy","tip":"e","order":10,"settings":{"open_forest":"open","open_kakariko":"open","bridge":"dungeons","bridge_rewards":3,"skip_ganon_trials":true}},
                {"id":"open_world","name":"Open world","tip":"o","order":20,"settings":{"open_forest":"open","bridge":"open"}}]}
    """;

    public static int Run(string[] a)
    {
        var dir = AppContext.BaseDirectory;
        // ((Triforce, 12-05) the Character page's apply runs two builds at once: the second waits for the first's line)
        for (var tries = 0; ; tries++)
        {
            try { File.AppendAllText(Path.Combine(dir, "ootrr-calls.txt"), string.Join("\u001f", a) + "\n"); break; }
            catch (IOException) when (tries < 50) { Thread.Sleep(20); }
        }
        string Arg(int i) => i < a.Length ? a[i] : "";
        switch (Arg(0))
        {
            case "settings-dump" when Arg(1) == "--decode":
                if (!Arg(2).StartsWith("OOTRR1-", StringComparison.Ordinal)) { Console.Error.WriteLine("error: format: settings string has a bad length or stray bits"); return 1; }
                Console.WriteLine("{\"settings\":{\"open_forest\":\"open\",\"bridge\":\"tokens\",\"made_up\":1,\"trials\":99},\"warnings\":[\"one setting was dropped\"]}");
                return 0;
            case "settings-dump":
                // ((Triforce, 12-05) a test's own dump beside the program: another OOTRR's schema)
                var own = Path.Combine(dir, "fake-schema.json");
                Console.WriteLine(File.Exists(own) ? File.ReadAllText(own) : Schema.Replace("\n", " "));
                return 0;
            case "generate":
            {
                var seed = Arg(2);
                if (seed == "fail") { Console.Error.WriteLine("warning: something"); Console.Error.WriteLine("error: no placement could be found"); return 1; }
                var settings = File.ReadAllText(Arg(1));
                if (System.Text.Json.Nodes.JsonNode.Parse(settings)?["bridge"]?.ToString() == "tokens")
                {
                    Console.Error.WriteLine("error: bridge is tokens, which this build cannot apply yet (only vanilla and dungeons work)");
                    return 1;
                }
                File.WriteAllText(Arg(3), "{\"format\":\"ootrr-seed\",\"version\":1,\"generator\":\"ootrr-core fake\",\"seed\":" + System.Text.Json.JsonSerializer.Serialize(seed) +
                                          ",\"settings\":\"OOTRR1-FAKE" + settings.Length + "\",\"placements\":{}}");
                if (Arg(4) == "--spoiler") File.WriteAllText(Arg(5), "Spoiler of " + seed + "\n");
                Console.WriteLine("Chest shuffle slice, seed \"" + seed + "\"");
                Console.WriteLine("seed file: " + Arg(3));
                return 0;
            }
            case "build":
            {
                var seed = System.Text.Json.Nodes.JsonNode.Parse(File.ReadAllText(Arg(1)))?["seed"]?.ToString() ?? "";
                if (seed == "failbuild") { Console.Error.WriteLine("error: the seed's placements do not fit this game"); return 1; }
                var root = Path.Combine(Arg(3), Arg(4));
                Directory.CreateDirectory(Path.Combine(root, "romfs", "Event", "EventFlow"));
                Directory.CreateDirectory(Path.Combine(root, "exefs"));
                if (seed == "slow")
                {
                    // (a file it writes, held open as a real build's would be, while it waits to be stopped)
                    using var held = new FileStream(Path.Combine(root, "romfs", "held.bin"), FileMode.Create, FileAccess.Write, FileShare.None);
                    Console.WriteLine("Writing flows");
                    Thread.Sleep(30000);
                }
                Console.WriteLine("Writing flows");
                File.WriteAllText(Path.Combine(root, "romfs", "Event", "EventFlow", "Dm_Kokiri_0000.bfevfl.zs"), "flow of " + seed);
                File.WriteAllText(Path.Combine(root, "romfs", "Event", "x.txt"), "x");
                // ((Triforce, 12-05) --colors custom with --color-part: Tex always; "eyes" as 0.9.0 writes it (its copy of the iris map
                // in the colour, Player_Child, Player_Child_Op and Player_Adult pointed at it, "built for <age>" here to tell the
                // builds apart); any other part a file of its own for the age built)
                if (a.Contains("--colors"))
                {
                    Directory.CreateDirectory(Path.Combine(root, "romfs", "Tex"));
                    for (var i = 0; i + 1 < a.Length; i++)
                    {
                        if (a[i] != "--color-part") continue;
                        var (part, hex) = (a[i + 1].Split('=')[0], a[i + 1].Split('=')[1]);
                        if (part != "eyes") { File.WriteAllText(Path.Combine(root, "romfs", "Tex", "Fake_" + part + "_" + (Arg(4) == "child" ? "Child" : "Adult") + "_Alb.bntx.zs"), part); continue; }
                        var c = Convert.FromHexString(hex.TrimStart('#'));
                        File.WriteAllBytes(Path.Combine(root, "romfs", "Tex", LinkColors.EyeCopy + ".bntx.zs"),
                            CharFiles.Zst(CharFiles.Bntx(LinkColors.EyeCopy, 16, 16, 0x0b06, 1, (_, _, _) => (c[0], c[1], c[2]))));
                        Directory.CreateDirectory(Path.Combine(root, "romfs", "Model"));
                        foreach (var m in new[] { "Player_Child.Player_Child", "Player_Child_Op.Player_Child_Op", "Player_Adult.Player_Adult" })
                            File.WriteAllBytes(Path.Combine(root, "romfs", "Model", m + ".bfres.zs"), CharFiles.Zst(Encoding.ASCII.GetBytes("FRES fake " + m + ", built for " + Arg(4) + ": " + LinkColors.EyeCopy)));
                    }
                }
                // ((Triforce, 12-05) as OOTRR 0.9's build: the other mods that are on (not - _ or . in front, with a romfs) are
                // merged into the seed unless their mod.json says they are a seed (merged.txt lists them here); its own mod.json;
                // a zip of the mod beside it)
                var merged = Directory.GetDirectories(Arg(3)).Where(d => Path.GetFileName(d) != Arg(4) && !"-_.".Contains(Path.GetFileName(d)[0]) && Directory.Exists(Path.Combine(d, "romfs")))
                    .Where(d => !(File.Exists(Path.Combine(d, "mod.json")) && File.ReadAllText(Path.Combine(d, "mod.json")).Contains("OOTRR randomizer seed"))).Select(Path.GetFileName);
                File.WriteAllLines(Path.Combine(root, "merged.txt"), merged!);
                File.WriteAllText(Path.Combine(root, "mod.json"), "{\"id\":\"local/x\",\"name\":\"x\",\"version\":\"fake\",\"details\":\"OOTRR randomizer seed " + seed + ", built with OOTRR fake.\"}");
                File.WriteAllText(root + ".zip", "zip of the mod");
                Console.WriteLine("changed 3 of 4 placed chests");
                return 0;
            }
        }
        Console.Error.WriteLine("error: unknown command " + Arg(0));
        return 2;
    }
}

static partial class Tests
{
    static RandoSchema TestSchema() => RandoSchema.Parse(FakeOotrr.Schema);

    // ---------------- the settings ----------------

    static void RandoSchemaRules()
    {
        var s = TestSchema();
        Equal(3, s.Groups.Count, "groups");
        Equal("OOTRR1-", s.StringPrefix, "the settings strings' prefix");
        Equal(3, s.Presets.Count, "presets");
        var d = s.Defaults();
        Equal("closed", d["open_forest"]!.ToString(), "a choice's default");
        Equal(0, s.ForOotrr(d).Count, "the defaults: nothing to tell OOTRR");

        // (dependencies: is, not, in; a held value; hidden)
        var kak = s.Find("open_kakariko")!;
        Equal(RandoState.Held, s.StateOf(kak, d), "the gate is held while the forest is closed");
        d["open_kakariko"] = "open";
        Equal("closed", s.Effective(d)["open_kakariko"]!.ToString(), "a held setting takes its held value");
        Equal(0, s.ForOotrr(d).Count, "a held value that is the default is not told");
        d["open_forest"] = "open";
        Equal(RandoState.Open, s.StateOf(kak, d), "open forest: the gate opens up");
        Equal("open", s.ForOotrr(d)["open_kakariko"]!.ToString(), "and its value goes to OOTRR");
        Equal(RandoState.Hidden, s.StateOf(s.Find("bridge_rewards")!, d), "a setting whose dependency fails, with no held value, is left out");
        d["bridge"] = "tokens";
        Equal(RandoState.Hidden, s.StateOf(s.Find("door_song")!, d), "not: tokens is one of the values it must not have");
        Equal(RandoState.Hidden, s.StateOf(s.Find("early_beds")!, d), "in: tokens is not one of its values");
        d["bridge"] = "dungeons";
        Equal(RandoState.Open, s.StateOf(s.Find("door_song")!, d), "not, met");
        Equal(RandoState.Open, s.StateOf(s.Find("early_beds")!, d), "in, met");

        // (values as each kind takes them)
        var fo = s.Find("open_forest")!;
        Check(RandoSchema.Clean(fo, JsonValue.Create("nope")) == null, "a choice that is not one is refused");
        Check(RandoSchema.Clean(s.Find("skip_ganon_trials")!, JsonValue.Create("true")) == null, "a toggle takes true or false only");
        var hp = s.Find("enemy_health")!;
        Equal("120", RandoSchema.Clean(hp, JsonNode.Parse("120"))!.ToJsonString(), "a number in range and step");
        Equal("120", RandoSchema.Clean(hp, JsonNode.Parse("120.0"))!.ToJsonString(), "a whole number written as 120.0");
        Check(RandoSchema.Clean(hp, JsonNode.Parse("125")) == null, "off its step");
        Check(RandoSchema.Clean(hp, JsonNode.Parse("510")) == null, "above its range");
        var multi = s.Find("starting_items")!;
        Equal("[\"ocarina\",\"bow\"]", RandoSchema.Clean(multi, JsonNode.Parse("[\"bow\",\"ocarina\",\"bow\"]"))!.ToJsonString(), "multi: in OOTRR's order, each once");
        Check(RandoSchema.Clean(multi, JsonNode.Parse("[\"bow\",\"sword\"]")) == null, "multi: an item it does not have is refused");
        var list = s.Find("disabled_locations")!;
        Check(RandoSchema.Clean(list, JsonNode.Parse("[\"a\",\"b\",\"c\"]")) == null, "a list longer than its most");
        Equal("Ocarina, Bow", RandoSchema.Show(multi, JsonNode.Parse("[\"ocarina\",\"bow\"]")), "multi shown by its labels");
        Equal("None", RandoSchema.Show(multi, new JsonArray()), "an empty multi");
        Equal("Ocarina, Bow and 2 more", RandoSchema.Show(multi, JsonNode.Parse("[\"ocarina\",\"bow\",\"hookshot\",\"hover_boots\"]")), "a long multi");
        Equal(100L, hp.Times, "a multiple's times");
        Equal("1.5\u00d7", RandoSchema.Show(hp, JsonNode.Parse("150")), "a multiple shown as one");
        Equal("1\u00d7", RandoSchema.Show(hp, JsonNode.Parse("100")), "a whole multiple");
        Equal("6", RandoSchema.Show(s.Find("trials")!, JsonNode.Parse("6")), "a plain number");

        // (max_by: no higher than another setting; a value above it comes down to it, and goes back up with it)
        var goal = s.Find("triforce_goal")!;
        d["triforce_count"] = 12;
        Equal(12L, s.MaxOf(goal, d), "max_by caps the most");
        Equal("12", s.Effective(d)["triforce_goal"]!.ToJsonString(), "the default 20, above 12: 12");
        Equal("12", s.ForOotrr(d)["triforce_goal"]!.ToJsonString(), "and that is what OOTRR is told");
        d["triforce_count"] = 40;
        Equal("20", s.Effective(d)["triforce_goal"]!.ToJsonString(), "the value kept, once the other is higher again");
        Equal(120L, RandoSchema.Snap(hp, 125), "a number brought onto its step, down");
        Equal(50L, RandoSchema.Snap(hp, 40), "never below its least");

        // (presets and a saved map read back)
        var easy = s.WithPreset("easy");
        Equal("easy", s.PresetOf(easy), "a preset's values are that preset");
        Equal("default", s.PresetOf(s.Defaults()), "the defaults are Default");
        easy["trials"] = 3;   // (a setting that is hidden under easy: held values decide, so it is still Easy)
        Equal("easy", s.PresetOf(easy), "a change that the preset hides does not leave it");
        easy["open_forest"] = "closed";
        Equal(null, s.PresetOf(easy), "a change it shows: Custom");
        var adopted = s.Adopt(JsonNode.Parse("{\"open_forest\":\"open\",\"not_there\":1,\"trials\":99,\"open_door_of_time\":true}") as JsonObject);
        Equal("open", adopted["open_forest"]!.ToString(), "a saved value kept");
        Equal("6", adopted["trials"]!.ToJsonString(), "a saved value it would refuse: the default");
        Check(!adopted.ContainsKey("not_there"), "a setting it does not know is dropped");
        Check(!s.ForOotrr(adopted).ContainsKey("open_door_of_time"), "a legacy setting is never told");
        Throws<FormatException>(() => RandoSchema.Parse("{\"groups\":[]}"), "a dump without settings");

        // (an option OOTRR's menu marks as not live: refused, and a preset that asks for it gets the default there, said)
        var bridge = s.Find("bridge")!;
        Check(!bridge.IsLive("open") && bridge.IsLive("vanilla") && bridge.IsLive("dungeons"), "the menu's live flags (an option with no value of OOTRR's is no choice)");
        Check(RandoSchema.Clean(bridge, JsonValue.Create("open")) == null, "a value the build cannot apply yet is refused");
        var ow = s.WithPreset("open_world");
        Equal("vanilla", ow["bridge"]!.ToString(), "the preset's not-live value: the default");
        Equal("open", ow["open_forest"]!.ToString(), "its other values kept");
        var gaps = s.Gaps(s.Preset("open_world")!.Settings);
        Check(gaps.Count == 1 && gaps[0] == ("Rainbow Bridge", "Open", "Vanilla"), "said: " + string.Join(";", gaps));

        // (OOTRR's refusals in the settings' own words)
        Equal("Rainbow Bridge is Open, which this build cannot apply yet (only Vanilla, Rewards and Tokens work)",
            Randomizer.Friendly(s, "bridge is open, which this build cannot apply yet (only vanilla, dungeons and tokens work)"), "a list of choices");
        Equal("Rainbow Bridge is Open, which this build cannot apply yet (only Vanilla works)",
            Randomizer.Friendly(s, "bridge is open, which this build cannot apply yet (only vanilla works)"), "one choice");
        Equal("something else entirely", Randomizer.Friendly(s, "something else entirely"), "a message it does not know stays");
    }

    static void RandoNames()
    {
        Equal("~Randomizer K7QW2MPA", Randomizer.FolderName("K7QW2MPA"), "a plain seed");
        Equal("~Randomizer my seed for Saturday", Randomizer.FolderName("  my_seed.for Saturday "), "space, _ and . become spaces");
        Equal("~Randomizer a-b-c", Randomizer.FolderName("a/b\\c"), "path characters cannot leave the folder");
        Equal("~Randomizer seed", Randomizer.FolderName("::"), "nothing left: seed");
        Check(Randomizer.FolderName(new string('x', 300)).Length <= 60, "a long seed is cut");
        Check(Randomizer.FolderName("../../x").IndexOf("..", StringComparison.Ordinal) < 0, "no .. in a name");
        var root = NewRoot("rando-names");
        Directory.CreateDirectory(Path.Combine(root, "-Randomizer x"));
        Equal("Randomizer x 2", Randomizer.FreeName(root, "Randomizer x"), "a name an off folder has is taken");
        var r = Randomizer.RandomSeed();
        Check(r.Length == 8 && r.All(c => char.IsAsciiLetterUpper(c) || char.IsAsciiDigit(c)), "a random seed: eight letters and digits");
        var o = new Ootrr(Ctx(root));
        Equal("ootrr.exe", o.KeptName("OOTRR-0.8.2-windows-x64-portable/ootrr.exe"), "the program, one folder down");
        Equal("LICENSE", o.KeptName("OOTRR-0.8.2-windows-x64-portable/LICENSE"), "its licence");
        Equal(null, o.KeptName("OOTRR/../ootrr.exe"), "a name that climbs out");
        Equal(null, o.KeptName("a/b/c/ootrr.exe"), "too deep");
        Equal(null, o.KeptName("OOTRR/evil.dll"), "anything else");
        Equal("The randomizer stopped: no placement could be found", Ootrr.ErrorOf(new OotrrRun(1, "", "warning: x\nerror: no placement could be found\n")), "an error line, warnings skipped");
    }

    // ---------------- installing ----------------

    static byte[] TarGz(params (string Name, string Text)[] files)
    {
        using var m = new MemoryStream();
        using (var gz = new GZipStream(m, CompressionLevel.Fastest, true))
        using (var tar = new TarWriter(gz, TarEntryFormat.Pax, true))
            foreach (var (name, text) in files)
                tar.WriteEntry(new PaxTarEntry(TarEntryType.RegularFile, name) { DataStream = new MemoryStream(Encoding.UTF8.GetBytes(text)) });
        return m.ToArray();
    }

    static async Task RandoInstall()
    {
        using var server = new FakeServer();
        var root = NewRoot("rando-install");
        var ctx = Ctx(root, env: new() { ["TRIFORCE_OOTRR_URL"] = server.Url + "/rel" });
        using var http = Downloader.CreateHttp();

        // (a zip as the Windows release is: one folder, the program and its papers; plus names that must not come out)
        var exe = ctx.IsWindows ? "ootrr.exe" : "ootrr";
        var zip = Zip(("OOTRR-0.8.2-windows-x64-portable/" + exe, "PROGRAM"), ("OOTRR-0.8.2-windows-x64-portable/LICENSE", "GPL"),
            ("OOTRR-0.8.2-windows-x64-portable/README.md", "readme"), ("../outside.txt", "no"), ("../" + exe, "CLIMBED"), ("x/../../" + exe, "CLIMBED"),
            ("OOTRR-0.8.2-windows-x64-portable/data/cache.bin", "no"));
        var f = new OotrrFile("OOTRR-test.zip", zip.Length, Convert.ToHexStringLower(SHA256.HashData(zip)));
        server.Add("/rel/OOTRR-test.zip", zip);
        var o = new Ootrr(ctx, null, f);
        {
            Check(!o.Have, "nothing yet");
            await o.InstallAsync(http, null, CancellationToken.None);
            Check(o.Have, "installed");
            Equal("PROGRAM", File.ReadAllText(Path.Combine(o.Folder, exe)), "the program");
            Check(File.Exists(Path.Combine(o.Folder, "LICENSE")) && File.Exists(Path.Combine(o.Folder, "portable.txt")), "its licence, and portable.txt written");
            Check(!File.Exists(Path.Combine(root, "outside.txt")) && !File.Exists(Path.Combine(o.Folder, "cache.bin")), "nothing else came out");
            Check(!File.Exists(Path.Combine(Path.GetDirectoryName(o.Folder)!, exe)) && !File.Exists(Path.Combine(Path.GetDirectoryName(Path.GetDirectoryName(o.Folder)!)!, exe)),
                "a program named with .. lands nowhere: not above the folder");
            Check(!File.Exists(Path.Combine(ctx.DownloadsFolder, "ootrr", "OOTRR-test.zip")), "the download is deleted once unpacked");
            var seen = server.Requests;
            await o.InstallAsync(http, null, CancellationToken.None);
            Equal(seen, server.Requests, "installed: no second download");
            // (a program in the folder that is not the pinned release's is not run)
            Check(!new Ootrr(ctx, null, f with { Sha256 = new string('0', 64) }).Have, "another pin: not the program it expects");
            o.Remove();
            Check(!o.Have && !Directory.Exists(o.Folder), "removed");
        }

        // (a file whose hash is wrong: deleted, nothing unpacked)
        var bad = new OotrrFile("OOTRR-bad.zip", zip.Length, new string('a', 64));
        server.Add("/rel/OOTRR-bad.zip", zip);
        var ob = new Ootrr(ctx, null, bad);
        var e = await ThrowsAsync<OotrrException>(() => ob.InstallAsync(http, null, CancellationToken.None), "a wrong hash");
        Check(e.Message.Contains("SHA-256"), "it says why");
        Check(!File.Exists(Path.Combine(ctx.DownloadsFolder, "ootrr", "OOTRR-bad.zip")) && !ob.Have && !Directory.Exists(ob.Folder), "nothing kept");

        // (the Linux release, a .tar.gz: the program by its name on this system)
        var tgz = TarGz(("OOTRR-0.8.2-linux-x86_64/" + exe, "PROGRAM2"), ("OOTRR-0.8.2-linux-x86_64/NOTICE", "n"), ("OOTRR-0.8.2-linux-x86_64/install.sh", "no"));
        var ft = new OotrrFile("OOTRR-test.tar.gz", tgz.Length, Convert.ToHexStringLower(SHA256.HashData(tgz)));
        server.Add("/rel/OOTRR-test.tar.gz", tgz);
        var ot = new Ootrr(ctx, null, ft);
        await ot.InstallAsync(http, null, CancellationToken.None);
        Equal("PROGRAM2", File.ReadAllText(Path.Combine(ot.Folder, exe)), "the program out of the tar");
        Check(File.Exists(Path.Combine(ot.Folder, "NOTICE")) && !File.Exists(Path.Combine(ot.Folder, "install.sh")), "only the kept files");
    }

    // ---------------- seeds ----------------

    /// <summary>A test root with a built game folder (its romfs folders) and the stand-in OOTRR; the randomizer for it.</summary>
    static (TriforceContext Ctx, string Game, Randomizer R, string Calls) RandoSetup(string name)
    {
        var root = NewRoot(name);
        var tool = Path.Combine(root, "fake-ootrr");
        CopySelf(tool, "ootrr.exe");
        var game = Path.Combine(root, "game");
        foreach (var d in new[] { "Pack", "Banc", "Event", "System" }) Directory.CreateDirectory(Path.Combine(game, "romfs", d));
        var ctx = Ctx(root, env: new() { ["TRIFORCE_OOTRR_EXE"] = Path.Combine(tool, "ootrr.exe") });
        var mm = new ModManager(ctx) { GameRuns = _ => false };
        return (ctx, game, new Randomizer(ctx, null, mm), Path.Combine(tool, "ootrr-calls.txt"));
    }

    static async Task RandoSeeds()
    {
        var (ctx, game, r, calls) = RandoSetup("rando-seeds");
        var s = await r.SchemaAsync(CancellationToken.None);
        Equal(15, s.Settings.Count, "the settings, from the program's settings-dump");
        var values = s.WithPreset("easy");
        values["starting_items"] = JsonNode.Parse("[\"hookshot\"]");
        var lines = new List<string>();
        // (what a stopped build left: taken away by the next seed; never read by the game or listed)
        var left = Path.Combine(game, "mods", Randomizer.Making + "old1", "romfs", "Event");
        Directory.CreateDirectory(left);
        File.WriteAllText(Path.Combine(left, "half.txt"), "half");
        Check(r.Manager.ListGame(game).All(m => !m.Path.Contains(Randomizer.Making)), "a build folder is no mod");
        var made = await r.MakeAsync(game, s, values, "Saturday race!", new RandoCosmetics("grouped", "off", "random", false), lines.Add, CancellationToken.None, "Easy");
        Check(!Directory.EnumerateDirectories(Path.Combine(game, "mods"), Randomizer.Making + "*").Any(), "no build folder left, the old one taken away");
        Equal("Easy", made.Seed.Preset, "the preset it went by, kept");
        var folder = Path.Combine(game, "mods", "~Randomizer Saturday race!");
        Equal(folder, made.Seed.Mod.Path, "the seed's folder");
        Check(made.Seed.Mod.On, "on");
        Equal("flow of Saturday race!", File.ReadAllText(Path.Combine(folder, "romfs", "Event", "EventFlow", "Dm_Kokiri_0000.bfevfl.zs")), "the seed's game files");
        Check(!Directory.Exists(Path.Combine(folder, "exefs")), "the build's empty exefs is not kept");
        Check(File.Exists(made.Seed.SeedFile) && File.ReadAllText(made.Seed.Spoiler) == "Spoiler of Saturday race!\n", "the seed file and spoiler beside it");
        Equal("OOTRR1-FAKE", made.Seed.Settings.Substring(0, 11), "the settings string, from the seed file");
        var sent = JsonNode.Parse(File.ReadAllText(Path.Combine(made.Seed.Files, "settings.json")))!.AsObject();
        Equal("open", sent["open_forest"]!.ToString(), "the preset's values went to generate");
        Equal("[\"hookshot\"]", sent["starting_items"]!.ToJsonString(), "and the changed one");
        Check(!sent.ContainsKey("trials") && !sent.ContainsKey("triforce_count"), "only what differs from the defaults");
        Check(lines.Contains("Placing the items") && lines.Contains("changed 3 of 4 placed chests"), "progress lines, the program's own among them");
        var build = File.ReadAllLines(calls).Select(l => l.Split('\u001f')).Last(a => a[0] == "build");
        Equal(Path.Combine(game, "romfs"), build[2], "built from the game folder's romfs");
        Equal(Path.Combine(game, "mods"), build[3], "into its mods folder");
        Check(build[4].StartsWith(Randomizer.Making, StringComparison.Ordinal), "under a hidden name first: " + build[4]);
        var opt = string.Join(" ", build.Skip(5));
        Check(opt.Contains("--host nx2navi") && opt.Contains("--music grouped") && opt.Contains("--colors random") && opt.Contains("--no-title-logo"), "host and cosmetics: " + opt);
        Equal("Randomizer · Saturday race!", ModManager.ReadInfo(folder)!.Name, "its name on the Mods page");
        Check(!Directory.Exists(Path.Combine(ctx.Home, "randomizer", "work")) || !Directory.EnumerateFileSystemEntries(Path.Combine(ctx.Home, "randomizer", "work")).Any(), "the work folder is cleaned");

        // ((Triforce, 12-05) OOTRR 0.9's zip of the mod, written beside it in the mods folder: taken away)
        Check(!Directory.EnumerateFiles(Path.Combine(game, "mods")).Any(), "no zip (or anything else) left beside the seed: " + string.Join(", ", Directory.EnumerateFiles(Path.Combine(game, "mods"))));
        Equal("OOTRR " + Ootrr.Builtin, ModManager.ReadInfo(folder)!.Author, "the OOTRR in use, as its author");
        Equal(Ootrr.Builtin, made.Seed.Version, "and as the version the seed keeps");
        // (a seed made with an older OOTRR has no mod.json: OOTRR 0.9 would merge it, on, into the next seed. It gets one first)
        File.Delete(Path.Combine(folder, "mod.json"));

        // (a second seed: on, the first off; the same seed again gets a folder of its own)
        var second = await r.MakeAsync(game, s, s.Defaults(), "Saturday race!", new RandoCosmetics(), null, CancellationToken.None);
        Equal("~Randomizer Saturday race! 2", second.Seed.Mod.Name, "the same seed's second folder");
        Equal("", File.ReadAllText(Path.Combine(second.Seed.Mod.Path, "merged.txt")).Trim(), "the seed that was on is not merged into the new one");
        Check(File.ReadAllText(Path.Combine(game, "mods", "-~Randomizer Saturday race!", "mod.json")).Contains(Randomizer.SeedDetails), "the older seed marked as a seed, in OOTRR's words");
        var seeds = r.Seeds(game);
        Equal(2, seeds.Count, "two seeds");
        Equal(1, seeds.Count(x => x.Mod.On), "one on");
        Check(seeds.Single(x => x.Mod.On).Mod.Name == "~Randomizer Saturday race! 2", "the new one");
        Check(Directory.Exists(Path.Combine(game, "mods", "-~Randomizer Saturday race!")), "the first switched off by its folder's name");
        r.Use(game, seeds.Single(x => !x.Mod.On));
        Equal("~Randomizer Saturday race!", r.Seeds(game).Single(x => x.Mod.On).Mod.Name, "Use: that one on, the other off");
        r.Off(game);
        Check(r.Seeds(game).All(x => !x.Mod.On), "Off: every seed off");
        r.Remove(game, r.Seeds(game).First(x => x.Mod.Name == "~Randomizer Saturday race! 2"));
        Equal(1, r.Seeds(game).Count, "removed");
        Check(Directory.EnumerateDirectories(Path.Combine(game, "mods", Mods.Removed)).Any(), "into mods\\.removed");

        // (another mod that is on and carries one of the seed's files: the seed sorts after it and wins, unnumbered names after
        // "Randomizer" included (11-30, ticket 1576351134820470917: "Song of Time Age Swap" took the seed's event tables, its
        // chests stayed shut)
        r.Use(game, r.Seeds(game).Single());
        var other = Path.Combine(game, "mods", "Song of Time Age Swap", "romfs", "RSDB");
        Directory.CreateDirectory(other);
        File.WriteAllText(Path.Combine(other, "EventSetting.Product.111.rstbl.byml.zs"), "other");
        var seedRsdb = Path.Combine(r.Seeds(game).Single().Mod.Path, "romfs", "RSDB");
        Directory.CreateDirectory(seedRsdb);
        File.WriteAllText(Path.Combine(seedRsdb, "EventSetting.Product.111.rstbl.byml.zs"), "seed's");
        var shared = r.Shared(game, r.Seeds(game).Single().Mod.Rel);
        Check(shared.Count == 1 && shared[0].Name == "Song of Time Age Swap" && !shared[0].Wins, "the seed wins its event table: " + string.Join(";", shared));
        Equal("seed's", File.ReadAllText(r.Manager.RomfsFile(game, "RSDB/EventSetting.Product.111.rstbl.byml.zs")!), "the file the game takes is the seed's");
        // (a mod whose name sorts after ~ still can: that is said)
        var after = Path.Combine(game, "mods", "Über grass", "romfs", "Event", "EventFlow");
        Directory.CreateDirectory(after);
        File.WriteAllText(Path.Combine(after, "Dm_Kokiri_0000.bfevfl.zs"), "other");
        shared = r.Shared(game, r.Seeds(game).Single().Mod.Rel);
        Check(shared.Any(x => x.Name == "Über grass" && x.Wins), "the other mod that wins a file");
        Directory.Delete(Path.Combine(game, "mods", "Über grass"), true);
        Directory.Delete(Path.Combine(game, "mods", "Song of Time Age Swap"), true);

        // (a seed made before 11-30, "Randomizer <seed>": switched on, it gets the ~; one numbered on the Mods page keeps its place)
        Equal("~Randomizer Old", Randomizer.OnName("-Randomizer Old"), "an old seed's folder");
        Equal(null, Randomizer.OnName("-~Randomizer New"), "a new one keeps its name");
        Equal(null, Randomizer.OnName("-04-Randomizer Ordered"), "a numbered one keeps its name");
        Equal(null, Randomizer.OnName("-Tall grass"), "not a seed's name");
        var oldSeed = Path.Combine(game, "mods", "-Randomizer Old");
        Directory.CreateDirectory(Path.Combine(oldSeed, "romfs", "Event"));
        File.WriteAllText(Path.Combine(oldSeed, "romfs", "Event", "x.zs"), "old");
        File.WriteAllText(Path.Combine(oldSeed, Randomizer.Marker), "{\"seed\":\"Old\"}");
        var onOld = r.Use(game, r.Seeds(game).Single(x => x.Seed == "Old"));
        Equal(Path.Combine(game, "mods", "~Randomizer Old"), onOld, "the old seed switched on under the ~ name");
        Check(r.Seeds(game).Single(x => x.Mod.On).Seed == "Old", "and it is the one on");
        r.Use(game, r.Seeds(game).Single(x => x.Seed != "Old"));
        r.Remove(game, r.Seeds(game).Single(x => x.Seed == "Old"));

        // (a seed whose other seed cannot be switched off: it is made, and stays off; never two seeds on)
        var onNow = r.Seeds(game).Single(x => x.Mod.On);
        Directory.CreateDirectory(Path.Combine(game, "mods", "-" + onNow.Mod.Folder));   // (where switching it off would rename it to)
        var stuck = await ThrowsAsync<OotrrException>(() => r.MakeAsync(game, s, s.Defaults(), "Sunday", new RandoCosmetics(), null, CancellationToken.None), "the other seed cannot be switched off");
        Check(stuck.Message.StartsWith("Seed Sunday is made, but it stays off: ", StringComparison.Ordinal), "said: " + stuck.Message);
        Equal(1, r.Seeds(game).Count(x => x.Mod.On), "still one seed on");
        Check(r.Seeds(game).Single(x => x.Seed == "Sunday") is { Mod.On: false } sunday && sunday.Mod.Folder == "-~Randomizer Sunday", "the new one is there, off");
        Directory.Delete(Path.Combine(game, "mods", "-" + onNow.Mod.Folder));
        r.Use(game, r.Seeds(game).Single(x => x.Seed == "Sunday"));
        Check(r.Seeds(game).Single(x => x.Mod.On).Seed == "Sunday", "and can be switched on once that is fixed");

        // (a seed's file is anyone's to write: its cosmetics are only ever the known ones, its texts kept short)
        var marker = Path.Combine(r.Seeds(game).Single(x => x.Seed == "Sunday").Mod.Path, Randomizer.Marker);
        File.WriteAllText(marker, "{\"seed\":\"Sunday\",\"music\":\"<img src=x onerror=alert(1)>\",\"colors\":\"random\",\"preset\":\"" + new string('p', 500) + "\"}");
        var junk = r.Seeds(game).Single(x => x.Seed == "Sunday");
        Equal("off", junk.Cosmetics.Music, "an unknown music value: off");
        Equal("random", junk.Cosmetics.Colors, "a known one kept");
        Check(junk.Preset.Length <= 80, "a long preset name cut");
        File.WriteAllText(marker, "[\"not an object\"]");
        Check(r.Seeds(game).All(x => x.Seed != "Sunday"), "a seed file that is no object: not listed as a seed");

        // (the kept choices)
        r.SaveChoices(new RandoChoices { Values = s.ForOotrr(values), Seed = "abc", Cosmetics = new RandoCosmetics("anywhere", "grouped", "random", false) });
        var back = r.LoadChoices();
        Equal("abc", back.Seed, "the seed text kept");
        Equal(new RandoCosmetics("anywhere", "grouped", "random", false), back.Cosmetics, "the cosmetics kept");
        Equal("open", s.Adopt(back.Values)["open_forest"]!.ToString(), "the values kept");
        var choices = Path.Combine(ctx.Home, Randomizer.WorkFolder, "choices.json");
        Check(File.Exists(choices), "kept in the launcher's randomizer folder (which the uninstall takes away)");
        foreach (var bad in new[] { "[1,2]", "\"text\"", "5", "{\"cosmetics\":[1],\"seed\":5,\"values\":\"x\"}", "{\"seed\":\"two\\nlines\"}", "{broken" })
        {
            File.WriteAllText(choices, bad);
            var b = r.LoadChoices();
            Check(b.Seed == "" && b.Values == null && b.Cosmetics == new RandoCosmetics(), "a choices file that is not one: the defaults (" + bad + ")");
        }
        Check(Uninstaller.OwnFolders.Contains(Randomizer.WorkFolder), "the uninstall takes the randomizer's folder away");
    }

    static async Task RandoFailures()
    {
        var (_, game, r, _) = RandoSetup("rando-fail");
        var s = await r.SchemaAsync(CancellationToken.None);
        var e = await ThrowsAsync<OotrrException>(() => r.MakeAsync(game, s, s.Defaults(), "fail", new RandoCosmetics(), null, CancellationToken.None), "generate fails");
        Equal("The randomizer stopped: no placement could be found", e.Message, "OOTRR's own error");
        Check(!Directory.Exists(Path.Combine(game, "mods", Randomizer.FolderName("fail"))), "no folder left");

        // (stopped while the build writes, a file of its own held open: the program is gone before its folder is taken away)
        using (var cts = new CancellationTokenSource(TimeSpan.FromSeconds(60)))
            await ThrowsAsync<OperationCanceledException>(() => r.MakeAsync(game, s, s.Defaults(), "slow", new RandoCosmetics(), l => { if (l == "Writing flows") cts.Cancel(); }, cts.Token), "stopped part way");
        Check(!Directory.Exists(Path.Combine(game, "mods", Randomizer.FolderName("slow"))) && !Directory.Exists(Path.Combine(game, "mods", "-" + Randomizer.FolderName("slow"))), "a stopped build leaves no half-made seed");
        Check(!Directory.EnumerateDirectories(Path.Combine(game, "mods"), Randomizer.Making + "*").Any(), "nor its build folder (the file it held let go)");
        await ThrowsAsync<OotrrException>(() => r.MakeAsync(game, s, s.Defaults(), "two\nlines", new RandoCosmetics(), null, CancellationToken.None), "a line break in a seed");
        await ThrowsAsync<OotrrException>(() => r.MakeAsync(game, s, s.Defaults(), new string('x', Randomizer.MaxSeed + 1), new RandoCosmetics(), null, CancellationToken.None), "a seed too long");
        var full = Ctx(Path.GetDirectoryName(game)!, env: new() { ["TRIFORCE_OOTRR_EXE"] = r.Tool.Exe });
        full.FreeBytes = _ => 10L << 20;
        var cramped = new Randomizer(full, null, new ModManager(full) { GameRuns = _ => false });
        var room = await ThrowsAsync<OotrrException>(() => cramped.MakeAsync(game, s, s.Defaults(), "room", new RandoCosmetics(), null, CancellationToken.None), "a disk without room");
        Check(room.Message.Length > 0 && !Directory.Exists(Path.Combine(game, "mods", Randomizer.FolderName("room"))), "refused before anything is written: " + room.Message);

        // (the check before a seed: what OOTRR refuses, in the settings' words; nothing written in the mods folder)
        var refused = s.Defaults();
        refused["bridge"] = "tokens";
        Equal("Rainbow Bridge is Tokens, which this build cannot apply yet (only Vanilla and Rewards work)", await r.CheckAsync(s, refused, CancellationToken.None), "refused");
        Equal(null, await r.CheckAsync(s, s.Defaults(), CancellationToken.None), "the defaults can be made");
        Check(!Directory.Exists(Path.Combine(game, "mods")) || !Directory.EnumerateFileSystemEntries(Path.Combine(game, "mods")).Any(), "the check writes no seed");

        // (a program that cannot be started is no answer about the settings: it throws, and is asked again next time)
        var notYet = Path.Combine(Path.GetDirectoryName(game)!, "not-yet", "ootrr.exe");
        var nctx = Ctx(Path.GetDirectoryName(game)!, env: new() { ["TRIFORCE_OOTRR_EXE"] = notYet });
        var nr = new Randomizer(nctx, null, new ModManager(nctx) { GameRuns = _ => false });
        var gone = await ThrowsAsync<OotrrException>(() => nr.CheckAsync(s, refused, CancellationToken.None), "no program");
        Check(gone.Exit == null, "not a refusal of OOTRR's");
        Directory.CreateDirectory(Path.GetDirectoryName(notYet)!);
        File.WriteAllText(notYet, "not a program");
        var bad = await ThrowsAsync<OotrrException>(() => nr.CheckAsync(s, refused, CancellationToken.None), "a program that cannot be started");
        Check(bad.Exit == null && bad.Message.StartsWith("The randomizer could not be started", StringComparison.Ordinal), "said: " + bad.Message);
        CopySelf(Path.GetDirectoryName(notYet)!, "ootrr.exe");
        Equal("Rainbow Bridge is Tokens, which this build cannot apply yet (only Vanilla and Rewards work)", await nr.CheckAsync(s, refused, CancellationToken.None), "asked again: OOTRR's answer");

        var (values, warnings) = await r.DecodeAsync(s, "OOTRR1-ABC", CancellationToken.None);
        Equal("tokens", values["bridge"]!.ToString(), "a settings string read by OOTRR");
        Equal("6", values["trials"]!.ToJsonString(), "a value it would refuse: the default");
        Equal(2, warnings.Count, "its warning, and the value it would refuse: " + string.Join(" | ", warnings));
        Check(warnings[1].StartsWith("Trials: 99 cannot be used", StringComparison.Ordinal), "which one");
        await ThrowsAsync<OotrrException>(() => r.DecodeAsync(s, "hello there", CancellationToken.None), "not a settings string");
        var nope = await ThrowsAsync<OotrrException>(() => r.DecodeAsync(s, "NOPE", CancellationToken.None), "OOTRR refuses it");
        // ((Triforce, 12-05) a string OOTRR will not read (often one from another OOTRR version): said so, with its words)
        Check(nope.Message.StartsWith("OOTRR " + Ootrr.Builtin + " could not read that settings string (format: settings string has a bad length or stray bits)", StringComparison.Ordinal) &&
              nope.Message.Contains("another OOTRR version", StringComparison.Ordinal), "said: " + nope.Message);

        var mm = new ModManager(Ctx(Path.GetDirectoryName(game)!)) { GameRuns = _ => true };
        var running = new Randomizer(Ctx(Path.GetDirectoryName(game)!, env: new() { ["TRIFORCE_OOTRR_EXE"] = r.Tool.Exe }), null, mm);
        await ThrowsAsync<OotrrException>(() => running.MakeAsync(game, s, s.Defaults(), "x", new RandoCosmetics(), null, CancellationToken.None), "the game runs");
        Directory.Delete(Path.Combine(game, "romfs", "Banc"));
        var e2 = await ThrowsAsync<OotrrException>(() => r.MakeAsync(game, s, s.Defaults(), "x", new RandoCosmetics(), null, CancellationToken.None), "no complete romfs");
        Check(e2.Message.Contains("romfs"), "it says so");
    }

    // ---------------- (NetPlay) a lobby's seed ----------------

    /// <summary>((NetPlay) A lobby's seed file as the game saves it in its folder: OOTRR 0.9's seed.ootrr, as it travels.</summary>
    static string LobbyFile(string game, string seed, string generator = "ootrr-core 0.9.0", string name = "netplay_seed.ootrr")
    {
        var file = Path.Combine(game, name);
        File.WriteAllText(file, new JsonObject
        {
            ["format"] = "ootrr-seed", ["version"] = 1, ["generator"] = generator, ["seed"] = seed,
            ["settings"] = "OOTRR1-EYAQCJYBAEZQCAKOAEBGSAIAQ4AQCAFTPI", ["game"] = "oot-remake:4d51612e6228acca",
            ["placements"] = new JsonObject { ["Bottom of the Well Back Left Bombable Chest"] = "Arrows (5)", ["Kokiri Sword Chest"] = "Bombchus (10)" },
            ["checksum"] = new string('7', 64),
        }.ToJsonString());
        return file;
    }

    /// <summary>((NetPlay) netplay_seed_result.txt, as the game reads it at its next start.</summary>
    static string ResultLine(string game) => File.ReadAllText(Path.Combine(game, Randomizer.NetPlayResult));

    static async Task RandoNetPlay()
    {
        var (ctx, game, r, calls) = RandoSetup("rando-netplay");
        var s = await r.SchemaAsync(CancellationToken.None);
        var mods = Path.Combine(game, "mods");
        int Runs(string what) => File.ReadAllLines(calls).Count(l => l.StartsWith(what + "\u001f", StringComparison.Ordinal));
        string Listing() => string.Join("|", Directory.EnumerateFileSystemEntries(mods, "*", SearchOption.AllDirectories).Order(StringComparer.Ordinal));
        RandoSeed On() => r.Seeds(game).Single(x => x.Mod.On);

        // (the player's own seed, made on the page, on; the cosmetics the page keeps)
        await r.MakeAsync(game, s, s.Defaults(), "Mine", new RandoCosmetics(), null, CancellationToken.None, "Default");
        r.SaveChoices(new RandoChoices { Cosmetics = new RandoCosmetics("grouped", "off", "random", false) });

        // (the lobby's seed: built from its file alone, with this PC's OOTRR and the player's cosmetics; on, the player's own off)
        var file = LobbyFile(game, "Lobby race");
        var (generated, built) = (Runs("generate"), Runs("build"));
        var done = await r.ApplyAsync(game, file, null, CancellationToken.None);
        Equal(new RandoApplied(true, "Lobby race", "", false), done, "applied");
        var bytes = File.ReadAllBytes(Path.Combine(game, Randomizer.NetPlayResult));
        Equal("ok Lobby race\n", Encoding.UTF8.GetString(bytes), "the result for the game: ok and the seed, one line, LF");
        Check(bytes[0] == (byte)'o', "no BOM");
        Check(Runs("generate") == generated && Runs("build") == built + 1, "built, nothing generated");
        var opt = string.Join(" ", File.ReadAllLines(calls).Select(l => l.Split('\u001f')).Last(a => a[0] == "build").Skip(5));
        Check(opt.Contains("--host nx2navi") && opt.Contains("--music grouped") && opt.Contains("--sfx off") && opt.Contains("--colors random") && opt.Contains("--no-title-logo"),
            "the player's own cosmetics: " + opt);
        var lobby = On();
        Check(lobby.Seed == "Lobby race" && lobby.NetPlay, "the lobby's seed is the one on, marked as a lobby's");
        Equal(Path.Combine(mods, "~Randomizer Lobby race"), lobby.Mod.Path, "its folder");
        Equal(2, r.Seeds(game).Count, "the player's own kept, off");
        Check(File.ReadAllBytes(lobby.SeedFile).AsSpan().SequenceEqual(File.ReadAllBytes(file)), "the lobby's seed file kept as it came");
        Check(!File.Exists(lobby.Spoiler) && !File.Exists(Path.Combine(lobby.Files, "settings.json")), "no spoiler or settings.json: only the seed file travels");
        Equal("flow of Lobby race", File.ReadAllText(Path.Combine(lobby.Mod.Path, "romfs", "Event", "EventFlow", "Dm_Kokiri_0000.bfevfl.zs")), "built from it");
        Equal("OOTRR1-EYAQCJYBAEZQCAKOAEBGSAIAQ4AQCAFTPI", lobby.Settings, "its settings string");
        Equal(r.Tool.Version, lobby.Version, "this PC's OOTRR");
        Equal(new RandoCosmetics("grouped", "off", "random", false), lobby.Cosmetics, "the player's cosmetics");
        Equal("", lobby.Preset, "no preset");
        Check(lobby.Made is { } at && Math.Abs((DateTime.UtcNow - at.ToUniversalTime()).TotalMinutes) < 5, "made now");
        var marker = JsonNode.Parse(File.ReadAllText(Path.Combine(lobby.Mod.Path, Randomizer.Marker)))!.AsObject();
        Check(marker["netplay"] is JsonValue np && np.GetValue<bool>(), "\"netplay\": true in its marker");
        Equal("ootrr-core 0.9.0", marker["generator"]!.ToString(), "the generator its seed file names");
        Check(!File.ReadAllText(Path.Combine(r.Seeds(game).Single(x => x.Seed == "Mine").Mod.Path, Randomizer.Marker)).Contains("netplay"), "a seed made on the page: no netplay in its marker");
        Check(File.Exists(file), "the seed file left where the game put it");
        Check(!Directory.EnumerateFileSystemEntries(mods, Randomizer.Making + "*").Any() && !Directory.EnumerateFiles(mods).Any(), "no build folder or zip left");
        var work = Path.Combine(ctx.Home, Randomizer.WorkFolder, "work");
        Check(!Directory.Exists(work) || !Directory.EnumerateFileSystemEntries(work).Any(), "the work folder is cleaned");

        // (the same seed again, the player's own switched on meanwhile: on as it is, no build)
        r.Use(game, r.Seeds(game).Single(x => x.Seed == "Mine"));
        built = Runs("build");
        done = await r.ApplyAsync(game, file, null, CancellationToken.None);
        Check(done is { Ok: true, Seed: "Lobby race" } && Runs("build") == built, "the same seed: not built again: " + done);
        Check(On().Seed == "Lobby race" && r.Seeds(game).Count == 2, "on again, the player's own off, no second folder");
        Equal("ok Lobby race\n", ResultLine(game), "said");
        // (a seed made on the page, back as a lobby's (its first player's): the same file, on as it is)
        var back = Path.Combine(game, "back.ootrr");
        File.Copy(r.Seeds(game).Single(x => x.Seed == "Mine").SeedFile, back);
        done = await r.ApplyAsync(game, back, null, CancellationToken.None);
        Check(done is { Ok: true, Seed: "Mine" } && Runs("build") == built && On().Seed == "Mine", "the page's own seed, on without a build: " + done);

        // (files that are no seed: refused, why in the result's one line; nothing built, the mods folder as it was)
        var before = Listing();
        var bad = Path.Combine(game, "bad.ootrr");
        foreach (var (text, what) in new[]
        {
            ("{broken", "not JSON"), ("", "empty"), ("[1,2]", "not an object"),
            ("{\"format\":\"ootrr-spoiler\",\"seed\":\"a\",\"settings\":\"OOTRR1-A\"}", "another format"),
            ("{\"seed\":\"a\",\"settings\":\"OOTRR1-A\"}", "no format"),
            ("{\"format\":\"ootrr-seed\",\"seed\":\" \",\"settings\":\"OOTRR1-A\"}", "a blank seed"),
            ("{\"format\":\"ootrr-seed\",\"seed\":5,\"settings\":\"OOTRR1-A\"}", "a seed that is no text"),
            ("{\"format\":\"ootrr-seed\",\"seed\":\"two\\nlines\",\"settings\":\"OOTRR1-A\"}", "a line break in the seed"),
            ("{\"format\":\"ootrr-seed\",\"seed\":\"" + new string('x', Randomizer.MaxSeed + 1) + "\",\"settings\":\"OOTRR1-A\"}", "a seed too long"),
            ("{\"format\":\"ootrr-seed\",\"seed\":\"a\"}", "no settings string"),
            ("{\"format\":\"ootrr-seed\",\"seed\":\"a\",\"settings\":7}", "settings that are no text"),
            ("{\"format\":\"ootrr-seed\",\"seed\":\"a\",\"settings\":\"OOTRR1-A\",\"placements\":\"" + new string('x', Randomizer.MaxSeedFile) + "\"}", "more than 128 KB"),
        })
        {
            File.WriteAllText(bad, text);
            done = await r.ApplyAsync(game, bad, null, CancellationToken.None);
            var line = ResultLine(game);
            Check(!done.Ok && done.Why.Length > 0 && line == "failed " + done.Why + "\n", what + ": refused, said in one line: " + line.TrimEnd());
            Check(Runs("build") == built && Listing() == before && On().Seed == "Mine", what + ": nothing built or changed");
        }
        Equal("failed The lobby's seed file is 129 KB, more than a seed file can be (128 KB).\n", ResultLine(game), "the size said");
        done = await r.ApplyAsync(game, Path.Combine(game, "not-there.ootrr"), null, CancellationToken.None);
        Check(!done.Ok && ResultLine(game).StartsWith("failed The lobby's seed file is not there", StringComparison.Ordinal), "a file that is not there: " + ResultLine(game));

        // (the game still running when the wait ends: refused, said, nothing changed; the caller starts no game over it)
        var later = LobbyFile(game, "Later", name: "later.ootrr");
        var runs = new Randomizer(ctx, null, new ModManager(ctx) { GameRuns = _ => true }) { GameWait = TimeSpan.FromSeconds(1) };
        done = await runs.ApplyAsync(game, later, null, CancellationToken.None);
        Check(done is { Ok: false, GameRuns: true }, "the game still runs: " + done);
        Equal("failed Close the game first: it still ran 1 s after it handed the seed over.\n", ResultLine(game), "said");
        Check(Listing() == before && Runs("build") == built, "nothing changed while it runs");
        // (the game closing a moment after it handed the seed over: waited for, then the seed made)
        var asked = 0;
        var closing = new Randomizer(ctx, null, new ModManager(ctx) { GameRuns = _ => Interlocked.Increment(ref asked) <= 3 });
        done = await closing.ApplyAsync(game, later, null, CancellationToken.None);
        Check(done is { Ok: true, GameRuns: false } && asked > 3 && On().Seed == "Later", "made once the game had closed: " + done);

        // (OOTRR refusing to build a seed from another OOTRR version: its error and both versions said; nothing left, the seed on
        // stays on)
        before = Listing();
        built = Runs("build");
        done = await r.ApplyAsync(game, LobbyFile(game, "failbuild", "ootrr-core 9.9.9", "other.ootrr"), null, CancellationToken.None);
        Check(!done.Ok && done.Why.StartsWith("The randomizer stopped: the seed's placements do not fit this game", StringComparison.Ordinal)
              && done.Why.Contains("OOTRR 9.9.9", StringComparison.Ordinal) && done.Why.Contains("OOTRR " + r.Tool.Version, StringComparison.Ordinal), "OOTRR's error, and the versions: " + done.Why);
        Equal("failed " + done.Why + "\n", ResultLine(game), "in the result");
        Check(Runs("build") == built + 1 && Listing() == before && On().Seed == "Later", "tried; no folder left, the seed that was on stays on");

        // (one seed at a time: while a lobby's seed is made (the lock held), Make says so, the page's clean-up leaves the build
        // folders alone, and another lobby's seed waits, then says so)
        using (var held = new Randomizer(ctx).TryBusy())
        {
            Check(held != null, "the lock taken");
            var busy = await ThrowsAsync<OotrrException>(() => r.MakeAsync(game, s, s.Defaults(), "Busy", new RandoCosmetics(), null, CancellationToken.None), "Make while a lobby's seed is made");
            Check(busy.Message.StartsWith("A NetPlay lobby's seed is being made", StringComparison.Ordinal), "said: " + busy.Message);
            var theirs = Path.Combine(mods, Randomizer.Making + "theirs");
            Directory.CreateDirectory(theirs);
            r.LeftOvers(mods);
            Check(Directory.Exists(theirs), "the other build's folder stays");
            var waits = new Randomizer(ctx, null, new ModManager(ctx) { GameRuns = _ => false }) { BusyWait = TimeSpan.FromSeconds(1) };
            done = await waits.ApplyAsync(game, file, null, CancellationToken.None);
            Check(!done.Ok, "not on");
            Equal("failed Another seed was being made on this PC (the Randomizer page), and it was not done after 1 s.\n", ResultLine(game), "waited, then said");
        }
        r.LeftOvers(mods);
        Check(!Directory.EnumerateDirectories(mods, Randomizer.Making + "*").Any(), "once free, a stopped build's folder is taken away");
        done = await r.ApplyAsync(game, file, null, CancellationToken.None);
        Check(done.Ok && On().Seed == "Lobby race", "and the lobby's seed goes on: " + done);

        // (OOTRR not installed yet: installed first, as the page's Get the randomizer does. Here its program is no program: it is
        // installed, then the build cannot start it, which the result says)
        using var server = new FakeServer();
        var exe = ctx.IsWindows ? "ootrr.exe" : "ootrr";
        var zip = Zip(("OOTRR-test/" + exe, "PROGRAM"), ("OOTRR-test/LICENSE", "GPL"));
        var f = new OotrrFile("OOTRR-test.zip", zip.Length, Convert.ToHexStringLower(SHA256.HashData(zip)));
        server.Add("/rel/OOTRR-test.zip", zip);
        var ictx = Ctx(Path.GetDirectoryName(game)!, env: new() { ["TRIFORCE_OOTRR_URL"] = server.Url + "/rel" });
        var fresh = new Randomizer(ictx, new Ootrr(ictx, null, f), new ModManager(ictx) { GameRuns = _ => false });
        Check(!fresh.Tool.Have, "OOTRR not installed");
        done = await fresh.ApplyAsync(game, LobbyFile(game, "Fresh", name: "fresh.ootrr"), null, CancellationToken.None);
        Check(fresh.Tool.Installed && server.Seen.Contains("/rel/OOTRR-test.zip"), "downloaded and installed by the apply");
        Check(!done.Ok && done.Why.StartsWith("The randomizer could not be started", StringComparison.Ordinal), "then the build tried: " + done.Why);
        Equal("failed " + done.Why + "\n", ResultLine(game), "said");
        Equal("Lobby race", On().Seed, "the seed that was on stays on");
    }

    /// <summary>((NetPlay) The game's hand-over as it comes (Startup.Run with --rando-apply &lt;file&gt; --play &lt;dir&gt;), the game still
    /// closing and the launcher that started it open: no window and no lock, the seed made once the game is gone, the result
    /// written, the game started again as Play starts it (a stand-in: this program as Triforce.exe, a line in played.txt each
    /// start).</summary>
    static void RandoNetPlayStart()
    {
        var (_, game, r, _) = RandoSetup("rando-netplay-start");
        var root = Path.GetDirectoryName(game)!;
        TriforceContext Fresh() => Ctx(root, env: new() { ["TRIFORCE_OOTRR_EXE"] = r.Tool.Exe });
        var exe = Path.Combine(game, OperatingSystem.IsWindows() ? "Triforce.exe" : "triforce");
        CopySelf(game, Path.GetFileName(exe));
        if (!OperatingSystem.IsWindows()) File.WriteAllText(Path.Combine(game, "image.bin"), "");
        var played = Path.Combine(game, "played.txt");
        int Starts() { try { return File.ReadAllLines(played).Length; } catch (IOException) { return 0; } }
        void Started(int n, string what)
        {
            for (var sw = Stopwatch.StartNew(); Starts() < n && sw.Elapsed < TimeSpan.FromSeconds(30);) Thread.Sleep(100);
            Equal(n, Starts(), what);
        }

        var open = Startup.Run(Fresh(), Array.Empty<string>());
        try
        {
            Check(open.Lock is { Held: true }, "the launcher that started the game is open (it holds the install's lock)");
            var si = new ProcessStartInfo(exe) { UseShellExecute = false, WorkingDirectory = game };
            si.Environment["LOGICTESTS_GAME_MS"] = "2500";
            using (var closing = Process.Start(si)!)
            {
                Started(1, "the game runs");
                var file = LobbyFile(game, "Handed over");
                var start = Startup.Run(Fresh(), new[] { "--rando-apply", file, "--play", game });
                Check(start.Screen == StartScreen.Exit && start.Lock == null, "no window, no lock taken");
                Equal(0, start.ExitCode, "exit 0: the seed is on");
                Check(closing.HasExited, "made once the game had closed");
            }
            var log = File.ReadAllText(Fresh().Log.FilePath);
            Check(log.Contains("randomizer: netplay seed waits for the game to close", StringComparison.Ordinal) &&
                  log.Contains("randomizer: netplay seed: the game started again", StringComparison.Ordinal), "each step in the launcher's log: " + log);
            Equal("ok Handed over\n", ResultLine(game), "the result for the game");
            Check(r.Seeds(game).Single(x => x.Mod.On) is { Seed: "Handed over", NetPlay: true }, "the lobby's seed on");
            Started(2, "the game started again");
            Check(open.Lock is { Held: true }, "the open launcher's lock untouched");

            // (a file that is no seed: exit 1, why in the result, the game started again all the same, the seed on stays on)
            var bad = Path.Combine(game, "bad.ootrr");
            File.WriteAllText(bad, "{broken");
            var refused = Startup.Run(Fresh(), new[] { "--rando-apply", bad, "--play", game });
            Check(refused.Screen == StartScreen.Exit && refused.ExitCode == 1, "exit 1: not on");
            Check(ResultLine(game).StartsWith("failed The lobby's seed file is not a seed", StringComparison.Ordinal), "why: " + ResultLine(game));
            Started(3, "the game started again all the same");
            Equal("Handed over", r.Seeds(game).Single(x => x.Mod.On).Seed, "the seed that was on stays on");

            // (a --play folder that is not there, or none: the seed file's folder, and the seed only)
            var only = LobbyFile(game, "Seed only", name: "only.ootrr");
            Equal(0, Startup.Run(Fresh(), new[] { "--rando-apply", only, "--play", Path.Combine(root, "not-there") }).ExitCode, "a --play folder that is not there: made");
            Equal("Seed only", r.Seeds(game).Single(x => x.Mod.On).Seed, "in the seed file's folder");
            Equal(0, Startup.Run(Fresh(), new[] { "--rando-apply", Path.Combine(game, "netplay_seed.ootrr") }).ExitCode, "no --play: made");
            Equal("Handed over", r.Seeds(game).Single(x => x.Mod.On).Seed, "switched on again");
            Thread.Sleep(1500);
            Equal(3, Starts(), "and the game not started");
        }
        finally { open.Lock?.Dispose(); }
    }

    /// <summary>OOTRR_E2E=&lt;ootrr.exe&gt;|&lt;built game folder&gt;: the real program, a real seed built from the real romfs into a copy of
    /// the game folder's layout (its romfs read in place; nothing written in the game folder). Skipped without it.</summary>
    static async Task RandoRealOotrr()
    {
        var spec = Environment.GetEnvironmentVariable("OOTRR_E2E");
        if (string.IsNullOrEmpty(spec) || spec.Split('|') is not { Length: 2 } parts) { Console.WriteLine("      (skipped: OOTRR_E2E=<ootrr.exe>|<game folder> not set)"); return; }
        var root = NewRoot("rando-e2e");
        var game = Path.Combine(root, "game");
        Directory.CreateDirectory(game);
        // (the real romfs through a junction: read in place, never copied, never written)
        var link = Path.Combine(game, "romfs");
        if (OperatingSystem.IsWindows())
        {
            // (a junction: no rights needed, unlike a symbolic link)
            var si = new System.Diagnostics.ProcessStartInfo("cmd.exe") { UseShellExecute = false, CreateNoWindow = true };
            foreach (var a in new[] { "/c", "mklink", "/J", link, Path.Combine(parts[1], "romfs") }) si.ArgumentList.Add(a);
            using var p = System.Diagnostics.Process.Start(si)!;
            p.WaitForExit();
            Check(Directory.Exists(link), "the junction to the real romfs");
        }
        else Directory.CreateSymbolicLink(link, Path.Combine(parts[1], "romfs"));
        // (the link to the real romfs goes whatever happens: a folder cleaned later must never reach the game's files through it)
        try
        {
            var ctx = Ctx(root, env: new() { ["TRIFORCE_OOTRR_EXE"] = parts[0] });
            var r = new Randomizer(ctx, null, new ModManager(ctx) { GameRuns = _ => false });
            var s = await r.SchemaAsync(CancellationToken.None);
            Check(s.Settings.Count > 50 && s.Presets.Count > 0, "the real settings: " + s.Settings.Count);
            // (every preset of OOTRR's, as the launcher applies it, makes a seed the build takes)
            RandoMade? made = null;
            JsonObject values = s.Defaults();
            // (one the check refuses must fail the same way at Make, and leave nothing; one it passes must build)
            foreach (var p in s.Presets)
            {
                var v = s.WithPreset(p.Id);
                var gaps = s.Gaps(p.Settings);
                var says = await r.CheckAsync(s, v, CancellationToken.None);
                if (says != null)
                {
                    await ThrowsAsync<OotrrException>(() => r.MakeAsync(game, s, v, "triforce-e2e-" + p.Id, new RandoCosmetics(), null, CancellationToken.None), "Make refuses what the check refused");
                    Check(!r.Seeds(game).Any(x => x.Seed == "triforce-e2e-" + p.Id), "nothing left of it");
                    Console.WriteLine("      preset " + p.Id + ": refused by OOTRR " + r.Tool.Version + ": " + says);
                    continue;
                }
                values = v;
                made = await r.MakeAsync(game, s, v, "triforce-e2e-" + p.Id, new RandoCosmetics(), null, CancellationToken.None);
                Console.WriteLine("      preset " + p.Id + ": built" + (gaps.Count > 0 ? ", with the default for " + string.Join("; ", gaps) : ""));
            }
            Check(made != null, "a seed");
            Equal(1, r.Seeds(game).Count(x => x.Mod.On), "one seed on");
            var files = Directory.GetFiles(Path.Combine(made!.Seed.Mod.Path, "romfs"), "*", SearchOption.AllDirectories);
            Check(files.Length > 50, "the seed's game files: " + files.Length);
            Check(made.Seed.Settings.StartsWith(s.StringPrefix, StringComparison.Ordinal), "a real settings string: " + made.Seed.Settings);
            Check(new FileInfo(made.Seed.Spoiler).Length > 1000, "a real spoiler");
            var (decoded, _) = await r.DecodeAsync(s, made.Seed.Settings, CancellationToken.None);
            Equal(s.ForOotrr(values).ToJsonString(), s.ForOotrr(decoded).ToJsonString(), "the seed's settings string reads back as the settings it was made with");
            Console.WriteLine("      " + files.Length + " files, " + files.Sum(f => new FileInfo(f).Length) / (1 << 20) + " MB, settings " + made.Seed.Settings);
        }
        finally
        {
            try { if (Directory.Exists(link) && new DirectoryInfo(link).Attributes.HasFlag(FileAttributes.ReparsePoint)) Directory.Delete(link); }
            catch (Exception e) { Console.WriteLine("      the link to the real romfs could not be removed: " + link + " (" + e.Message + ")"); }
        }
    }

    // ---------------- ((Triforce, 12-05) OOTRR's own updates ----------------

    /// <summary>OOTRR 0.9.0's SHA256SUMS.txt, as its release carries it.</summary>
    const string Sums090 = """
    e113689ee7619a2aaf1c7b0f60e26e02f4fb2edeced2ac060de5ee5340e329b0  OOTRR-0.9.0-linux-amd64.deb
    cf19121c0fd55cf538c5e24b3170ec1d91a413dcf33925c67a46dcbf1d41e8e7  OOTRR-0.9.0-linux-x86_64.tar.gz
    98df28a659f2d626b7043c2ca84f7bdcf410d041adf045ba934c7abda2988cc7  OOTRR-0.9.0-macos-universal.pkg
    3bbf4adaf8c746592e28acfd32f15448830ead923f1e1a9c2a087e2face46f1d  OOTRR-0.9.0-windows-x64-portable.zip
    9009ea655487510e96e296cc8389087719b02cbb6a93329f311d1fec4d50a58a  OOTRR-0.9.0-windows-x64-setup.exe

    """;

    static OotrrAsset A(string name, long size = 100, string? sha = null) => new(name, size, sha);

    static Task RandoUpdateRules()
    {
        // (versions: number by number, a v in front taken; anything else is no version)
        Check(Ootrr.CompareVersions("0.10.0", "0.9.0") > 0, "0.10.0 is newer than 0.9.0 (numbers, not text)");
        Check(Ootrr.CompareVersions("0.9.0", "0.10.0") < 0, "and 0.9.0 older");
        Equal(0, Ootrr.CompareVersions("v0.9.0", "0.9.0"), "a v in front");
        Equal(0, Ootrr.CompareVersions("1.0", "1.0.0"), "1.0 is 1.0.0");
        Check(Ootrr.CompareVersions("0.9.1", "0.9.0") > 0 && Ootrr.CompareVersions("1.0.0", "0.99.99") > 0, "the first number that differs decides");
        foreach (var bad in new[] { "0.9.0-rc1", "nightly-123", "", "v", "0..9", "0.9.0.1.2", "../0.9" })
            Check(Ootrr.ParseVersion(bad) == null, "no version: " + bad);
        Check(Ootrr.CompareVersions("0.9.0", "nightly") > 0, "a version is newer than no version");
        Equal("0,10,0", string.Join(",", Ootrr.ParseVersion("v0.10.0")!), "the numbers");

        // (SHA256SUMS.txt as sha256sum writes it, OOTRR's own)
        var sums = OotrrUpdates.ParseSums(Sums090);
        Equal(5, sums.Count, "five files");
        Equal(Ootrr.Windows.Sha256, sums["OOTRR-0.9.0-windows-x64-portable.zip"], "the built-in Windows pin is its release's sum");
        Equal(Ootrr.Linux.Sha256, sums["OOTRR-0.9.0-linux-x86_64.tar.gz"], "and the Linux one");
        var odd = OotrrUpdates.ParseSums("# a comment\r\n" + new string('A', 64) + " *bin.zip\r\n" + new string('b', 64) + "  ./dot.zip\nnot a line\n" +
                                         new string('c', 64) + "  twice.zip\n" + new string('d', 64) + "  twice.zip\n" + new string('e', 63) + "  short.zip\n");
        Equal(new string('a', 64), odd["bin.zip"], "the binary mark, and upper case read as lower");
        Equal(new string('b', 64), odd["dot.zip"], "./ in front");
        Check(!odd.ContainsKey("twice.zip") && !odd.ContainsKey("short.zip") && odd.Count == 2, "a file with two sums, and a sum too short: left out");

        // (the file for each system, by its name)
        var assets = new[] { A("OOTRR-0.9.0-linux-amd64.deb"), A("OOTRR-0.9.0-linux-x86_64.tar.gz"), A("OOTRR-0.9.0-macos-universal.pkg"),
                             A("OOTRR-0.9.0-windows-x64-portable.zip"), A("OOTRR-0.9.0-windows-x64-setup.exe"), A("SHA256SUMS.txt") };
        Equal("OOTRR-0.9.0-windows-x64-portable.zip", OotrrUpdates.Pick(assets, true)?.Name, "Windows: the portable zip");
        Equal("OOTRR-0.9.0-linux-x86_64.tar.gz", OotrrUpdates.Pick(assets, false)?.Name, "Linux: the tar.gz");
        Equal("OOTRR-1.0.0-windows-x64.zip", OotrrUpdates.Pick(new[] { A("OOTRR-1.0.0-windows-x64-setup.exe"), A("OOTRR-1.0.0-windows-x64.zip") }, true)?.Name, "no portable zip: the plain one");
        Equal(null, OotrrUpdates.Pick(new[] { A("OOTRR-1.0.0-windows-x64-setup.exe"), A("OOTRR-1.0.0-linux-amd64.deb") }, true), "only an installer: none");
        Equal(null, OotrrUpdates.Pick(new[] { A("a-windows-x64-portable.zip"), A("b-windows-x64-portable.zip") }, true), "two that fit: none");
        Equal(null, OotrrUpdates.Pick(Array.Empty<OotrrAsset>(), false), "nothing");

        // (GitHub's answer: the tag, pre-release and draft, each file with its size and digest)
        var json = "{\"tag_name\":\"v0.10.0\",\"prerelease\":false,\"draft\":false,\"assets\":[{\"name\":\"OOTRR-0.10.0-windows-x64-portable.zip\",\"size\":6407550," +
                   "\"digest\":\"sha256:" + new string('F', 64) + "\",\"uploader\":{\"login\":\"x\"}},{\"name\":\"../evil.zip\",\"size\":1},{\"name\":\"OOTRR-0.10.0-linux-x86_64.tar.gz\",\"size\":5}]}";
        var rel = OotrrUpdates.ParseRelease(json)!;
        Equal("0.10.0", rel.Version, "the version, from the tag");
        Equal("v0.10.0", rel.Tag, "the tag");
        Check(!rel.Prerelease, "a release");
        Equal(2, rel.Assets.Count, "its files (a name with a path left out)");
        Equal(new string('f', 64), rel.Assets[0].Sha256, "GitHub's digest");
        Equal(6407550L, rel.Assets[0].Size, "its size");
        Equal(null, rel.Assets[1].Sha256, "no digest");
        Check(OotrrUpdates.ParseRelease(json.Replace("\"prerelease\":false", "\"prerelease\":true"))!.Prerelease, "a pre-release");
        Check(OotrrUpdates.ParseRelease(json.Replace("\"draft\":false", "\"draft\":true"))!.Prerelease, "a draft counts as one");
        Equal(null, OotrrUpdates.ParseRelease(json.Replace("v0.10.0", "nightly-2026-12-04")), "a tag that is no version");
        Equal(null, OotrrUpdates.ParseRelease("{\"message\":\"Not Found\"}"), "no release");
        Equal(null, OotrrUpdates.ParseRelease("<html>"), "not JSON");
        Equal("0.10.0", OotrrUpdates.Newer(rel, "0.9.0")?.Version, "newer than the one in use: offered");
        Equal(null, OotrrUpdates.Newer(rel, "0.10.0"), "the same: not offered");
        Equal(null, OotrrUpdates.Newer(rel, "0.11.0"), "older: not offered");
        Equal(null, OotrrUpdates.Newer(rel with { Prerelease = true }, "0.9.0"), "a pre-release: never offered");

        // (the kept line: read back, or nothing)
        var pin = new OotrrPin("0.10.0", "v0.10.0", new OotrrFile("OOTRR-0.10.0-windows-x64-portable.zip", 6407550, new string('a', 64)));
        Equal(pin, OotrrPin.Parse(pin.ToSetting()), "kept and read back");
        foreach (var bad in new[] { "", "0.10.0", pin.ToSetting().Replace("6407550", "-1"), pin.ToSetting().Replace("0.10.0|v0.10.0", "x|vx"),
                                    pin.ToSetting().Replace("|v0.10.0|", "|v0.11.0|"), pin.ToSetting().Replace("OOTRR-0.10.0", "../OOTRR"), pin.ToSetting() + "|more" })
            Check(OotrrPin.Parse(bad) == null, "not a kept release: " + bad);
        return Task.CompletedTask;
    }

    /// <summary>A fake OOTRR release on the test server: its zip (the program and its papers, one folder down) for Windows, its
    /// tar.gz for Linux, its SHA256SUMS.txt (sums: what it says; null: the right ones) and GitHub's answer for it as the latest.</summary>
    static (byte[] Zip, byte[] Tgz) FakeRelease(FakeServer server, string version, bool prerelease = false, Func<string, string, string>? sums = null)
    {
        var exe = OperatingSystem.IsWindows() ? "ootrr.exe" : "ootrr";
        var top = "OOTRR-" + version + "-windows-x64-portable/";
        var zip = Zip((top + "ootrr.exe", "PROGRAM " + version), (top + "LICENSE", "GPL"), (top + "portable.txt", "portable"), (top + "data/cache.bin", "no"));
        var tgz = TarGz(("ootrr-" + version + "-linux-x86_64/ootrr", "PROGRAM " + version), ("ootrr-" + version + "-linux-x86_64/install.sh", "no"));
        string Sha(byte[] b) => Convert.ToHexStringLower(SHA256.HashData(b));
        string zn = "OOTRR-" + version + "-windows-x64-portable.zip", tn = "OOTRR-" + version + "-linux-x86_64.tar.gz";
        server.Add("/rel/" + zn, zip);
        server.Add("/rel/" + tn, tgz);
        var text = (sums?.Invoke(zn, Sha(zip)) ?? Sha(zip) + "  " + zn) + "\n" + Sha(tgz) + "  " + tn + "\n" + new string('0', 64) + "  OOTRR-" + version + "-windows-x64-setup.exe\n";
        server.Add("/rel/SHA256SUMS.txt", text, "text/plain");
        server.Add("/api/latest", "{\"tag_name\":\"v" + version + "\",\"prerelease\":" + (prerelease ? "true" : "false") + ",\"assets\":[" +
            "{\"name\":\"" + zn + "\",\"size\":" + zip.Length + "},{\"name\":\"" + tn + "\",\"size\":" + tgz.Length + "},{\"name\":\"OOTRR-" + version + "-windows-x64-setup.exe\",\"size\":9}," +
            "{\"name\":\"SHA256SUMS.txt\",\"size\":" + text.Length + "}]}");
        _ = exe;
        return (zip, tgz);
    }

    static async Task RandoUpdate()
    {
        using var server = new FakeServer();
        var root = NewRoot("rando-update");
        // (the stand-in program answers for the new release: the program unpacked from the fake zip is only its text. Beside it,
        // fake-schema.json is the settings-dump of another OOTRR)
        var fake = Path.Combine(root, "fake-ootrr");
        CopySelf(fake, "ootrr.exe");
        var env = new Dictionary<string, string?>
        {
            ["TRIFORCE_OOTRR_URL"] = server.Url + "/rel", ["TRIFORCE_OOTRR_RELEASE_API"] = server.Url + "/api/latest", ["TRIFORCE_OOTRR_EXE"] = Path.Combine(fake, "ootrr.exe"),
        };
        var ctx = Ctx(root, env: env);
        using var http = Downloader.CreateHttp();
        var up = new OotrrUpdates(ctx);
        Equal(Ootrr.Builtin, Ootrr.InUse(ctx).Version, "a fresh install: the built-in OOTRR");
        Equal(Ootrr.Builtin, new Ootrr(ctx).Version, "and the program is that one");
        Check(up.Due(DateTime.UtcNow), "never asked: the page asks");

        // (a pre-release is the latest: never offered; asked once a day)
        FakeRelease(server, "0.9.5", prerelease: true);
        var pre = await up.CheckAsync(http, CancellationToken.None);
        Check(pre.Prerelease && OotrrUpdates.Newer(pre, Ootrr.Builtin) == null, "a pre-release is not offered");
        Check(!up.Due(DateTime.UtcNow) && up.Due(DateTime.UtcNow.AddDays(1.01)), "asked: not again for a day");
        Equal("0.9.5", up.Cached().Latest?.Version, "the answer kept");
        await ThrowsAsync<OotrrException>(() => up.UpdateAsync(http, pre, null, null, CancellationToken.None), "a pre-release is not taken either");

        // (GitHub's limit, an answer that is not one, no connection: said plainly, nothing changed)
        server.Add("/api/latest", "{\"message\":\"API rate limit exceeded\"}", status: 403);
        server.Header("/api/latest", "X-RateLimit-Remaining", "0");
        server.Header("/api/latest", "X-RateLimit-Reset", DateTimeOffset.UtcNow.AddMinutes(30).ToUnixTimeSeconds().ToString());
        var limit = await ThrowsAsync<OotrrException>(() => up.CheckAsync(http, CancellationToken.None), "GitHub's rate limit");
        Check(limit.Message.Contains("rate limit") && limit.Message.Contains("Try again after"), "said: " + limit.Message);
        Check(!up.Due(DateTime.UtcNow) && up.Due(DateTime.UtcNow.AddDays(1.01)), "a check that failed after one that worked: the day still counts");
        server.Add("/api/latest", "{\"message\":\"slow down\"}", status: 429);
        Check((await ThrowsAsync<OotrrException>(() => up.CheckAsync(http, CancellationToken.None), "429")).Message.Contains("rate limit"), "429 is the limit too");
        server.Add("/api/latest", "<html>", "text/html");
        Check((await ThrowsAsync<OotrrException>(() => up.CheckAsync(http, CancellationToken.None), "not JSON")).Message.Contains("could not be read"), "an answer that is no release");
        var offline = new OotrrUpdates(Ctx(NewRoot("rando-update-offline"), env: new(env) { ["TRIFORCE_OOTRR_RELEASE_API"] = "http://127.0.0.1:1/latest" }));
        var off = await ThrowsAsync<OotrrException>(() => offline.CheckAsync(http, CancellationToken.None), "no connection");
        Check(off.Message.Contains("are you online"), "said: " + off.Message);
        Check(!offline.Due(DateTime.UtcNow) && offline.Due(DateTime.UtcNow.AddHours(1.01)), "never checked, and that failed: again in an hour, not at once");
        Equal(Ootrr.Builtin, Ootrr.InUse(ctx).Version, "still the built-in one");

        // (a release whose file is not what its SHA256SUMS.txt says: refused, deleted, nothing installed)
        var downloads = Path.Combine(ctx.DownloadsFolder, "ootrr");
        FakeRelease(server, "0.10.0", sums: (name, _) => new string('a', 64) + "  " + name);
        var r10 = await up.CheckAsync(http, CancellationToken.None);
        Equal("0.10.0", OotrrUpdates.Newer(r10, Ootrr.InUse(ctx).Version)?.Version, "0.10.0 is offered over 0.9.0");
        var bad = await ThrowsAsync<OotrrException>(() => up.UpdateAsync(http, r10, null, null, CancellationToken.None), "a bad hash");
        Check(bad.Message.Contains("SHA-256"), "said: " + bad.Message);
        Check(!Directory.Exists(Ootrr.FolderOf(ctx, "0.10.0")) && !Directory.Exists(Ootrr.FolderOf(ctx, "0.10.0") + ".new") &&
              (!Directory.Exists(downloads) || !Directory.EnumerateFileSystemEntries(downloads).Any()), "nothing kept of it");
        Equal(null, Ootrr.Remembered(ctx), "nothing remembered");
        Equal(Ootrr.Builtin, new Ootrr(ctx).Version, "the old one stays");

        // (GitHub's digest and the sums disagree; the sums do not list the file; the release has no file for this system)
        FakeRelease(server, "0.10.0");
        var digest = r10 with { Assets = r10.Assets.Select(a => a with { Sha256 = new string('b', 64) }).ToList() };
        Check((await ThrowsAsync<OotrrException>(() => up.UpdateAsync(http, digest, null, null, CancellationToken.None), "digests")).Message.Contains("two different checksums"), "GitHub's digest counts");
        FakeRelease(server, "0.10.0", sums: (_, _) => "");
        Check((await ThrowsAsync<OotrrException>(() => up.UpdateAsync(http, r10, null, null, CancellationToken.None), "not in the sums")).Message.Contains("lists no checksum"), "a file the sums do not list");
        Check((await ThrowsAsync<OotrrException>(() => up.UpdateAsync(http, r10 with { Assets = new[] { A("OOTRR-0.10.0-macos-universal.pkg") } }, null, null, CancellationToken.None), "no file")).Message.Contains("has no download for"), "no file for this system");

        // (a release whose settings this launcher cannot read: unpacked, tried, taken away again; the old one stays)
        FakeRelease(server, "0.10.0");
        File.WriteAllText(Path.Combine(fake, "fake-schema.json"), FakeOotrr.Schema.Replace("\"schema_version\":1", "\"schema_version\":2").Replace("\n", " "));
        var steps = new List<string>();
        var schema = await ThrowsAsync<OotrrException>(() => up.UpdateAsync(http, r10, null, steps.Add, CancellationToken.None), "a schema it cannot read");
        Check(schema.Message.Contains("settings schema is 2") && schema.Message.Contains("taken away again"), "said: " + schema.Message);
        Check(steps.Contains("Downloading") && steps.Contains("Trying it"), "it was downloaded and tried: " + string.Join(", ", steps));
        Check(!Directory.Exists(Ootrr.FolderOf(ctx, "0.10.0")), "its folder gone");
        Equal(null, Ootrr.Remembered(ctx), "not remembered");
        Equal(Ootrr.Builtin, new Ootrr(ctx).Version, "the old one stays in use");
        File.WriteAllText(Path.Combine(fake, "fake-schema.json"), "{\"schema_version\":1}");
        Check((await ThrowsAsync<OotrrException>(() => up.UpdateAsync(http, r10, null, null, CancellationToken.None), "no settings")).Message.Contains("could not be read by this launcher"), "a dump without settings");
        File.Delete(Path.Combine(fake, "fake-schema.json"));

        // (the update: downloaded, checked, unpacked as the built-in one is, tried, remembered)
        var fracs = new List<double>();
        var pin = await up.UpdateAsync(http, r10, p => fracs.Add(p.Fraction), null, CancellationToken.None);
        Equal("0.10.0", pin.Version, "updated");
        Equal(pin, Ootrr.Remembered(ctx), "remembered in the launcher's settings");
        var now = new Ootrr(ctx);
        Equal("0.10.0", now.Version, "the program in use is the new one");
        Check(now.Installed && File.ReadAllText(Path.Combine(now.Folder, now.ExeName)).StartsWith("PROGRAM 0.10.0", StringComparison.Ordinal), "unpacked into its own folder");
        Check(!File.Exists(Path.Combine(now.Folder, "cache.bin")), "only the program's own files");
        Check(fracs.Count > 0 && fracs[^1] == 1, "its download's progress");
        Check(!Directory.EnumerateFileSystemEntries(downloads).Any(), "the download is gone once unpacked");
        Equal(null, OotrrUpdates.Newer(r10, now.Version), "nothing newer to offer now");
        Check(File.ReadAllLines(Path.Combine(fake, "ootrr-calls.txt")).Any(l => l.StartsWith("generate\u001f", StringComparison.Ordinal)), "a seed tried with its defaults");

        // (the launcher started again: the remembered one is used; a seed made now keeps its version)
        var again = Ctx(root, env: env);
        Equal("0.10.0", Ootrr.InUse(again).Version, "after a restart: still 0.10.0");
        Check(new Ootrr(again).Installed, "and its program is there");
        var game = Path.Combine(root, "game");
        foreach (var d in new[] { "Pack", "Banc", "Event", "System" }) Directory.CreateDirectory(Path.Combine(game, "romfs", d));
        var rr = new Randomizer(again, null, new ModManager(again) { GameRuns = _ => false });
        var sch = await rr.SchemaAsync(CancellationToken.None);
        var made = await rr.MakeAsync(game, sch, sch.Defaults(), "after", new RandoCosmetics(), null, CancellationToken.None);
        Equal("0.10.0", made.Seed.Version, "a seed made now says 0.10.0");
        File.WriteAllText(Path.Combine(made.Seed.Mod.Path, Randomizer.Marker), File.ReadAllText(Path.Combine(made.Seed.Mod.Path, Randomizer.Marker)).Replace("0.10.0", "0.8.2"));
        Equal("0.8.2", rr.Seeds(game).Single().Version, "a seed made before keeps the version it was made with");

        // (a newer Triforce brings a built-in OOTRR newer than the one remembered: the built-in one; a kept line that is no
        // release: the built-in one)
        var older = pin with { Version = "0.8.9", Tag = "v0.8.9" };
        Ootrr.Remember(again, older);
        Equal(Ootrr.Builtin, Ootrr.InUse(again).Version, "an older remembered one gives way to the built-in one");
        again.Settings.Set(SettingNames.Ootrr, "0.99.0|v0.99.0|../../evil.exe|5|" + new string('a', 64));
        Equal(Ootrr.Builtin, Ootrr.InUse(again).Version, "a kept line that is not one: the built-in one");
        Ootrr.Remember(again, pin);

        // (back to the built-in one: forgotten, its folder gone)
        new OotrrUpdates(again).UseBuiltin();
        Equal(null, Ootrr.Remembered(again), "forgotten");
        Equal(Ootrr.Builtin, new Ootrr(again).Version, "the built-in one in use");
        Check(!Directory.Exists(Ootrr.FolderOf(again, "0.10.0")), "the updated one's folder taken away");
    }
}
