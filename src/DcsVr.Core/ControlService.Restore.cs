namespace DcsVr.Core;

// Back to stock DCS: what DCS Control wrote goes back or away.
public sealed partial class ControlService
{
    /// <summary>DCS Control's files in DCS's bin folders and in Saved Games that the record of originals does not list (the
    /// record was lost: a reinstalled Windows, a cleaned %LOCALAPPDATA%). Looks only in the DCS of
    /// <paramref name="dcsExecutable"/> (bin and bin-mt) and the Saved Games DCS folder of <paramref name="optionsPath"/>
    /// (…\Config\options.lua), and in those of the applied profile; never in folders found otherwise, so a service on
    /// another state folder (tests, the interface check) cannot touch the pilot's real install. Back to stock DCS removes
    /// them.</summary>
    public IReadOnlyList<LeftoverFile> LeftoverFiles(string? dcsExecutable, string? optionsPath)
    {
        // A damaged record lists nothing: every DCS Control file found by its bytes counts (Back to stock DCS removes them).
        OriginalsBaseline? baseline;
        try { baseline = Originals.Read(); } catch (OriginalsDamagedException) { baseline = null; }
        var applied = baseline?.Current is null ? null : ReadAppliedProfile();
        static string? Up(string? path, int levels)
        {
            if (string.IsNullOrWhiteSpace(path)) return null;
            var result = Path.GetFullPath(path);
            for (var i = 0; i < levels && result is not null; i++) result = Path.GetDirectoryName(result);
            return result;
        }
        var bins = new[] { dcsExecutable, applied?.Executable }.Select(e => Up(e, 2)).OfType<string>()
            .SelectMany(root => new[] { Path.Combine(root, "bin"), Path.Combine(root, "bin-mt") });
        var savedGames = new[] { optionsPath, applied?.OptionsPath }.Select(o => Up(o, 2)).OfType<string>();
        return Leftovers.Find(bins, savedGames, OwnHashes(), baseline?.Files.Select(f => f.Path) ?? []);
    }
    /// <summary>Back to stock DCS: every path DCS Control changed goes back to what was there before it first wrote
    /// it, whatever it holds now (owned options.lua settings only, other edits kept). Refused only while DCS runs.</summary>
    /// <param name="dcsExecutable">The DCS the app shows (detected or chosen) and <paramref name="optionsPath"/> its
    /// options.lua: that install and Saved Games folder are also searched for DCS Control's files the record does not
    /// list (<see cref="LeftoverFiles"/>), which are removed once every recorded path is back.</param>
    public RestoreResult RestoreOriginals(string? dcsExecutable = null, string? optionsPath = null)
    {
        var originals = Originals;
        OriginalsDamagedException? damaged = null;
        IEnumerable<string> recorded;
        try { recorded = originals.Read().Files.Select(f => f.Path).ToArray(); } catch (OriginalsDamagedException e) { damaged = e; recorded = []; }
        var leftoverPaths = LeftoverFiles(dcsExecutable, optionsPath).Select(f => f.Path).ToArray();
        // Everything recorded and every leftover goes back or away: all of it is written.
        EnsureDcsClosed(recorded.Concat(leftoverPaths).Append(ManagedRoot), ManagedRoot, writes: () => recorded.Concat(leftoverPaths));
        if (damaged is not null) return RestoreWithDamagedRecord(originals, damaged, dcsExecutable, optionsPath);
        // A file held now is reported by the restore below, which then stays incomplete; the flag stays with it.
        try { KeepMonitorChanges(); KeepFlightOnlyChanges(profileUsesThem: File.Exists(FlightOnlyFlagPath)); }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException) { originals.AppendLog("Settings changed in DCS could not be read: " + e.Message); }
        // The folders in use now: a recorded path whose own folder was renamed or moved since is looked for there.
        var config = string.IsNullOrWhiteSpace(optionsPath) ? null : Path.GetDirectoryName(Path.GetFullPath(optionsPath));
        var savedGames = config is null ? null : Path.GetDirectoryName(config);
        var result = originals.RestoreOriginals(new[] { string.IsNullOrWhiteSpace(dcsExecutable) ? null : Path.GetDirectoryName(Path.GetFullPath(dcsExecutable)), config, savedGames is null ? null : Path.Combine(savedGames, "Scripts") }.OfType<string>());
        if (result.Complete) { TryDelete(MonitorFlagPath); TryDelete(FlightOnlyFlagPath); }
        if (result.Complete && LeftoverFiles(dcsExecutable, optionsPath) is { Count: > 0 } leftovers)
        {
            RemoveInterruptedWrites(leftovers);
            var problems = Leftovers.Remove(leftovers, originals.AppendLog);
            originals.AppendLog($"Removed {leftovers.Count(f => !File.Exists(f.Path))} of {leftovers.Count} DCS Control files the record did not list.");
            if (problems.Count > 0) result = result with { Complete = false, Conflicts = [.. result.Conflicts, .. problems] };
        }
        // A saved runtime copy forgotten while this profile was applied is deleted once nothing installed uses it.
        if (result.Complete && !AppliedUsesSavedRuntime())
            try { SavedRuntime.RemoveForgotten(); } catch (Exception e) when (e is IOException or UnauthorizedAccessException) { }
        // DCS is back to stock either way; a layer folder that could not go is said in the result (still complete).
        if (result.Complete && RemoveUnusedLayerFolder(originals, recorded) is { } kept) result = result with { Conflicts = [.. result.Conflicts, kept] };
        return result;
    }
    /// <summary>The ASCII layer folder in ProgramData goes with Back to stock DCS once the record lists nothing in it (the
    /// usual folder in the state root stays, as always): this session's, and one an earlier session used that the record
    /// named before the restore (<paramref name="recordedBefore"/>; the folder is chosen again in every session). Returns
    /// why a folder stayed when it should have gone (also logged).</summary>
    private string? RemoveUnusedLayerFolder(OriginalsStore originals, IEnumerable<string>? recordedBefore = null)
    {
        IEnumerable<string> recorded;
        try { recorded = originals.Read().Files.Select(f => f.Path).ToArray(); } catch (OriginalsDamagedException) { return null; }
        var folders = new[] { LayerFolder }.Concat(LayerLocation.RecordedProgramData(recordedBefore ?? []))
            .DistinctBy(f => Path.TrimEndingDirectorySeparator(Path.GetFullPath(f.Path)), StringComparer.OrdinalIgnoreCase);
        string? kept = null;
        foreach (var folder in folders)
            if (LayerLocation.RemoveUnused(folder, recorded, why => kept = why)) originals.AppendLog("Removed " + folder.Path + ", the OpenXR layer folder for DCS.");
        if (kept is not null) originals.AppendLog(kept);
        return kept;
    }
    /// <summary>Temporary files of interrupted writes go from the folders of DCS Control's files that are about to be
    /// removed, so the folders it created end up empty.</summary>
    private static void RemoveInterruptedWrites(IEnumerable<LeftoverFile> leftovers)
    {
        foreach (var folder in leftovers.Select(f => Path.GetDirectoryName(f.Path)).OfType<string>().Distinct(StringComparer.OrdinalIgnoreCase)) OriginalsStore.RemoveInterruptedWrites(folder);
    }
    /// <summary>Back to stock DCS when the record of originals cannot be read: nothing is guessed from it. DCS Control's own
    /// files (known by their bytes) are removed from the DCS shown and its Saved Games folder, then the damaged record is
    /// set aside and a new one starts. DCS settings in options.lua and other programs' files it had replaced cannot be put
    /// back; the result says so. A newer version's record is left alone.</summary>
    private RestoreResult RestoreWithDamagedRecord(OriginalsStore originals, OriginalsDamagedException damaged, string? dcsExecutable, string? optionsPath)
    {
        originals.AppendLog("Back to stock DCS with an unreadable record of originals: " + damaged.Detail);
        if (damaged.Newer) return new(false, [damaged.Message]);
        var leftovers = LeftoverFiles(dcsExecutable, optionsPath);
        RemoveInterruptedWrites(leftovers);
        var problems = Leftovers.Remove(leftovers, originals.AppendLog);
        originals.AppendLog($"Removed {leftovers.Count(f => !File.Exists(f.Path))} of {leftovers.Count} DCS Control files found by their contents.");
        if (problems.Count > 0) return new(false, ["The record of original files is damaged. Some of DCS Control's files could not be removed:", .. problems]);
        var kept = originals.SetAsideDamaged();
        var keptLayers = RemoveUnusedLayerFolder(originals);
        return new(true, [$"The record of original files was damaged, so only DCS Control's own files were removed ({(leftovers.Count == 0 ? "none were found in DCS" : leftovers.Count == 1 ? "1 file" : leftovers.Count + " files")}). DCS settings it changed in options.lua and other programs' files it replaced were not put back: check them in DCS.",
            kept is null ? "The record reads again." : "The damaged record and the saved originals are kept in " + Path.GetDirectoryName(kept) + " (" + Path.GetFileName(kept) + "); a new record starts.", .. keptLayers is null ? Array.Empty<string>() : [keptLayers]]);
    }
    private static void TryDelete(string path)
    {
        try { File.Delete(path); } catch (Exception e) when (e is IOException or UnauthorizedAccessException) { }
    }
}
