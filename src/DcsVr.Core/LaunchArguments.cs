namespace DcsVr.Core;

/// <summary>The command line Launch DCS gives DCS.exe. DCS reads and writes one folder under Saved Games: by default
/// Saved Games\DCS, or Saved Games\DCS.&lt;variant&gt; when the install has a dcs_variant.txt ("openbeta" gives
/// DCS.openbeta, <see cref="WindowsInventory.DcsVariantFolder"/>). <c>-w &lt;name&gt;</c> makes it use Saved
/// Games\&lt;name&gt; instead (a folder name, not a path). When the pilot picked the options.lua of another folder under
/// Saved Games, DCS would otherwise start with its default folder, without this profile's files.</summary>
public static class LaunchArguments
{
    /// <summary>The Saved Games folder <c>-w</c> is relative to: the known folder DCS itself uses (it may be redirected
    /// to another drive, and then %USERPROFILE%\Saved Games is not it). Replaceable for tests.</summary>
    public static Func<IReadOnlyList<string>> SavedGamesRoots { get; set; } = () => [SystemPaths.SavedGames()];

    /// <summary>DCS's own switch that starts it on the monitor whatever options.lua says (VR.enable stays as the profile
    /// wrote it). Launch in 2D adds it; the opposite switch, <see cref="ForceEnableVr"/>, is never passed.</summary>
    public const string ForceDisableVr = "--force_disable_VR";
    /// <summary>Set to 1 for a DCS started with <see cref="ForceDisableVr"/>; native/dcsqvcull/lua/DcsQvCull.lua reads it.</summary>
    public const string MonitorVariable = "DCSC_MONITOR_START";
    /// <summary>DCS's switch that forces VR on. Named only so tests can check it never goes with <see cref="ForceDisableVr"/>.</summary>
    public const string ForceEnableVr = "--force_enable_VR";

    /// <summary>The arguments for <paramref name="executable"/> (bin\DCS.exe) with the Saved Games folder that holds
    /// <paramref name="paths"/> (the applied files: options.lua, the engine module...): <c>-w &lt;folder&gt;</c> when that
    /// folder is not the one DCS uses by default, none otherwise, and none when no path is in a Saved Games folder (a
    /// folder elsewhere cannot be named with -w). <paramref name="in2D"/> (Launch in 2D) adds <see cref="ForceDisableVr"/>
    /// after it.</summary>
    public static IReadOnlyList<string> For(string executable, IEnumerable<string?> paths, bool in2D = false)
    {
        var arguments = new List<string>(3);
        if (SavedGamesFolder(paths) is { } folder)
        {
            var install = Path.GetDirectoryName(Path.GetDirectoryName(Path.GetFullPath(executable)));
            var standard = WindowsInventory.DcsVariantFolder(install) ?? "DCS";
            if (!folder.Equals(standard, StringComparison.OrdinalIgnoreCase)) arguments.AddRange(["-w", folder]);
        }
        if (in2D) arguments.Add(ForceDisableVr);
        return arguments;
    }

    /// <summary>The name of the folder directly under a Saved Games root that holds the first of <paramref name="paths"/>
    /// inside one (Saved Games\DCS.server\Config\options.lua gives "DCS.server"); null when none is.</summary>
    internal static string? SavedGamesFolder(IEnumerable<string?> paths)
    {
        var roots = SavedGamesRoots().Select(r => Path.TrimEndingDirectorySeparator(SystemPaths.Canonical(r))).ToArray();
        foreach (var path in paths)
        {
            if (string.IsNullOrWhiteSpace(path)) continue;
            var full = SystemPaths.Canonical(path);
            foreach (var root in roots)
            {
                if (!full.StartsWith(root + Path.DirectorySeparatorChar, StringComparison.OrdinalIgnoreCase)) continue;
                var first = full[(root.Length + 1)..].Split(Path.DirectorySeparatorChar)[0];
                // Only a folder with something in it: a file directly in Saved Games names no DCS folder.
                if (first.Length > 0 && full.Length > root.Length + 1 + first.Length) return first;
            }
        }
        return null;
    }
}
