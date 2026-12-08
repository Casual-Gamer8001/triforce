// ((Triforce) NetPlay) The Character page's parts as the game dyes other players' puppets with them: written into the game's folder
// each time the game is started (Game.Play), read by the game (host/netplay_chars.c parts_load). A line a texture of a part:
//   hero  age  part  texture  hue_lo  hue_hi  min_sat  min_val  max_val  rects
// tab-separated; rects "x0,y0,x1,y1" in 0-1 texture space joined by ';', "-" anywhere. The band and rule are TextureRecolor's
// (ColorBand, Dye). Linkle's from her Pieces; Link's are whole textures (ColorBand.All), as OOTRR's colour tool dyes him outside the
// launcher.
using System.Globalization;
using System.Text;
using Triforce.Core.GameFiles;

namespace Triforce.Logic;

public static class NetPlayParts
{
    public const string FileName = "netplay_parts.tsv";

    /// <summary>Link's parts, each the whole textures that are that part.</summary>
    static readonly (string Age, string Part, string[] Textures)[] LinkWhole =
    {
        ("adult", "kokiri", new[] { "Mt_Vest_Player_Adult_Alb", "Angin_Tile_A_Alb", "Mt_Angin_Acs_Player_Adult_Alb" }),
        ("adult", "kokiri_shirt", new[] { "Mt_Inner_Player_Adult_Alb" }),
        ("adult", "feathers", new[] { "Mt_Feather_Player_Adult_Alb" }),
        ("adult", "kokiri_belt", new[] { "Mt_Leater_Upper_Player_Adult_Alb" }),
        ("adult", "boots", new[] { "Mt_Boots_Player_Adult_Alb" }),
        ("adult", "gloves", new[] { "Mt_Glove_Player_Adult_Alb" }),
        ("adult", "hair", new[] { "Mt_Hairs_Player_Adult_Alb" }),
        ("child", "kokiri", new[] { "Mt_Vest_Player_Child_Alb", "Angin_Tile_A_Alb" }),
        ("child", "kokiri_pants", new[] { "Mt_PantsParts_Player_Child_Alb" }),
        ("child", "feathers", new[] { "Mt_Feather_Player_Child_Alb" }),
        ("child", "kokiri_belt", new[] { "Mt_Leather_Player_Child_Alb" }),
        ("child", "hair", new[] { "Player_Child_Hairs_Alb" }),
        ("adult", "eyes", new[] { LinkColors.EyeIris }),
        ("child", "eyes", new[] { LinkColors.EyeIris }),
    };

    /// <summary>Linkle's parts the colour tool dyes as it dyes Link's (her Pieces leave them out): whole textures.</summary>
    static readonly (string Age, string Part, string[] Textures)[] LinkleWhole =
    {
        ("adult", "hair", new[] { "Mt_Hairs_Player_Adult_Alb" }),
    };

    static string F(float v) => v.ToString("0.###", CultureInfo.InvariantCulture);

    static string Line(string hero, string age, string part, string texture, ColorBand b)
    {
        var rects = b.Rects is { Length: > 0 } r ? string.Join(";", r.Select(x => string.Join(",", x.Select(F)))) : "-";
        return string.Join('\t', hero, age, part, texture, F(b.HueLo), F(b.HueHi), F(b.MinSat), F(b.MinVal), F(b.MaxVal), rects);
    }

    public static string Text()
    {
        var sb = new StringBuilder();
        foreach (var (age, part, textures) in LinkWhole)
            foreach (var t in textures) sb.Append(Line("link", age, part, t, ColorBand.All)).Append('\n');
        foreach (var ((age, part), pieces) in Linkle.Pieces)
            foreach (var p in pieces) sb.Append(Line("linkle", age, part, p.Texture, p.Band)).Append('\n');
        foreach (var (age, part, textures) in LinkleWhole)
            foreach (var t in textures) sb.Append(Line("linkle", age, part, t, ColorBand.All)).Append('\n');
        return sb.ToString();
    }

    /// <summary>The file in the game's folder, written again when it differs (a failure is the game's dye left as it was).</summary>
    public static void Write(string folder)
    {
        try
        {
            var path = Path.Combine(folder, FileName);
            var text = Text();
            if (File.Exists(path) && File.ReadAllText(path) == text) return;
            var tmp = path + ".tmp";
            File.WriteAllText(tmp, text);
            File.Move(tmp, path, true);
        }
        catch (Exception) { }
    }
}
