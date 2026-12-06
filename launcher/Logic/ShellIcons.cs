// ((Triforce, 12-05) The owner's desktop shortcut kept the classic crest after the Christmas launcher was installed: the
// shortcut names TriforceSetup.exe's own icon, the exe was replaced in place with the Christmas crest in it, and Explorer
// went on showing the icon it had cached for that path. So once after the launcher changed (its version or its exe's time),
// and after a build that updated the game, the shell is told: the launcher, its two shortcuts and the game's exe.
namespace Triforce.Logic;

public static class ShellIcons
{
    /// <summary>The setting that holds what the icons were last told for: "&lt;version&gt;|&lt;exe time ticks&gt;".</summary>
    public const string Setting = "IconsFor";

    /// <summary>What the installed launcher's icons stand for: its version and its exe's last write.</summary>
    public static string Stamp(TriforceContext ctx)
    {
        long ticks = 0;
        try { ticks = File.GetLastWriteTimeUtc(ctx.SelfPath).Ticks; } catch (Exception) { }
        return BuildInfo.Version + "|" + ticks;
    }

    /// <summary>The files whose icons the shell shows for Triforce: the launcher, its shortcuts, the game's exe (when built).</summary>
    public static IReadOnlyList<string> Paths(TriforceContext ctx)
    {
        var list = new List<string> { ctx.SelfPath, ctx.Platform.ShortcutPath(ShortcutPlace.Desktop), ctx.Platform.ShortcutPath(ShortcutPlace.StartMenu) };
        if (ctx.Settings.GameFolder is { } g) list.Add(Path.Combine(g, "Triforce.exe"));
        return list;
    }

    /// <summary>(a start of the installed launcher, Windows) Once a launcher: told when the stamp is not the one told last.
    /// True when it told the shell.</summary>
    public static bool AfterStart(TriforceContext ctx)
    {
        if (!ctx.IsWindows || !ctx.RunningInstalled) return false;
        var stamp = Stamp(ctx);
        if (ctx.Settings.Get(Setting) == stamp) return false;
        Tell(ctx, "the launcher changed (" + stamp + ")");
        ctx.Settings.Set(Setting, stamp);
        return true;
    }

    /// <summary>(a build that updated the game ended well, Windows) The game's exe, rebuilt with the crest of its release.</summary>
    public static void AfterUpdateBuild(TriforceContext ctx)
    {
        if (ctx.IsWindows) Tell(ctx, "the game was updated");
    }

    static void Tell(TriforceContext ctx, string why)
    {
        try
        {
            ctx.Platform.IconsChanged(Paths(ctx), all: true);
            ctx.Log.Write("icons: the shell told to show Triforce's icons afresh: " + why);
        }
        catch (Exception e) { ctx.Log.Write("icons: the shell could not be told (" + e.Message + ")"); }
    }
}
