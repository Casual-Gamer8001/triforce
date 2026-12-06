using System.Buffers.Binary;
using System.Text;
using System.Text.Json.Nodes;
using Triforce.Core.GameFiles;
using Triforce.Logic;
using ZstdSharp;
using static Triforce.LogicTests.T;

namespace Triforce.LogicTests;

/// <summary>((Triforce, 12-05) Small game files for the Character page's tests: a BNTX of one texture (block-linear, every mip, in
/// RGBA8, BC1 or BC7), .zs frames (plain zstd: the romfs's Pack/ZsDic.pack.zs here holds no dictionary), and a romfs.</summary>
static class CharFiles
{
    /// <summary>One texture: name, size, format (0x0b06 RGBA8 sRGB, 0x1a06 BC1 sRGB, 0x2006 BC7 sRGB), mip count, and the
    /// colour of each texel at each level (x, y, level).</summary>
    public static byte[] Bntx(string name, int w, int h, uint format, int mips, Func<int, int, int, (byte R, byte G, byte B)> texel)
    {
        var (bw, bh, bpb) = Triforce.Core.GameFiles.Bntx.BlockInfo(format);
        const int bhl = 4;
        var levels = new List<byte[]>();
        for (var l = 0; l < mips; l++)
        {
            int lw = Math.Max(1, w >> l), lh = Math.Max(1, h >> l), wB = (lw + bw - 1) / bw, hB = (lh + bh - 1) / bh;
            var linear = new byte[wB * hB * bpb];
            for (var by = 0; by < hB; by++)
                for (var bx = 0; bx < wB; bx++)
                {
                    var px = new byte[bw * bh * 4];
                    for (var y = 0; y < bh; y++)
                        for (var x = 0; x < bw; x++)
                        {
                            var (r, g, b) = texel(Math.Min(bx * bw + x, lw - 1), Math.Min(by * bh + y, lh - 1), l);
                            px[(y * bw + x) * 4] = r; px[(y * bw + x) * 4 + 1] = g; px[(y * bw + x) * 4 + 2] = b; px[(y * bw + x) * 4 + 3] = 255;
                        }
                    var dst = linear.AsSpan((by * wB + bx) * bpb, bpb);
                    switch (format >> 8)
                    {
                        case 0x0b: px.AsSpan(0, 4).CopyTo(dst); break;
                        case 0x1a: Bc1Flat(px, dst); break;
                        case 0x20: Bc7Encode.EncodeBlock(px).CopyTo(dst); break;
                        default: throw new ArgumentException("format");
                    }
                }
            var swz = new byte[BlockLinear.Size(wB, hB, bpb, BlockLinear.MipBlockHeight(hB, bhl))];
            BlockLinear.Swizzle(linear, swz, wB, hB, bpb, BlockLinear.MipBlockHeight(hB, bhl));
            levels.Add(swz);
        }
        const int brti = 0x40, nameAt = 0xc0, mipTable = 0x100, dataAt = 0x200;
        var size = dataAt + levels.Sum(l => (l.Length + 511) / 512 * 512);
        var f = new byte[size];
        Encoding.ASCII.GetBytes("BNTX").CopyTo(f, 0);
        BinaryPrimitives.WriteUInt32LittleEndian(f.AsSpan(0x24), 1);
        BinaryPrimitives.WriteUInt64LittleEndian(f.AsSpan(0x28), 0x30);
        BinaryPrimitives.WriteUInt64LittleEndian(f.AsSpan(0x30), brti);
        Encoding.ASCII.GetBytes("BRTI").CopyTo(f, brti);
        BinaryPrimitives.WriteUInt16LittleEndian(f.AsSpan(brti + 0x12), 0);
        BinaryPrimitives.WriteUInt16LittleEndian(f.AsSpan(brti + 0x16), (ushort)mips);
        BinaryPrimitives.WriteUInt32LittleEndian(f.AsSpan(brti + 0x1c), format);
        BinaryPrimitives.WriteUInt32LittleEndian(f.AsSpan(brti + 0x24), (uint)w);
        BinaryPrimitives.WriteUInt32LittleEndian(f.AsSpan(brti + 0x28), (uint)h);
        BinaryPrimitives.WriteUInt32LittleEndian(f.AsSpan(brti + 0x34), bhl);
        BinaryPrimitives.WriteUInt32LittleEndian(f.AsSpan(brti + 0x50), (uint)(size - dataAt));
        new byte[] { 2, 3, 4, 5 }.CopyTo(f, brti + 0x58);
        BinaryPrimitives.WriteUInt64LittleEndian(f.AsSpan(brti + 0x60), nameAt);
        BinaryPrimitives.WriteUInt64LittleEndian(f.AsSpan(brti + 0x70), mipTable);
        BinaryPrimitives.WriteUInt16LittleEndian(f.AsSpan(nameAt), (ushort)name.Length);
        Encoding.ASCII.GetBytes(name).CopyTo(f, nameAt + 2);
        var at = dataAt;
        for (var l = 0; l < levels.Count; l++)
        {
            BinaryPrimitives.WriteUInt64LittleEndian(f.AsSpan(mipTable + 8 * l), (ulong)at);
            levels[l].CopyTo(f, at);
            at += (levels[l].Length + 511) / 512 * 512;
        }
        return f;
    }

    /// <summary>A BC1 block of the 16 texels' mean colour (index 0 = colour 0, colour 1 below it).</summary>
    static void Bc1Flat(byte[] px, Span<byte> dst)
    {
        int r = 0, g = 0, b = 0;
        for (var i = 0; i < 16; i++) { r += px[i * 4]; g += px[i * 4 + 1]; b += px[i * 4 + 2]; }
        var c0 = (ushort)(((r / 16 * 31 + 127) / 255) << 11 | ((g / 16 * 63 + 127) / 255) << 5 | ((b / 16 * 31 + 127) / 255));
        if (c0 == 0) c0 = 1;
        BinaryPrimitives.WriteUInt16LittleEndian(dst, c0);
        BinaryPrimitives.WriteUInt16LittleEndian(dst[2..], (ushort)(c0 - 1));
        BinaryPrimitives.WriteUInt32LittleEndian(dst[4..], 0);
    }

    public static byte[] Zst(byte[] data) { using var c = new Compressor(3); return c.Wrap(data).ToArray(); }

    /// <summary>A romfs (Model, Tex, Pack with a dictionary pack that holds none) under folder.</summary>
    public static string Romfs(string folder)
    {
        var romfs = Path.Combine(folder, "romfs");
        foreach (var d in new[] { "Model", "Tex", "Pack" }) Directory.CreateDirectory(Path.Combine(romfs, d));
        var sarc = new byte[0x20];
        Encoding.ASCII.GetBytes("SARC").CopyTo(sarc, 0);
        BinaryPrimitives.WriteInt32LittleEndian(sarc.AsSpan(0x0c), 0x20);
        File.WriteAllBytes(Path.Combine(romfs, "Pack", "ZsDic.pack.zs"), Zst(sarc));
        return romfs;
    }

    /// <summary>An iris map's texel: a dark pupil, a lighter ring, a dark edge (each a shade of rgb), by the 4x4 block it is in
    /// (so a flat BC1 block holds it exactly).</summary>
    public static (byte, byte, byte) Iris(int x, int y, int size, (byte R, byte G, byte B) c)
    {
        double u = (x / 4 * 4 + 2.0) / size - .5, v = (y / 4 * 4 + 2.0) / size - .5, r = Math.Sqrt(u * u + v * v);
        var k = r < .15 ? .25 : r < .38 ? 1.0 : .45;
        return ((byte)(c.R * k), (byte)(c.G * k), (byte)(c.B * k));
    }

    /// <summary>A level of a texture in a BNTX, decoded.</summary>
    public static (int W, int H, byte[] Rgba) Level(byte[] bntx, string name, int level)
    {
        var b = new Triforce.Core.GameFiles.Bntx(bntx);
        var t = b.Find(name) ?? throw new TestFailed("no texture " + name + " in the BNTX");
        return TextureRecolor.DecodeLevel(bntx, t, level, out _);
    }

    public static (double H, double S, double V) Hsv(byte r, byte g, byte b)
    {
        double R = r / 255.0, G = g / 255.0, B = b / 255.0, mx = Math.Max(R, Math.Max(G, B)), mn = Math.Min(R, Math.Min(G, B)), d = mx - mn;
        var h = d <= 0 ? 0 : mx == R ? 60 * (((G - B) / d + 6) % 6) : mx == G ? 60 * ((B - R) / d + 2) : 60 * ((R - G) / d + 4);
        return (h, mx <= 0 ? 0 : d / mx, mx);
    }
}

static partial class Tests
{
    // ---------------- the eyes: a part of their own (12-05) ----------------

    static void CharEyesChoices()
    {
        Check(LinkColors.Parts.Any(p => p.Id == "eyes" && p.Ages == "child,adult"), "Link has an Eyes part for both ages");
        Check(Linkle.Parts.Any(p => p.Id == "eyes" && p.Ages == "child,adult"), "and so has Linkle");
        Check(LinkColors.Shared.Contains("eyes"), "one pick for both ages (Shared, as Navi)");
        Check(LinkColors.Valid("link", "child", "eyes") && LinkColors.Valid("linkle", "adult", "eyes"), "valid for both heroes and ages");
        Equal(LinkColors.EyeIris, LinkColors.ModelName(LinkColors.EyeCopy), "the colour tool's copy of the iris map is shown under the map Link's models name");
        Equal(LinkColors.EyeIris.Length, LinkColors.EyeCopy.Length, "the copy's name keeps the length (a same-length edit of the models)");
        var lines = "Eye_Inner_Iris_CmnTex_Plyer_Eye_Alb: eyes #00FF00, 658 of 1024 blocks changed, 366 skipped, mean error 1.52, worst 73\n";
        var pl = LinkColors.PreviewLines(lines).ToList();
        Check(pl.Count == 1 && pl[0].Tex == LinkColors.EyeCopy && pl[0].Parts.SequenceEqual(new[] { "eyes" }), "OOTRR's preview line for the eyes is read (as 0.9.0 prints it)");

        // (kept and read back: choices.json, both ages, a bad value dropped; the other hero's eyes apart)
        var root = NewRoot("char-eyes");
        var ctx = Ctx(root);
        var colors = new LinkColors(ctx, new Ootrr(ctx), new ModManager(ctx) { GameRuns = _ => false });
        var c = new LinkColors.Choice();
        foreach (var age in new[] { "child", "adult" }) c.Age(age)["eyes"] = "#1fa03c";
        c.Age("linkle:child")["eyes"] = "#c41e1e"; c.Age("linkle:adult")["eyes"] = "#c41e1e";
        colors.SaveChoice(c);
        var back = colors.LoadChoice();
        Equal("#1fa03c", back.Of("child").GetValueOrDefault("eyes"), "young Link's eyes kept");
        Equal("#1fa03c", back.Of("adult").GetValueOrDefault("eyes"), "adult Link's eyes kept");
        Equal("#c41e1e", back.Age("linkle:adult").GetValueOrDefault("eyes"), "Linkle's eyes kept apart");
        Check(back.Same(c) && !back.Empty, "the same picks, not empty");
        var bad = LinkColors.Choice.FromJson(JsonNode.Parse("{\"child\":{\"eyes\":\"green\",\"iris\":\"#ffffff\"},\"hero\":\"link\"}"));
        Check(!bad.Of("child").ContainsKey("eyes") && !bad.Of("child").ContainsKey("iris"), "a value that is no colour, and a part that is none, are dropped");
        // (reset: the game's colour again)
        back.Age("child").Remove("eyes"); back.Age("adult").Remove("eyes");
        colors.SaveChoice(back);
        Check(colors.LoadChoice().Empty, "the eyes reset: the game's own colours");
    }

    /// <summary>BC7 mode 6 encoding (TextureRecolor writes Linkle's adult iris in it): flat blocks exact, gradients close.</summary>
    static void CharBc7Encode()
    {
        var rnd = new Random(1205);
        double worst = 99;
        for (var n = 0; n < 200; n++)
        {
            var px = new byte[64];
            int r0 = rnd.Next(256), g0 = rnd.Next(256), b0 = rnd.Next(256), dr = rnd.Next(-40, 40), dg = rnd.Next(-40, 40), db = rnd.Next(-40, 40);
            for (var i = 0; i < 16; i++)
            {
                double t = (i % 4 + i / 4) / 6.0;
                px[i * 4] = (byte)Math.Clamp(r0 + dr * t, 0, 255); px[i * 4 + 1] = (byte)Math.Clamp(g0 + dg * t, 0, 255);
                px[i * 4 + 2] = (byte)Math.Clamp(b0 + db * t, 0, 255); px[i * 4 + 3] = (byte)(n % 3 == 0 ? 200 + 50 * t : 255);   // (opaque, or alpha along the gradient)
            }
            var back = Bc7.Decode(Bc7Encode.EncodeBlock(px), 4, 4);
            double se = 0;
            for (var i = 0; i < 64; i++) se += (back[i] - px[i]) * (double)(back[i] - px[i]);
            worst = Math.Min(worst, se == 0 ? 99 : 10 * Math.Log10(255.0 * 255 * 64 / se));
        }
        Check(worst > 40, "a block of a smooth gradient comes back within 40 dB at worst (" + worst.ToString("0.0") + ")");
        // (a block of noise: worse, but still near)
        var noise = Enumerable.Range(0, 64).Select(i => (byte)(i % 4 == 3 ? 255 : 90 + rnd.Next(60))).ToArray();
        var nb = Bc7.Decode(Bc7Encode.EncodeBlock(noise), 4, 4);
        Check(nb.Select((v, i) => Math.Abs(v - noise[i])).Max() <= 40, "a block of noise comes back within 40 of each texel");
        var flat = Enumerable.Range(0, 64).Select(i => (byte)(i % 4 == 3 ? 255 : i % 4 == 0 ? 31 : i % 4 == 1 ? 160 : 60)).ToArray();
        var f = Bc7.Decode(Bc7Encode.EncodeBlock(flat), 4, 4);
        Check(f.Select((v, i) => Math.Abs(v - flat[i])).Max() <= 1, "a flat block comes back within 1");
    }

    /// <summary>Linkle's eyes: her iris maps (young BC1, adult BC7, her mod's own names) dyed in their own format, every mip, the
    /// shading kept, the file's size and layout kept.</summary>
    static void CharLinkleEyes()
    {
        var root = NewRoot("char-linkle-eyes");
        var romfs = CharFiles.Romfs(Path.Combine(root, "her"));
        var blue = ((byte)40, (byte)120, (byte)170);
        var child = CharFiles.Bntx(Linkle.ChildIris, 64, 64, 0x1a06, 4, (x, y, l) => CharFiles.Iris(x, y, 64 >> l, blue));
        var adult = CharFiles.Bntx(Linkle.AdultIris, 64, 64, 0x2006, 4, (x, y, l) => CharFiles.Iris(x, y, 64 >> l, blue));
        File.WriteAllBytes(Path.Combine(romfs, "Tex", Linkle.ChildIris + ".bntx.zs"), CharFiles.Zst(child));
        File.WriteAllBytes(Path.Combine(romfs, "Tex", Linkle.AdultIris + ".bntx.zs"), CharFiles.Zst(adult));
        using var src = new FolderSource(romfs);
        var zs = new Zs(src);
        foreach (var (age, name, orig) in new[] { ("child", Linkle.ChildIris, child), ("adult", Linkle.AdultIris, adult) })
        {
            var dyed = Linkle.Dye(src, zs, age, new Dictionary<string, string> { ["eyes"] = "#20c040" });
            Check(dyed.TryGetValue(name, out var d), age + ": her iris map is dyed (" + string.Join(", ", dyed.Keys) + ")");
            Equal(name, d.WriteName, age + ": written under its own name (her mod's file, no copy)");
            Equal(orig.Length, d.Bntx.Length, age + ": the file keeps its size");
            var t0 = new Bntx(orig).Find(name)!; var t1 = new Bntx(d.Bntx).Find(name)!;
            Check(t0.Format == t1.Format && t0.MipCount == t1.MipCount && t0.Width == t1.Width, age + ": its format, size and mips kept");
            for (var l = 0; l < 4; l++)
            {
                var (w, _, px) = CharFiles.Level(d.Bntx, name, l);
                var (_, _, before) = CharFiles.Level(orig, name, l);
                int at(int x, int y) => (y * w + x) * 4;
                int ring = at(Math.Min(3 * w / 4 + 2, w - 1), w / 2 + 1), pupil = at(w / 2 + 1, w / 2 + 1);
                var (h, s, _) = CharFiles.Hsv(px[ring], px[ring + 1], px[ring + 2]);
                Check(h > 100 && h < 160 && s > 0.4, age + " mip " + l + ": green now (hue " + h.ToString("0") + ", saturation " + s.ToString("0.00") + ")");
                if (w < 32) continue;   // (the pupil is a block of its own from 32 texels wide)
                double Y(byte[] p, int i) => 0.2126 * p[i] + 0.7152 * p[i + 1] + 0.0722 * p[i + 2];
                Check(Y(before, pupil) < Y(before, ring) * 0.5, age + " mip " + l + ": (the map's pupil is darker than its ring)");
                Check(Y(px, pupil) < Y(px, ring) * 0.6, age + " mip " + l + ": the pupil stays darker than the ring (the shading kept)");
            }
        }
        Check(Linkle.Dye(src, zs, "child", new Dictionary<string, string>()).Count == 0, "no eye colour: nothing dyed (her own eyes)");
    }

    /// <summary>((12-05) Linkle's colours in a folder of their own, "~Linkle colors": an ordinary mod to the game that sorts after
    /// hers (so her dyed files win over her own; "~Link colors" gives way to another mod's files, host/mods.c 12-04), off and on
    /// with her mod, and gone when Link's colours are applied or the colours are taken away.</summary>
    static async Task CharLinkleFolder()
    {
        var root = NewRoot("char-linkle-folder");
        var tool = Path.Combine(root, "fake-ootrr");
        CopySelf(tool, "ootrr.exe");
        var game = Path.Combine(root, "game");
        CharFiles.Romfs(game);
        File.WriteAllText(Path.Combine(game, "Triforce.exe"), "fake game");
        // (her mod, off, as the launcher installs it: her iris maps, her dress map and her young model naming it)
        var mods = Mods.FolderOf(game);
        var herDir = Path.Combine(mods, "-01-Playable Linkle - Total Conversion");
        var her = Path.Combine(herDir, "romfs");
        foreach (var d in new[] { "Tex", "Model", "Sound" }) Directory.CreateDirectory(Path.Combine(her, d));   // (her romfs has Sound, as the real one)
        File.WriteAllText(Path.Combine(herDir, "triforce_mod.json"), "{\"name\":\"" + Linkle.Name + "\",\"gamebanana_id\":" + Linkle.GameBananaId + "}");
        var blue = ((byte)40, (byte)120, (byte)170);
        File.WriteAllBytes(Path.Combine(her, "Tex", Linkle.ChildIris + ".bntx.zs"), CharFiles.Zst(CharFiles.Bntx(Linkle.ChildIris, 64, 64, 0x1a06, 4, (x, y, l) => CharFiles.Iris(x, y, 64 >> l, blue))));
        File.WriteAllBytes(Path.Combine(her, "Tex", Linkle.AdultIris + ".bntx.zs"), CharFiles.Zst(CharFiles.Bntx(Linkle.AdultIris, 64, 64, 0x2006, 4, (x, y, l) => CharFiles.Iris(x, y, 64 >> l, blue))));
        const string dress = "CmnTex_Chara_Mt_Cloth_Npc_Kokiri_WC_001_Alb.01", dressCopy = "CmnTex_Chara_Mt_Cloth_Npc_Kokiri_WC_001_Alb.09";
        File.WriteAllBytes(Path.Combine(her, "Tex", dress + ".bntx.zs"), CharFiles.Zst(CharFiles.Bntx(dress, 32, 32, 0x1a06, 3, (_, _, _) => ((byte)60, (byte)140, (byte)50))));
        const string model = "Npc_Kokiri_WC_002.Player_Linkle_Child.bfres.zs";
        File.WriteAllBytes(Path.Combine(her, "Model", model), CharFiles.Zst(Encoding.ASCII.GetBytes("FRES her young model: " + dress)));
        var ctx = Ctx(root, env: new() { ["TRIFORCE_OOTRR_EXE"] = Path.Combine(tool, "ootrr.exe") });
        var mm = new ModManager(ctx) { GameRuns = _ => false };
        var colors = new LinkColors(ctx, new Ootrr(ctx), mm);

        // (Apply as Linkle: green eyes, an orange dress)
        var c = new LinkColors.Choice { Hero = "linkle" };
        foreach (var age in new[] { "child", "adult" }) c.Age("linkle:" + age)["eyes"] = "#1fa03c";
        c.Age("linkle:child")["kokiri"] = "#c8641e";
        var dest = await colors.ApplyAsync(game, c, null, CancellationToken.None);
        Equal(Path.Combine(mods, LinkColors.LinkleFolder), dest, "her colours go into a folder of their own");
        Check(!Directory.Exists(Path.Combine(mods, LinkColors.ModFolder)), "not into ~Link colors");
        foreach (var f in new[] { "Tex/" + Linkle.ChildIris, "Tex/" + Linkle.AdultIris, "Tex/" + dressCopy })
            Check(File.Exists(Path.Combine(dest!, "romfs", f + ".bntx.zs")), f + " is in her colours' folder");
        Check(File.Exists(Path.Combine(dest!, "romfs", "Model", model)), "her young model, pointed at her dress's copy, too");
        var list = mm.ListGame(game);
        var herMod = list.Single(m => m.Info?.GameBananaId == Linkle.GameBananaId);
        Check(herMod.On, "her mod is on (she is played)");
        Equal(herMod.Path, Linkle.Find(mm, game)?.Path, "Linkle's mod is still hers, not her colours' folder (which carries her young model too)");
        var at = list.FindIndex(m => m.Folder == LinkColors.LinkleFolder);
        Check(at > list.IndexOf(herMod), "her colours' folder loads after her mod (the game's order)");
        Check(Mods.Compare(LinkColors.LinkleFolder, herMod.Folder) > 0 && Mods.Compare(LinkColors.LinkleFolder, "Playable Linkle - Total Conversion") > 0,
            "'~' sorts after her folder's name, numbered or not");
        var won = Mods.Conflicts(list).Where(x => x.File.StartsWith("tex/", StringComparison.Ordinal) || x.File.StartsWith("model/", StringComparison.Ordinal)).ToList();
        Check(won.Count >= 3 && won.All(x => x.Winner.Folder == LinkColors.LinkleFolder), "her dyed files win over her own: " + string.Join(", ", won.Select(x => x.File + " " + x.Winner.Folder)));
        Check(!LinkColors.IsColorsFolder(herMod.Folder) && LinkColors.IsColorsFolder("_" + LinkColors.LinkleFolder) && LinkColors.IsColorsFolder("-" + LinkColors.ModFolder), "the colours' folders, by name");
        Check(colors.Applied(game) is { On: true } a && a.Colors.Hero == "linkle" && a.Colors.Age("linkle:child")["eyes"] == "#1fa03c", "the page reads her colours back");

        // (her mod switched off on the Mods page: her colours go off with her ("_"), and on again with her)
        mm.SetOn(mods, herMod, false);
        colors.Follow(game);
        Check(!Directory.Exists(Path.Combine(mods, LinkColors.LinkleFolder)) && Directory.Exists(Path.Combine(mods, "_" + LinkColors.LinkleFolder)), "Linkle off: her colours off");
        Check(colors.Applied(game) is { On: false }, "and the page says they are off");
        mm.SetOn(mods, mm.ListGame(game).Single(m => m.Info?.GameBananaId == Linkle.GameBananaId), true);
        colors.Follow(game);
        Check(Directory.Exists(Path.Combine(mods, LinkColors.LinkleFolder)), "Linkle on: her colours on again");
        // (the player's own switch is left as it is)
        mm.SetOn(mods, mm.ListGame(game).Single(m => m.Folder == LinkColors.LinkleFolder), false);
        colors.Follow(game);
        Check(Directory.Exists(Path.Combine(mods, "-" + LinkColors.LinkleFolder)), "switched off by the player: stays off");
        mm.SetOn(mods, mm.ListGame(game).Single(m => m.Folder == "-" + LinkColors.LinkleFolder), true);

        // (back to Link: Apply writes ~Link colors, her folder goes, her mod goes off)
        var l = new LinkColors.Choice();
        foreach (var age in new[] { "child", "adult" }) l.Age(age)["eyes"] = "#c41e1e";
        dest = await colors.ApplyAsync(game, l, null, CancellationToken.None);
        Equal(Path.Combine(mods, LinkColors.ModFolder), dest, "Link's colours in ~Link colors");
        Check(LinkColors.Folders(game).Count == 1, "her colours' folder is gone: " + string.Join(", ", LinkColors.Folders(game)));
        Check(!mm.ListGame(game).Single(m => m.Info?.GameBananaId == Linkle.GameBananaId).On, "her mod is off (Link is played)");

        // (as Linkle again, then the colours taken away: no colours' folder at all)
        c.Hero = "linkle";
        await colors.ApplyAsync(game, c, null, CancellationToken.None);
        Check(LinkColors.Folders(game).SequenceEqual(new[] { Path.Combine(mods, LinkColors.LinkleFolder) }), "as Linkle again: her folder alone (~Link colors gone)");
        colors.Remove(game);
        Equal(0, LinkColors.Folders(game).Count, "taken away: none left");
    }

    /// <summary>((12-05) The Mods page's reorder numbers the player's mods anew and leaves the launcher's own "~" folders as they
    /// are: the colours' (on and off) and the seeds', after the numbered mods.</summary>
    static void ModsReorderKeepsLauncherFolders()
    {
        var root = NewRoot("mods-reorder-own");
        var ctx = Ctx(root);
        var mods = Mods.FolderOf(Path.Combine(root, "game"));
        var mm = new ModManager(ctx) { GameRuns = _ => false };
        foreach (var f in new[] { "01-Grass", "02-HUD", "Zelda tunic" }) MakeMod(mods, f, ("romfs/Tex/" + f + ".bntx.zs", f));
        var own = new[] { LinkColors.ModFolder, "-" + LinkColors.LinkleFolder, "~Randomizer Saturday race!", "_~Randomizer Old" };
        foreach (var f in own) MakeMod(mods, f, ("romfs/Event/x.bin", f));
        Check(own.All(ModManager.LauncherOwn) && !ModManager.LauncherOwn("03-~Link colors") && !ModManager.LauncherOwn("Randomizer old seed") && !ModManager.LauncherOwn("01-Grass"),
            "the launcher's own folders, by name (one numbered by hand is the player's)");
        Check(mm.Move(mods, mm.List(mods).First(m => m.Name == "HUD"), later: false), "HUD moved earlier");
        var tops = Mods.Tops(mm.List(mods));
        Equal("01-HUD,02-Grass,03-Zelda tunic," + string.Join(",", own.OrderBy(x => x.TrimStart('-', '_'), Comparer<string>.Create(Mods.Compare))),
            string.Join(",", tops), "the player's mods numbered anew; the launcher's folders keep their names, after them");
        Check(mm.Move(mods, mm.List(mods).First(m => m.Name == "Zelda tunic"), later: true) == false, "the last numbered mod cannot pass the launcher's folders");
        Check(!mm.Move(mods, mm.List(mods).First(m => m.Folder == LinkColors.ModFolder), later: false), "a launcher folder does not move");
        Check(own.All(f => Directory.Exists(Path.Combine(mods, f))), "all still there under their names");
    }

    /// <summary>Link's eyes applied: OOTRR's eyes part (the stand-in writes what 0.9.0 does: its copy of the iris map, and
    /// Player_Child, Player_Child_Op and Player_Adult pointed at it) taken into the mod from each age's own build; reset takes
    /// the copy away again.</summary>
    static async Task CharLinkEyesApply()
    {
        var root = NewRoot("char-eyes-apply");
        var tool = Path.Combine(root, "fake-ootrr");
        CopySelf(tool, "ootrr.exe");
        var game = Path.Combine(root, "game");
        CharFiles.Romfs(game);
        File.WriteAllText(Path.Combine(game, "Triforce.exe"), "fake game");
        var ctx = Ctx(root, env: new() { ["TRIFORCE_OOTRR_EXE"] = Path.Combine(tool, "ootrr.exe") });
        var mm = new ModManager(ctx) { GameRuns = _ => false };
        var colors = new LinkColors(ctx, new Ootrr(ctx), mm);
        var c = new LinkColors.Choice();
        foreach (var age in new[] { "child", "adult" }) c.Age(age)["eyes"] = "#1fa03c";
        c.Age("child")["hair"] = "#e8e8ea";
        var dest = await colors.ApplyAsync(game, c, null, CancellationToken.None);
        Check(dest != null && Directory.Exists(dest), "the mod is written");
        var tex = Path.Combine(dest!, "romfs", "Tex", LinkColors.EyeCopy + ".bntx.zs");
        Check(File.Exists(tex), "the recoloured iris map is in the mod");
        using (var src = new FolderSource(game))
        {
            var zs = new Zs(src);
            var bntx = zs.Unpack("Tex/" + LinkColors.EyeCopy + ".bntx.zs", File.ReadAllBytes(tex));
            var (w, h, px) = CharFiles.Level(bntx, LinkColors.EyeCopy, 0);
            Equal((byte)0x1f, px[0], "it decompresses and holds the colour picked (red)");
            Equal((byte)0xa0, px[1], "(green)");
            Equal((byte)0x3c, px[2], "(blue)");
            foreach (var (model, age) in new[] { ("Player_Child.Player_Child", "child"), ("Player_Child_Op.Player_Child_Op", "child"), ("Player_Adult.Player_Adult", "adult") })
            {
                var f = Path.Combine(dest!, "romfs", "Model", model + ".bfres.zs");
                Check(File.Exists(f), model + " is in the mod");
                var text = Encoding.ASCII.GetString(zs.Unpack("Model/" + model + ".bfres.zs", File.ReadAllBytes(f)));
                Check(text.Contains(LinkColors.EyeCopy), model + " points at the copy");
                Check(text.Contains("built for " + age), model + " is taken from the " + age + " build");
            }
        }
        var marker = JsonNode.Parse(File.ReadAllText(Path.Combine(dest!, LinkColors.Marker)))!["colors"];
        Equal("#1fa03c", (string?)marker?["child"]?["eyes"], "the marker names young Link's eyes");
        Equal("#1fa03c", (string?)marker?["adult"]?["eyes"], "and adult Link's");
        var applied = colors.Applied(game);
        Check(applied is { On: true } a && a.Colors.Same(c), "the page reads the colours back from the mod");
        var calls = File.ReadAllText(Path.Combine(tool, "ootrr-calls.txt"));
        Check(calls.Contains("--color-part\u001feyes=#1fa03c"), "the colour tool is asked for the eyes: " + calls);

        // (reset: the eyes back to the game's; the hair stays, the copy of the iris map leaves the mod)
        c.Age("child").Remove("eyes"); c.Age("adult").Remove("eyes");
        dest = await colors.ApplyAsync(game, c, null, CancellationToken.None);
        Check(dest != null && !File.Exists(Path.Combine(dest, "romfs", "Tex", LinkColors.EyeCopy + ".bntx.zs")), "reset: no recoloured iris map in the mod");
        Check(!File.Exists(Path.Combine(dest!, "romfs", "Model", "Player_Child_Op.Player_Child_Op.bfres.zs")), "reset: no model pointed at it");
        c.Age("child").Remove("hair");
        Equal(null, await colors.ApplyAsync(game, c, null, CancellationToken.None), "nothing picked: the mod goes");
        Check(colors.Applied(game) == null, "the game has its own colours");
    }
}
