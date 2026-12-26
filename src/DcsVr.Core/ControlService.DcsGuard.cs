namespace DcsVr.Core;

// Whether a running DCS, its updater or its server could use the files an action touches.
public sealed partial class ControlService
{
    /// <summary>Refuses while a running DCS could use the files involved: anything in that DCS's install, in the
    /// Saved Games DCS folders (the known folder, which may be redirected, and the default location), or in the
    /// app's managed folder under %LOCALAPPDATA%. Paths are compared in canonical form, so junctions, symbolic
    /// links, 8.3 names and moved installs are seen through. Without paths, or when a running DCS's location can't be
    /// read, any DCS blocks. <paramref name="binHelpers"/>: DCS_updater.exe of the same install blocks too (an update or
    /// repair is changing that install). DCS_server.exe of the same install blocks only an action that writes into its
    /// bin folder (<paramref name="writes"/>: the paths the action changes, read only while a server runs); launching DCS
    /// next to it, or writing elsewhere, goes ahead. A DCS.exe started as a dedicated server (--server or --norender,
    /// GitHub #62) is such a server, not a running DCS; a write into its Saved Games folder (the -w one, else the install's
    /// default, the pilot's own) waits too.</summary>
    public static void EnsureDcsClosed(IEnumerable<string>? paths = null, string? managedRoot = null, bool binHelpers = true, Func<IEnumerable<string>>? writes = null)
    {
        var running = DcsProcess.Running();
        var helpers = binHelpers ? DcsProcess.RunningHelpers() : [];
        if (running.Count == 0 && helpers.Count == 0) return;
        var targets = paths?.Where(p => !string.IsNullOrEmpty(p)).Select(SystemPaths.Canonical).ToArray();
        string[]? written = null;
        foreach (var helper in helpers)
        {
            string? install = null;
            try { if (helper.ImagePath is { } image) install = Path.GetDirectoryName(Path.GetDirectoryName(SystemPaths.Canonical(image))); }
            catch (Exception e) when (e is ArgumentException or IOException) { }
            if (helper.Name.Equals("DCS_updater", StringComparison.OrdinalIgnoreCase))
            {
                // An update or repair of the same install: its files are about to change.
                if (targets is null || install is null || targets.Any(t => SystemPaths.IsUnderOrSame(t, install)))
                    throw new InvalidOperationException(DcsProcess.HelperMessage(helper));
                continue;
            }
            // The dedicated server holds files of its bin folder open: only a write there waits for it. Where it runs
            // unknown: any write into a folder named bin.
            written ??= writes is null ? [] : writes().Where(p => !string.IsNullOrEmpty(p)).Select(SystemPaths.Canonical).ToArray();
            if (written.Any(w => install is null ? InBinFolder(w) : SystemPaths.IsUnderOrSame(w, Path.Combine(install, "bin"))))
                throw new InvalidOperationException(DcsProcess.HelperMessage(helper));
            // A DCS.exe server started with -w uses that Saved Games folder (GitHub #62): a write there waits for it too.
            // Another folder (the pilot's own) does not. Without -w it uses the install's default folder (Saved Games\DCS,
            // or DCS.<variant> from dcs_variant.txt), the pilot's own: a write there waits as well.
            var serverFolder = helper.SavedGames is { } folderName ? SavedGamesFolder(folderName)
                : helper.Name.Equals(DcsProcess.ServerName, StringComparison.OrdinalIgnoreCase) ? WindowsInventory.DcsVariantFolder(install) ?? "DCS" : null;
            if (serverFolder is { } name)
            {
                var folders = SystemPaths.SavedGamesCandidates().Select(root => SystemPaths.Canonical(Path.Combine(root, name))).ToArray();
                if (written.Any(w => folders.Any(folder => SystemPaths.IsUnderOrSame(w, folder))))
                    throw new InvalidOperationException(DcsProcess.SavedGamesMessage(helper with { SavedGames = name }));
            }
        }
        if (running.Count == 0) return;
        var savedGames = SystemPaths.SavedGamesCandidates();
        var managed = managedRoot ?? LayerLocation.For(DefaultStateRoot).Path;
        foreach (var dcs in running)
        {
            string? root = null;
            try { if (dcs.ImagePath is { } image) root = Path.GetDirectoryName(Path.GetDirectoryName(SystemPaths.Canonical(image))); }
            catch (Exception e) when (e is System.ComponentModel.Win32Exception or InvalidOperationException or ArgumentException or IOException) { }
            if (targets is null || root is null || targets.Any(t => UsedByRunningDcs(t, root, savedGames, managed)))
                throw new InvalidOperationException("Close DCS before applying or restoring the profile.");
        }
    }

    /// <summary>A -w value as one folder name under Saved Games; null when it is not a plain name.</summary>
    private static string? SavedGamesFolder(string value)
    {
        var name = value.Trim().TrimEnd('\\', '/');
        return name.Length == 0 || name.IndexOfAny(Path.GetInvalidFileNameChars()) >= 0 || name is "." or ".." ? null : name;
    }

    private static bool InBinFolder(string path) =>
        Path.GetDirectoryName(path)?.Split(Path.DirectorySeparatorChar).Any(part => part.Equals("bin", StringComparison.OrdinalIgnoreCase)) == true;

    /// <summary>True when <paramref name="target"/> may be in use by a DCS installed at <paramref name="dcsRoot"/>: inside
    /// that install, inside a Saved Games\DCS* folder, or inside the managed component folder. Compares canonical paths.</summary>
    internal static bool UsedByRunningDcs(string target, string dcsRoot, IReadOnlyList<string> savedGames, string managedRoot)
    {
        var path = SystemPaths.Canonical(target);
        if (SystemPaths.IsUnderOrSame(path, dcsRoot) || SystemPaths.IsUnderOrSame(path, managedRoot)) return true;
        foreach (var folder in savedGames)
        {
            var canonical = SystemPaths.Canonical(folder);
            if (SystemPaths.IsUnderOrSame(path, canonical) && Path.GetRelativePath(canonical, path).StartsWith("DCS", StringComparison.OrdinalIgnoreCase)) return true;
        }
        return false;
    }
}
