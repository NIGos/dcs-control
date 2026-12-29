using System.Text;

namespace DcsVr.Core;

/// <summary>One path DCS Control has written, with what was there before it first touched it.</summary>
public sealed record OriginalFile
{
    public required string Path { get; init; }
    /// <summary>Folder the user authorized (bin, Config, managed state). Links below it are rejected at every write.</summary>
    public string? Root { get; init; }
    /// <summary>Hash of the original bytes; null when the path did not exist (Back to stock DCS removes it).</summary>
    public string? OriginalSha256 { get; init; }
    /// <summary>Copy of the original bytes in the originals folder; null when the original was absent.</summary>
    public string? BackupFile { get; init; }
    /// <summary>The original belonged to another program (another mod's dxgi.dll, ReShade): backed up and replaced.</summary>
    public bool Foreign { get; init; }
    /// <summary>A file identical to one of DCS Control's own components was there (left by an earlier install or
    /// another copy of the app's state): it counts as absent, so Back to stock DCS removes it.</summary>
    public bool Leftover { get; init; }
    /// <summary>options.lua: only these settings are owned. Setting path to its original literal (null: it was absent).
    /// Back to stock DCS sets back only these keys and keeps every other edit.</summary>
    public Dictionary<string, string?>? Settings { get; set; }
    /// <summary>Log files the installed component writes at runtime. Back to stock DCS removes them with it.</summary>
    public List<string>? RuntimeLogs { get; set; }
    public DateTimeOffset Since { get; init; } = DateTimeOffset.UtcNow;
}

/// <summary>The state of DCS Control's writes: the original of every path it changed, and the profile written last.</summary>
public sealed record OriginalsBaseline
{
    public int SchemaVersion { get; init; } = 2;
    public List<OriginalFile> Files { get; init; } = [];
    /// <summary>The profile written last, complete. Null while nothing is applied or after an interrupted apply.</summary>
    public TransactionJournal? Current { get; set; }
    /// <summary>clean, applying, applied or restoring.</summary>
    public string State { get; set; } = "clean";
    public DateTimeOffset? LastActionAt { get; set; }
    public string? LastAction { get; set; }
    /// <summary>What the last complete apply installed whole (path → hashes), kept while an apply or Back to stock DCS
    /// runs: a resumed run still tells the pilot's newer files from DCS Control's own. Not written while null: 0.5.10
    /// refuses unknown members, and Back to stock DCS after a downgrade must still read baseline.json.</summary>
    [System.Text.Json.Serialization.JsonIgnore(Condition = System.Text.Json.Serialization.JsonIgnoreCondition.WhenWritingNull)]
    public Dictionary<string, HashSet<string>>? LastInstalled { get; set; }
    /// <summary>The options.lua values the last complete apply installed (path → setting → value), kept like
    /// <see cref="LastInstalled"/>: a resumed Back to stock DCS still leaves a setting the pilot changed since. An apply
    /// that stops after writing options.lua leaves the values it wrote. Not written while null.</summary>
    [System.Text.Json.Serialization.JsonIgnore(Condition = System.Text.Json.Serialization.JsonIgnoreCondition.WhenWritingNull)]
    public Dictionary<string, Dictionary<string, string>>? LastInstalledSettings { get; set; }
}

/// <summary>The record of originals (baseline.json) and its previous copy cannot be read. Nothing is guessed from it:
/// applying is refused, and Back to stock DCS only removes DCS Control's own files (known by their bytes).</summary>
/// <param name="detail">What is wrong with the file, for the log and the diagnostics.</param>
/// <param name="newer">The record was written by a newer DCS Control (an unknown format), not damaged.</param>
public sealed class OriginalsDamagedException(string message, string detail, bool newer) : IOException(message)
{
    public string Detail { get; } = detail;
    public bool Newer { get; } = newer;
}

/// <param name="Action">restore (the backup is put back), remove (DCS Control created it) or settings (owned
/// options.lua settings are set back, other edits kept).</param>
public sealed record OriginalItem(string Path, string Action, bool Foreign, string? Detail);
/// <param name="State">clean, applying, applied, restoring, or damaged (the record cannot be read: <paramref name="Problem"/>).</param>
public sealed record OriginalsStatus(int Count, IReadOnlyList<OriginalItem> Files, string? ProfileId, string State, DateTimeOffset? LastActionAt, string? LastAction, string Folder, TransactionJournal? Current, string? Problem = null);
/// <param name="ReplacedForeign">Files of another program this apply backed up and replaced.</param>
/// <param name="PutBack">Paths an earlier profile wrote that this one does not use: set back to their originals.</param>
public sealed record OriginalsApply(TransactionJournal Current, IReadOnlyList<string> ReplacedForeign, IReadOnlyList<string> PutBack);

/// <summary>
/// One mental model for DCS Control's writes. The first time a path is written its original is backed up (or
/// recorded as absent); later applies simply overwrite whatever is there, including files of an earlier profile,
/// leftovers and other programs' files (backed up first). Back to stock DCS puts every path back to its original
/// whatever it holds now; options.lua is handled setting by setting. Replaces the per-apply journals (folder
/// "transactions"), which are converted once on first use.
/// </summary>
/// <param name="legacyFolders">Journal folders of earlier versions, oldest data first; read once to build the originals.</param>
/// <param name="ownHashes">Hashes of DCS Control's own components: an existing file with these bytes counts as absent.</param>
public sealed class OriginalsStore(string directory, Func<IEnumerable<string>>? legacyFolders = null, Func<IReadOnlySet<string>>? ownHashes = null)
{
    public const int Schema = 2;
    public string Directory { get; } = System.IO.Path.GetFullPath(directory);
    private string BaselinePath => System.IO.Path.Combine(Directory, "baseline.json");
    /// <summary>A copy of the record from its last good save: used when baseline.json is damaged or missing.</summary>
    private string PreviousPath => BaselinePath + ".prev";
    public const string DamagedMessage = "DCS Control's record of the files it changed in DCS is damaged, so nothing was written. Press Back to stock DCS under Help: it removes DCS Control's own files and starts a new record.";
    public const string NewerMessage = "DCS Control's record of the files it changed in DCS was written by a newer version. Install that version again to go back to stock DCS.";
    /// <summary>What conversions and restores did, appended (kept under 1 MB).</summary>
    public string LogPath => System.IO.Path.Combine(Directory, "originals.log");

    /// <summary>The originals (converting the journals of an earlier version on first use).</summary>
    public OriginalsBaseline Read()
    {
        using var exclusive = Lock();
        return LoadCore();
    }

    /// <summary>The applied profile without locking or converting anything: for the CPU Boost helper and quick checks.</summary>
    public TransactionJournal? ReadCurrent()
    {
        try
        {
            // The previous copy when baseline.json is damaged or missing, as LoadCore reads it.
            foreach (var path in new[] { BaselinePath, PreviousPath })
            {
                if (!File.Exists(path)) continue;
                if (path == PreviousPath && File.Exists(BaselinePath) && PreviousIsStale()) return null;
                if (Parse(File.ReadAllBytes(path), out _, out var newer) is { } baseline) return baseline is { State: "applied", Current: { } current } ? current : null;
                if (newer) return null;
            }
            return null;
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException) { return null; }
    }

    /// <summary>What is recorded, for the interface, the CLI and diagnostics. A record that cannot be read is State
    /// "damaged" with the reason in Problem, never an exception: the app stays usable.</summary>
    public OriginalsStatus Status()
    {
        OriginalsBaseline baseline;
        try { baseline = Read(); }
        catch (OriginalsDamagedException e) { return new(0, [], null, "damaged", null, null, Directory, null, e.Message + " (" + e.Detail + ")"); }
        var items = baseline.Files.AsEnumerable().Reverse().Select(f => new OriginalItem(f.Path,
            f.Settings is not null ? "settings" : f.BackupFile is not null ? "restore" : "remove", f.Foreign,
            f.Settings is { Count: > 0 } settings ? string.Join(", ", settings.Keys) : f.Settings is not null ? "no settings changed now"
            : f.Foreign ? "another program's file, backed up" : f.Leftover ? "left by DCS Control earlier" : null)).ToArray();
        // An entry kept for a folder that is missing (renamed or moved) says so.
        for (var i = 0; i < items.Length; i++)
            if (baseline.Files[items.Length - 1 - i] is var kept && Parkable(kept) && RootGone(kept)) items[i] = items[i] with { Detail = "its folder is missing; the original is kept" };
        return new(items.Length, items, baseline.Current?.ProfileId, baseline.State, baseline.LastActionAt, baseline.LastAction, Directory, baseline.Current);
    }

    /// <summary>The owned options.lua settings with their original values, only to show them: read like <see cref="Status"/>,
    /// null for a record that cannot be read, never an exception. The planner uses <see cref="OwnedSettings"/>, which refuses.</summary>
    public IReadOnlyDictionary<string, string?>? RecordedSettings(string optionsPath)
    {
        try { return Find(Read(), System.IO.Path.GetFullPath(optionsPath))?.Settings; }
        catch (OriginalsDamagedException) { return null; }
    }

    /// <summary>The owned options.lua settings with their original values, for the planner (null when none).</summary>
    public IReadOnlyDictionary<string, string?>? OwnedSettings(string optionsPath)
    {
        // Matched like Apply matches (also under another spelling of the same file: a junction, subst drive, 8.3 name or
        // redirected Saved Games), so the planner sees the owned settings Apply will merge into.
        // An options.lua whose folder was renamed or moved since (DCS.openbeta to DCS) is followed first, so its recorded
        // originals stay the originals and DCS Control's own values are never read as the pilot's.
        using var exclusive = Lock();
        var baseline = LoadCore();
        var full = System.IO.Path.GetFullPath(optionsPath);
        Rehome(baseline, [System.IO.Path.GetDirectoryName(full)!], ownHashes?.Invoke() ?? new HashSet<string>());
        return Find(baseline, full)?.Settings;
    }

    /// <summary>
    /// Writes <paramref name="plan"/>: originals of paths written for the first time are backed up (and saved) before
    /// anything is written, paths an earlier profile wrote that this plan does not use are set back to their originals,
    /// then every file is overwritten. options.lua gets only the plan's settings, applied to the file as it is now.
    /// An interrupted apply leaves every original recorded: launching again or Back to stock DCS finishes the job.
    /// </summary>
    public OriginalsApply Apply(ApplyPlan plan, Action<int>? beforeWrite = null)
    {
        using var exclusive = Lock();
        var baseline = LoadCore();
        if (plan.Files.Select(f => System.IO.Path.GetFullPath(f.Path)).Distinct(StringComparer.OrdinalIgnoreCase).Count() != plan.Files.Count)
            throw new InvalidDataException("The plan contains duplicate destinations.");
        if (plan.Files.Any(f => f.Delete)) throw new InvalidDataException("A profile plan never deletes files.");
        foreach (var file in plan.Files) PathPolicy.RejectReparsePoints(file.Path, file.Root);
        var own = ownHashes?.Invoke() ?? new HashSet<string>();
        var replaced = new List<string>();
        var originals = new List<OriginalFile>();
        var superseded = new List<OriginalFile>();
        // 0. A recorded path whose folder was renamed or moved since (DCS.openbeta to DCS, a moved install) is followed to
        // where the plan writes now, when the file there still holds what DCS Control installed: it keeps its recorded
        // original instead of being captured as a first write with DCS Control's own values as "originals".
        Rehome(baseline, plan.Files.Select(f => f.Root).OfType<string>(), own, path => plan.Files
            .FirstOrDefault(f => System.IO.Path.GetFullPath(f.Path).Equals(path, StringComparison.OrdinalIgnoreCase))?.LuaChanges?.ToDictionary(c => c.Path, c => c.InstalledRaw, StringComparer.Ordinal));
        // 1. The original of every path is recorded before anything is written.
        foreach (var file in plan.Files)
        {
            var full = System.IO.Path.GetFullPath(file.Path);
            var original = Find(baseline, full);
            if (original is null)
            {
                original = Capture(file, full, own, baseline);
                baseline.Files.Add(original);
                if (original.Foreign) replaced.Add(full);
                Log($"First write of {full}: " + (original.Foreign ? "another program's file, backed up as " + original.BackupFile : original.BackupFile is not null ? "original backed up as " + original.BackupFile : original.Leftover ? "a file identical to a DCS Control component, counted as absent" : "absent before"));
            }
            else if (ReplacedSinceInstall(baseline, original, full, own, file) is { } newer)
            {
                // The pilot or another program put a newer file there after DCS Control installed its own (a ReShade
                // update, for example): that file becomes the original Back to stock DCS puts back.
                var at = baseline.Files.IndexOf(original);
                superseded.Add(original);
                original = Capture(file, full, own, baseline) with { Since = original.Since };
                baseline.Files[at] = original;
                if (original.Foreign) replaced.Add(full);
                Log($"{full} was replaced after DCS Control installed it ({newer}); the new file is backed up as {original.BackupFile}.");
            }
            if (file.LuaChanges is { } changes)
            {
                original.Settings ??= [];
                foreach (var change in changes) original.Settings.TryAdd(change.Path, change.PreviousRaw);
            }
            if (file.RuntimeLogs is { Count: > 0 } logs) original.RuntimeLogs = [.. (original.RuntimeLogs ?? []).Union(logs.Select(System.IO.Path.GetFullPath), StringComparer.OrdinalIgnoreCase)];
            originals.Add(original);
        }
        // What the last apply installed, read before the record is cleared: a stale file replaced since is the pilot's.
        var installedBefore = AllInstalledHashes(baseline);
        var settingsBefore = AllInstalledSettings(baseline);
        baseline.LastInstalled = installedBefore; baseline.LastInstalledSettings = settingsBefore;
        baseline.State = "applying"; baseline.Current = null; Save(baseline);
        // The backups of originals a newer file took over from are no longer referenced once the record is saved.
        foreach (var old in superseded) DeleteBackup(old);
        var putBack = new List<string>();
        var parked = new List<OriginalFile>();
        var index = -1;
        try
        {
            // 2. Paths an earlier profile wrote that this one does not use go back to their originals (the dxgi.dll
            // loader and dxgi2.dll prefetch fix that 0.5.4 and earlier put in bin, for example).
            var planned = new HashSet<OriginalFile>(originals, ReferenceEqualityComparer.Instance);
            foreach (var stale in baseline.Files.AsEnumerable().Reverse().Where(f => !planned.Contains(f)).ToArray())
            {
                if (RootGone(stale))
                {
                    // Something of the pilot's to give back (a backup, original settings): the entry stays until its folder
                    // is found again; Back to stock DCS names it. A file DCS Control created there has nothing to put back.
                    if (Parkable(stale)) { parked.Add(stale); continue; }
                    Log($"{stale.Root} no longer exists; {stale.Path} is not put back (DCS Control created it).");
                    baseline.Files.Remove(stale); Save(baseline);
                    continue;
                }
                try
                {
                    if (PilotsNewerFile(installedBefore, stale, own))
                        // Updated by its program after DCS Control installed its file (a ReShade update): the newer file
                        // stays, never the older original over it.
                        Log($"{stale.Path} was replaced after DCS Control installed it; the newer file is left as it is.");
                    else RestoreEntry(stale, SettingsAt(settingsBefore, stale.Path), out _, out _);
                }
                catch (Exception error) when (error is InvalidDataException or FileNotFoundException or DirectoryNotFoundException or IOException or UnauthorizedAccessException)
                {
                    // A backup that is missing or damaged (quarantined by an antivirus, for example), or a stale file that
                    // stays locked or protected (Controlled Folder Access), must not block every later apply: the entry
                    // stays listed for Back to stock DCS, which reports it.
                    Log("Could not put back " + stale.Path + ": " + error.Message);
                    continue;
                }
                // The baseline forgets the entry before its backup goes: a crash in between leaves an unused backup,
                // never an entry pointing at a deleted one.
                baseline.Files.Remove(stale); Save(baseline); DeleteBackup(stale);
                putBack.Add(stale.Path);
            }
            // 3. Every file is written over whatever is there now.
            var entries = new List<JournalEntry>();
            for (index = 0; index < plan.Files.Count; index++)
            {
                beforeWrite?.Invoke(index);
                var file = plan.Files[index]; var original = originals[index];
                var full = System.IO.Path.GetFullPath(file.Path);
                PathPolicy.RejectReparsePoints(full, file.Root);
                var released = new List<string>();
                var merged = file.LuaChanges is { } changes ? MergeSettings(full, original, changes, SettingsAt(settingsBefore, full), released) : null;
                var installed = merged is not null ? Hashing.ContentSha256(merged) : file.Source.Sha256;
                // A file that already holds exactly these bytes (the 254 MB DLSS 5 runtime, OFXR, the engine module on a
                // re-apply that changed one INI) is not written again, nor is its source read; it is recorded exactly as a
                // written one. options.lua always goes through the merge and the write. A copied file is read only here,
                // streamed, never held whole, and replaces the file only when its bytes hash to the planned SHA-256 (FileContent.WriteTo).
                if (merged is not null) AtomicFile.Write(full, merged);
                else if (!HoldsAlready(full, file.Source.Length, installed)) file.Source.WriteTo(full);
                // Settings set back are forgotten only once the file says so: a failed write keeps their originals.
                foreach (var key in released) original.Settings!.Remove(key);
                // Recorded with the write, not only when every file is done: after an apply that stops here, Back to stock DCS
                // must know these values as DCS Control's own and not take them for the pilot's.
                if (file.LuaChanges is { } written)
                {
                    (baseline.LastInstalledSettings ??= new(StringComparer.OrdinalIgnoreCase))[SystemPaths.Canonical(full)] = InstalledValues(written);
                    Save(baseline);
                }
                entries.Add(new() { Path = full, InstalledSha256 = installed, PreviousSha256 = original.OriginalSha256, LuaChanges = file.LuaChanges, IniValues = file.IniValues, RuntimeLogs = file.RuntimeLogs, Root = file.Root is null ? null : System.IO.Path.GetFullPath(file.Root), Applied = true });
            }
            baseline.Current = new() { Id = Guid.NewGuid().ToString("N"), ProfileId = plan.ProfileId, AppVersion = ProductInfo.Version, Status = "applied", Entries = entries };
            // What was installed at a path kept for a missing folder stays known: it is the proof that finds the file again.
            baseline.LastInstalled = Only(installedBefore, parked); baseline.LastInstalledSettings = Only(settingsBefore, parked);
            baseline.State = "applied"; baseline.LastAction = "Applied " + plan.Description; baseline.LastActionAt = DateTimeOffset.UtcNow;
            Save(baseline);
            Log($"Applied {plan.ProfileId}: {entries.Count} files written, {putBack.Count} put back, {replaced.Count} other programs' files replaced.");
            return new(baseline.Current, replaced, putBack);
        }
        catch (Exception error) when (error is IOException or UnauthorizedAccessException or InvalidDataException or DecoderFallbackException or ArgumentException)
        {
            baseline.LastAction = "Apply of " + plan.Description + " stopped"; baseline.LastActionAt = DateTimeOffset.UtcNow;
            try { Save(baseline); } catch (Exception e) when (e is IOException or UnauthorizedAccessException) { }
            var where = index >= 0 && index < plan.Files.Count ? " at " + plan.Files[index].Path : "";
            Log($"Apply of {plan.ProfileId} stopped{where}: {error.Message}");
            // A protected folder gets the permission advice (Launch then asks Windows itself); a file refused although its
            // folder is writable is something else holding it.
            var folder = index >= 0 && index < plan.Files.Count ? System.IO.Path.GetDirectoryName(plan.Files[index].Path) : null;
            var advice = error is not UnauthorizedAccessException ? ""
                : folder is not null && !LaunchSafety.CanWrite(folder) ? " " + LaunchSafety.WriteAdvice(folder)
                : " Windows refused this file although its folder is writable: an antivirus or Windows Security's Controlled folder access may be holding or blocking it.";
            throw new IOException($"Applying stopped{where}: {error.Message}{advice} The original files are still backed up: launch again, or use Back to stock DCS.", error);
        }
    }

    /// <summary>
    /// Puts every path back to its original whatever it holds now: the backup is written back, a file that did not
    /// exist is removed, and options.lua gets only its owned settings back (every other edit is kept; a file that can
    /// no longer be read gets the whole original back). Each path is forgotten once restored, so an interrupted
    /// restore resumes. Paths that could not be restored (a damaged backup, a locked file) stay listed.
    /// </summary>
    /// <param name="folders">Folders in use now (the bin folder of the DCS shown, the Config and Scripts folders of its
    /// Saved Games): where a recorded path is looked for when its own folder was renamed or moved.</param>
    public RestoreResult RestoreOriginals(IEnumerable<string>? folders = null)
    {
        using var exclusive = Lock();
        var baseline = LoadCore();
        var own = ownHashes?.Invoke() ?? new HashSet<string>();
        // A recorded path whose folder was renamed or moved is followed to the file that still holds what was installed.
        Rehome(baseline, folders, own);
        // What the applied profile installed, read before the record is cleared: a file replaced since is the pilot's.
        var installed = AllInstalledHashes(baseline);
        var installedSettings = AllInstalledSettings(baseline);
        baseline.LastInstalled = installed; baseline.LastInstalledSettings = installedSettings;
        baseline.State = "restoring"; baseline.Current = null; Save(baseline);
        var problems = new List<string>();
        var told = new List<string>();
        var parked = new List<OriginalFile>();
        // Counted apart for the summary (review 10): put back, left because the pilot or another program replaced the
        // file since, and left because its folder is gone.
        int restored = 0, keptNewer = 0, folderGone = 0;
        foreach (var original in baseline.Files.AsEnumerable().Reverse().ToArray())
        {
            // A DCS install or Saved Games folder that is no longer there (removed, renamed, moved) and was not found
            // again: nothing is rebuilt there. An entry with something of the pilot's to give back (a backup, original
            // settings) stays in the record with its backup, and the result names the folder; a file DCS Control created
            // there has nothing to put back and is forgotten.
            if (RootGone(original))
            {
                if (Parkable(original))
                {
                    Log($"{original.Root} is missing; {original.Path} is not put back and stays recorded (its backup stays as {original.BackupFile ?? "none"}).");
                    parked.Add(original);
                    continue;
                }
                Log($"{original.Root} no longer exists; {original.Path} is not put back (DCS Control created it).");
                baseline.Files.Remove(original); Save(baseline); folderGone++;
                continue;
            }
            try
            {
                var newer = PilotsNewerFile(installed, original, own);
                if (newer)
                {
                    // Replaced after DCS Control installed its file (by the pilot or another program, a ReShade update for
                    // example): the newer file is left where it is, neither overwritten with the older original nor removed.
                    Log($"{original.Path} was replaced after DCS Control installed it; the newer file is left as it is.");
                }
                else
                {
                    RestoreEntry(original, SettingsAt(installedSettings, original.Path), out var note, out var wholeFile);
                    if (note is not null) Log(note);
                    if (wholeFile is not null) told.Add(wholeFile);
                }
                baseline.Files.Remove(original); Save(baseline); DeleteBackup(original);
                if (newer) keptNewer++; else restored++;
            }
            catch (Exception error) when (error is IOException or UnauthorizedAccessException or InvalidDataException)
            {
                problems.Add(FileProblem.Describe(original.Path, error));
                Log("Could not restore " + original.Path + ": " + error.Message);
            }
        }
        // What was installed at a path kept for a missing folder stays known: it is the proof that finds the file again.
        if (problems.Count == 0) { baseline.LastInstalled = Only(installed, parked); baseline.LastInstalledSettings = Only(installedSettings, parked); }
        baseline.State = problems.Count == 0 ? "clean" : "restoring";
        baseline.LastAction = RestoreSummary(restored, keptNewer, folderGone, problems.Count, parked.Count);
        baseline.LastActionAt = DateTimeOffset.UtcNow;
        Save(baseline);
        Log(baseline.LastAction + ".");
        // Said on the page also when the rest is back: what stays changed, in which folder, and what to do.
        foreach (var group in parked.GroupBy(p => p.Root!, StringComparer.OrdinalIgnoreCase))
        {
            var settings = group.Any(p => p.Settings is not null); var files = group.Count(p => p.Settings is null);
            var what = (settings ? "the DCS settings DCS Control changed" : "") + (settings && files > 0 ? " and " : "") + (files == 0 ? "" : files == 1 ? "1 file it replaced" : files + " files it replaced");
            told.Add($"Not put back: {what} in {group.Key}. This folder is missing. If you renamed or moved it, select the new DCS folder in DCS Control and press Back to stock DCS again. The originals stay saved in {Directory}.");
        }
        return new(problems.Count == 0, [.. problems, .. told], keptNewer + folderGone + parked.Count > 0 ? baseline.LastAction : null);
    }

    /// <summary>"Restored 12 original files; 2 left as you changed them; 1 in a folder that no longer exists": the parts
    /// after the first only when not zero.</summary>
    internal static string RestoreSummary(int restored, int keptNewer, int folderGone, int failed, int parked = 0)
    {
        var parts = new List<string> { $"Restored {restored} original {(restored == 1 ? "file" : "files")}" };
        if (keptNewer > 0) parts.Add($"{keptNewer} left as you changed {(keptNewer == 1 ? "it" : "them")}");
        if (folderGone > 0) parts.Add($"{folderGone} in a folder that no longer exists");
        if (parked > 0) parts.Add($"{parked} kept for a folder that is missing");
        if (failed > 0) parts.Add($"{failed} could not be restored");
        return string.Join("; ", parts);
    }

    /// <summary>Overwrites files of the applied profile with new content and records the new bytes (Pimax Play's focus
    /// values read again at launch). Only whole-file entries: no DCS settings, component INI values or deletions.</summary>
    public void UpdateInstalled(IReadOnlyList<(string Path, byte[] Content)> files)
    {
        using var exclusive = Lock();
        var baseline = LoadCore();
        if (baseline is not { State: "applied", Current: { } current }) throw new InvalidOperationException("Only an applied profile can be updated in place.");
        if (files.Select(f => System.IO.Path.GetFullPath(f.Path)).Distinct(StringComparer.OrdinalIgnoreCase).Count() != files.Count)
            throw new InvalidDataException("The update contains duplicate destinations.");
        var targets = files.Select(f =>
        {
            var full = System.IO.Path.GetFullPath(f.Path);
            var entry = current.Entries.SingleOrDefault(e => e.Path.Equals(full, StringComparison.OrdinalIgnoreCase)) ?? throw new InvalidOperationException("The applied profile does not own " + full + ".");
            if (entry.LuaChanges is not null || entry.IniValues is not null || entry.Deleted) throw new InvalidOperationException("This file cannot be updated in place: " + full);
            return (Entry: entry, f.Content);
        }).ToArray();
        foreach (var (entry, content) in targets)
        {
            PathPolicy.RejectReparsePoints(entry.Path, entry.Root);
            AtomicFile.Write(entry.Path, content);
            entry.InstalledSha256 = Hashing.BytesSha256(content);
        }
        Save(baseline);
    }

    /// <summary>
    /// Live mode (DCS may be running): overwrites component settings files of the applied profile and records the new
    /// bytes, also for files tracked by their INI values (the pupil shift layer's: the new values are recorded). Nothing
    /// is written unless the applied profile is still <paramref name="journalId"/> and every file still holds exactly
    /// <c>ExpectedSha256</c> (what it installed): an apply, a restore or an edit since the caller read them wins. Never
    /// options.lua (its settings are DCS's while it runs) and never a deleted entry.
    /// </summary>
    public void UpdateInstalledLive(string journalId, IReadOnlyList<(string Path, byte[] Content, string ExpectedSha256)> files) =>
        UpdateInstalledLive(journalId, [.. files.Select(f => new LiveFileUpdate(f.Path, f.Content, f.ExpectedSha256))]);

    /// <summary>
    /// As above; an update with <see cref="LiveFileUpdate.OwnedValues"/> is a file its component also writes (Cheeky's
    /// INI): <c>ExpectedSha256</c> is what the file held when the caller read it (not necessarily what was installed),
    /// it must still hold the owned values recorded at apply time, and the record keeps exactly the given owned values
    /// (never the component's own keys, such as its learned calibration).
    /// </summary>
    public void UpdateInstalledLive(string journalId, IReadOnlyList<LiveFileUpdate> files)
    {
        using var exclusive = Lock();
        var baseline = LoadCore();
        if (baseline is not { State: "applied", Current: { } current } || current.Id != journalId)
            throw new InvalidOperationException("The applied profile changed meanwhile; nothing was written live.");
        if (files.Select(f => System.IO.Path.GetFullPath(f.Path)).Distinct(StringComparer.OrdinalIgnoreCase).Count() != files.Count)
            throw new InvalidDataException("The update contains duplicate destinations.");
        var targets = files.Select(f =>
        {
            var full = System.IO.Path.GetFullPath(f.Path);
            var entry = current.Entries.SingleOrDefault(e => e.Path.Equals(full, StringComparison.OrdinalIgnoreCase)) ?? throw new InvalidOperationException("The applied profile does not own " + full + ".");
            if (entry.LuaChanges is not null || entry.Deleted) throw new InvalidOperationException("This file cannot be updated live: " + full);
            if (f.OwnedValues is not null)
            {
                if (entry.IniValues is null) throw new InvalidOperationException("This file has no owned values: " + full);
                if (!File.Exists(full)) throw new IOException(full + " is missing; nothing was written live.");
                var bytes = File.ReadAllBytes(full);
                if (Hashing.BytesSha256(bytes) != f.ExpectedSha256 || !IniFile.Matches(IniFile.Decode(bytes), entry.IniValues))
                    throw new IOException(full + " changed since it was read; nothing was written live.");
            }
            else if (!string.Equals(entry.InstalledSha256, f.ExpectedSha256, StringComparison.OrdinalIgnoreCase) || !File.Exists(full) || Hashing.FileSha256(full) != entry.InstalledSha256)
                throw new IOException(full + " changed since it was read; nothing was written live.");
            return (Entry: entry, f.Content, f.OwnedValues);
        }).ToArray();
        foreach (var (entry, content, owned) in targets)
        {
            PathPolicy.RejectReparsePoints(entry.Path, entry.Root);
            AtomicFile.Write(entry.Path, content);
            entry.InstalledSha256 = Hashing.BytesSha256(content);
            if (owned is not null) entry.IniValues = new Dictionary<string, string>(owned, StringComparer.OrdinalIgnoreCase);
            else if (entry.IniValues is not null) entry.IniValues = IniFile.Parse(IniFile.Decode(content));
            // Recorded after each file: a stop in between leaves every record matching its file.
            Save(baseline);
        }
        if (targets.Length > 0) Log("Live update of " + current.ProfileId + ": " + string.Join(", ", targets.Select(t => t.Entry.Path)) + ".");
    }

    /// <summary>
    /// Live mode, a moment after a write to a file its component also writes (Cheeky): when the values written are still
    /// there, the record takes the file's bytes as they are now (Kept). When the component's own save dropped one, the
    /// values are written once more into the file as it is now, if <paramref name="rewrite"/> (Rewritten), else left to
    /// the next launch (Lost). Nothing happens when the applied profile changed or a newer live write recorded other
    /// values for those keys (Superseded): a recheck never fights a later change or the component in a loop.
    /// </summary>
    public LiveRecheckOutcome RecheckInstalledLive(LiveRecheck check, bool rewrite)
    {
        using var exclusive = Lock();
        var baseline = LoadCore();
        var full = System.IO.Path.GetFullPath(check.Path);
        var entry = baseline is { State: "applied", Current: { } current } && current.Id == check.JournalId
            ? current.Entries.SingleOrDefault(e => e.Path.Equals(full, StringComparison.OrdinalIgnoreCase)) : null;
        if (entry?.IniValues is not { } owned || !File.Exists(full)
            || check.Values.Any(p => !owned.TryGetValue(p.Key, out var recorded) || recorded != p.Value)) return LiveRecheckOutcome.Superseded;
        var bytes = File.ReadAllBytes(full);
        var text = IniFile.Decode(bytes);
        if (IniFile.Matches(text, check.Values))
        {
            entry.InstalledSha256 = Hashing.BytesSha256(bytes);
            Save(baseline);
            return LiveRecheckOutcome.Kept;
        }
        // A file that does not decode exactly (a code page) is left as it is, as by the first live write.
        if (!rewrite || IniFile.Rewrite(bytes, check.Values) is not { } content)
        {
            entry.InstalledSha256 = Hashing.BytesSha256(bytes);
            // The record follows the file for the lost keys, so live results no longer count them as in effect.
            var now = IniFile.Parse(text);
            var values = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase);
            foreach (var (key, value) in owned) values[key] = value;
            foreach (var (key, value) in check.Values)
            {
                if (IniFile.Matches(text, new Dictionary<string, string> { [key] = value })) continue;
                if (now.TryGetValue(key, out var held)) values[key] = held; else values.Remove(key);
            }
            entry.IniValues = values;
            Save(baseline);
            Log("Live update of " + full + " was undone by its component; the next launch writes it.");
            return LiveRecheckOutcome.Lost;
        }
        PathPolicy.RejectReparsePoints(entry.Path, entry.Root);
        AtomicFile.Write(entry.Path, content);
        entry.InstalledSha256 = Hashing.BytesSha256(content);
        Save(baseline);
        Log("Live update of " + full + " written again: its component's own save had dropped " + string.Join(", ", check.Values.Keys.Where(k => !IniFile.Matches(text, new Dictionary<string, string> { [k] = check.Values[k] }))) + ".");
        return LiveRecheckOutcome.Rewritten;
    }

    /// <summary>
    /// Sets the applied profile's own settings in options.lua back to the installed values when they differ (DCS
    /// rewrote Max FPS, for example); every other key and the file's formatting stay. Returns the "file: key" pairs
    /// written. A file that cannot be parsed is left alone.
    /// </summary>
    public IReadOnlyList<string> RealignLuaValues()
    {
        using var exclusive = Lock();
        var baseline = LoadCore();
        if (baseline is not { State: "applied", Current: { } current }) throw new InvalidOperationException("Only an applied profile can be updated in place.");
        var written = new List<string>();
        foreach (var entry in current.Entries)
        {
            if (entry.LuaChanges is not { Count: > 0 } || !File.Exists(entry.Path)) continue;
            PathPolicy.RejectReparsePoints(entry.Path, entry.Root);
            try
            {
                var utf8 = StrictUtf8.Encoding;
                var bytes = File.ReadAllBytes(entry.Path); var text = utf8.GetString(bytes);
                var drifted = entry.LuaChanges.Where(c => LuaOptions.NormalizeLiteral(new LuaOptions(text).Get(c.Path.Split('.'))) != LuaOptions.NormalizeLiteral(c.InstalledRaw)).ToArray();
                if (drifted.Length == 0) continue;
                foreach (var change in drifted) text = new LuaOptions(text).SetLiteral(change.Path.Split('.'), change.InstalledRaw);
                _ = new LuaOptions(text);
                // An edit while the new text was prepared wins: nothing is written.
                if (Hashing.FileSha256(entry.Path) != Hashing.BytesSha256(bytes)) continue;
                var merged = utf8.GetBytes(text);
                AtomicFile.Write(entry.Path, merged);
                entry.InstalledSha256 = Hashing.BytesSha256(merged);
                written.AddRange(drifted.Select(c => System.IO.Path.GetFileName(entry.Path) + ": " + c.Path));
            }
            catch (Exception error) when (error is InvalidDataException or DecoderFallbackException or ArgumentException) { }
        }
        if (written.Count > 0) Save(baseline);
        return written;
    }

    /// <summary>
    /// Puts the pilot's own values (the originals recorded at the first apply) of <paramref name="keys"/> back in
    /// options.lua while the profile stays applied (a Launch in 2D, or after a flight), where the profile owns them. The record is left as it is on purpose:
    /// the next Launch DCS sees the profile's values missing and sets them back with <see cref="RealignLuaValues"/>, and
    /// Back to stock DCS finds the originals already there. Every other key and the file's formatting stay. Returns the
    /// "file: key" pairs written; a file that cannot be parsed is left alone.
    /// </summary>
    /// <param name="own">Every "file: key" pair that holds the pilot's own value now, written by this call or not: for
    /// <see cref="KeepPilotsChanges"/>.</param>
    /// <param name="when">For the log: "Launch in 2D".</param>
    public IReadOnlyList<string> SetPilotsValues(IReadOnlyCollection<string> keys, string when, out IReadOnlyList<string> own)
    {
        using var exclusive = Lock();
        var holds = new List<string>(); own = holds;
        var baseline = LoadCore();
        if (baseline is not { State: "applied", Current: { } current }) return [];
        var written = new List<string>();
        foreach (var entry in current.Entries)
        {
            if (entry.LuaChanges is not { Count: > 0 } || !File.Exists(entry.Path)) continue;
            var original = baseline.Files.FirstOrDefault(f => f.Settings is not null && SystemPaths.Canonical(f.Path).Equals(SystemPaths.Canonical(entry.Path), StringComparison.OrdinalIgnoreCase));
            if (original?.Settings is not { } settings) continue;
            PathPolicy.RejectReparsePoints(entry.Path, entry.Root);
            try
            {
                var utf8 = StrictUtf8.Encoding;
                var bytes = File.ReadAllBytes(entry.Path); var text = utf8.GetString(bytes);
                var changed = new List<string>(); var owned = new List<string>();
                foreach (var change in entry.LuaChanges.Where(c => keys.Contains(c.Path) && settings.ContainsKey(c.Path)))
                {
                    owned.Add(System.IO.Path.GetFileName(entry.Path) + ": " + change.Path);
                    var before = text;
                    text = SetBack(text, change.Path, settings[change.Path]);
                    if (before != text) changed.Add(change.Path);
                }
                if (changed.Count == 0) { holds.AddRange(owned); continue; }
                _ = new LuaOptions(text);
                if (Hashing.FileSha256(entry.Path) != Hashing.BytesSha256(bytes)) continue;
                AtomicFile.Write(entry.Path, utf8.GetBytes(text));
                holds.AddRange(owned);
                written.AddRange(changed.Select(c => System.IO.Path.GetFileName(entry.Path) + ": " + c));
            }
            catch (Exception error) when (error is InvalidDataException or DecoderFallbackException or ArgumentException) { }
        }
        if (written.Count > 0) Log(when + ": the pilot's own " + string.Join(", ", written) + " set; the next Launch DCS sets the profile's values back.");
        return written;
    }

    /// <summary>
    /// What the pilot changed among <paramref name="keys"/> in DCS since <see cref="SetPilotsValues"/> becomes the
    /// recorded original, so the next time and Back to stock DCS bring it back. <paramref name="own"/>: the pairs
    /// that held the pilot's value then; any other value there
    /// now is the pilot's, also one equal to the profile's (V-sync off). Of the other keys only a value that is neither
    /// the profile's nor the recorded one counts. Nothing in options.lua changes. False when options.lua cannot be parsed.
    /// </summary>
    /// <param name="when">For the log: "during a Launch in 2D".</param>
    public bool KeepPilotsChanges(IReadOnlyCollection<string> keys, IReadOnlyCollection<string> own, string when)
    {
        using var exclusive = Lock();
        var baseline = LoadCore();
        if (baseline is not { State: "applied", Current: { } current }) return true;
        var kept = new List<string>(); var read = true;
        foreach (var entry in current.Entries)
        {
            if (entry.LuaChanges is not { Count: > 0 } || !File.Exists(entry.Path) || Find(baseline, entry.Path)?.Settings is not { } settings) continue;
            try
            {
                byte[] bytes = [];
                AtomicFile.Retry(() => bytes = File.ReadAllBytes(entry.Path));
                var lua = new LuaOptions(StrictUtf8.Encoding.GetString(bytes));
                foreach (var change in entry.LuaChanges.Where(c => keys.Contains(c.Path)))
                {
                    if (!settings.TryGetValue(change.Path, out var original) || lua.Get(change.Path.Split('.')) is not { } now || SameLiteral(now, original)) continue;
                    var name = System.IO.Path.GetFileName(entry.Path) + ": " + change.Path;
                    if (SameLiteral(now, change.InstalledRaw) && !own.Contains(name)) continue;
                    settings[change.Path] = now;
                    kept.Add($"{name} {original ?? "absent"} -> {now}");
                }
            }
            catch (Exception error) when (error is InvalidDataException or DecoderFallbackException or ArgumentException) { read = false; }
        }
        if (kept.Count == 0) return read;
        Save(baseline);
        Log("Changed in DCS " + when + ", now recorded as the pilot's own: " + string.Join(", ", kept) + ".");
        return read;
    }

    private OriginalFile Capture(FileMutation file, string full, IReadOnlySet<string> own, OriginalsBaseline baseline)
    {
        var root = file.Root is null ? null : System.IO.Path.GetFullPath(file.Root);
        var settings = file.LuaChanges is null ? null : new Dictionary<string, string?>();
        if (!File.Exists(full)) return new() { Path = full, Root = root, Settings = settings };
        var bytes = File.ReadAllBytes(full);
        var hash = Hashing.BytesSha256(bytes);
        // Bytes DCS Control installs (this plan's or any of its components) are ours, whoever left them: absent. Not bytes
        // that are also Cheeky's public release (its loader, the stereo route's runtime): there they may be a Cheeky the
        // pilot installed by hand, so they are backed up and come back. DCS Control's own unrecorded copies of those are
        // removed before an apply (ControlService.SyncApplied sweeps Leftovers first).
        if (settings is null && (file.OwnedLocation || !Leftovers.UpstreamHashes.Contains(hash)
            && (hash == file.Source.Sha256 || own.Contains(hash))))
            return new() { Path = full, Root = root, Leftover = true };
        var backup = NextBackupName(baseline);
        AtomicFile.Write(System.IO.Path.Combine(Directory, backup), bytes);
        return new() { Path = full, Root = root, OriginalSha256 = hash, BackupFile = backup, Foreign = settings is null, Settings = settings };
    }

    /// <summary>options.lua as it is now, with owned settings this plan no longer changes set back to their originals and
    /// the plan's settings set to the installed values.</summary>
    private static byte[] MergeSettings(string path, OriginalFile original, IReadOnlyList<LuaValueChange> changes, IReadOnlyDictionary<string, string>? installed, List<string> released)
    {
        var utf8 = StrictUtf8.Encoding;
        var text = utf8.GetString(File.ReadAllBytes(path));
        var planned = changes.Select(c => c.Path).ToHashSet(StringComparer.Ordinal);
        var pilots = PilotsSettings(original, text, installed);
        foreach (var (key, value) in (original.Settings ?? []).Where(s => !planned.Contains(s.Key)).ToArray())
        {
            // A setting the pilot changed since keeps the pilot's value; DCS Control just stops owning it.
            if (!pilots.Contains(key)) text = SetBack(text, key, value);
            released.Add(key);
        }
        foreach (var change in changes) text = new LuaOptions(text).SetLiteral(change.Path.Split('.'), change.InstalledRaw);
        _ = new LuaOptions(text);
        return utf8.GetBytes(text);
    }

    private static string SetBack(string text, string key, string? value)
    {
        var lua = new LuaOptions(text); var keys = key.Split('.');
        var now = lua.Get(keys);
        if (LuaOptions.NormalizeLiteral(now) == LuaOptions.NormalizeLiteral(value)) return text;
        return value is null ? lua.Remove(keys) : lua.SetLiteral(keys, value);
    }

    /// <summary>The owned settings the pilot (or DCS) changed after DCS Control installed its value: they hold neither
    /// that value nor the original. Back to stock DCS leaves them as they are. Settings without a recorded installed value
    /// (an older record) are not listed: they go back as before.</summary>
    private static HashSet<string> PilotsSettings(OriginalFile original, string text, IReadOnlyDictionary<string, string>? installed)
    {
        var pilots = new HashSet<string>(StringComparer.Ordinal);
        if (installed is null || original.Settings is not { Count: > 0 }) return pilots;
        var lua = new LuaOptions(text);
        foreach (var (key, value) in original.Settings)
        {
            if (!installed.TryGetValue(key, out var mine)) continue;
            var now = lua.Get(key.Split('.'));
            if (!SameLiteral(now, mine) && !SameLiteral(now, value)) pilots.Add(key);
        }
        return pilots;
    }

    private static bool SameLiteral(string? a, string? b)
    {
        try { return LuaOptions.NormalizeLiteral(a) == LuaOptions.NormalizeLiteral(b); }
        catch (InvalidDataException) { return a == b; }
    }

    /// <summary>The installed options.lua values recorded for <paramref name="path"/> (null when none are known).</summary>
    private static IReadOnlyDictionary<string, string>? SettingsAt(Dictionary<string, Dictionary<string, string>>? settings, string path) =>
        settings is not null && settings.TryGetValue(SystemPaths.Canonical(path), out var values) ? values : null;

    /// <summary>The words of the whole-file line (RestoreEntry's wholeFile) the Back to stock headline looks for.</summary>
    public const string WholeFileMarker = "the whole file from before DCS Control's first change was put back";

    /// <summary>Puts one path back to its original. <paramref name="note"/> says when options.lua could not be read and the
    /// whole original file was written back, or which settings the pilot changed since were left as they are.</summary>
    /// <param name="wholeFile">For the pilot: options.lua could not be read, so the whole file from the first apply was
    /// written back (settings changed since are only in the kept copy).</param>
    private void RestoreEntry(OriginalFile original, IReadOnlyDictionary<string, string>? installedSettings, out string? note, out string? wholeFile)
    {
        note = null; wholeFile = null;
        // Its folder is missing but not removed (RootGone said no: a drive or top folder that is not there now, an unmounted
        // volume): nothing is rebuilt there and the entry stays listed until the folder is back.
        if (original.Root is { } root && !System.IO.Directory.Exists(root))
            throw new IOException("Its folder " + root + " is not available now (an offline or unmounted drive); it stays listed for Back to stock DCS.");
        PathPolicy.RejectReparsePoints(original.Path, original.Root);
        // Temporary files a crash or power loss left in this folder go first, so a folder DCS Control created ends up empty.
        RemoveInterruptedWrites(System.IO.Path.GetDirectoryName(original.Path));
        byte[] Backup()
        {
            var bytes = File.ReadAllBytes(PathPolicy.UnderRoot(Directory, original.BackupFile!));
            if (Hashing.BytesSha256(bytes) != original.OriginalSha256) throw new InvalidDataException("The backup of this file is damaged; it was left as it is.");
            return bytes;
        }
        if (original.Settings is not null)
        {
            if (!File.Exists(original.Path)) { if (original.BackupFile is not null) AtomicFile.Write(original.Path, Backup()); return; }
            var utf8 = StrictUtf8.Encoding;
            try
            {
                var current = File.ReadAllBytes(original.Path); var text = utf8.GetString(current);
                // A setting the pilot changed after DCS Control set it (in DCS's options, by hand) is the pilot's now: it stays.
                var pilots = PilotsSettings(original, text, installedSettings);
                if (pilots.Count > 0) note = $"{original.Path}: {string.Join(", ", pilots.Order(StringComparer.Ordinal))} changed after DCS Control set {(pilots.Count == 1 ? "it" : "them")}; the new value is kept.";
                // Nothing but the owned settings differs from the original: the original bytes go back exactly (a
                // setting DCS Control inserted leaves no trace of its line).
                if (pilots.Count == 0 && OnlyOwnedSettingsDiffer(original, text) is { } exact) { AtomicFile.Write(original.Path, exact); return; }
                foreach (var (key, value) in original.Settings) if (!pilots.Contains(key)) text = SetBack(text, key, value);
                _ = new LuaOptions(text);
                var merged = utf8.GetBytes(text);
                if (!merged.AsSpan().SequenceEqual(current)) AtomicFile.Write(original.Path, merged);
            }
            catch (Exception error) when (error is InvalidDataException or DecoderFallbackException or ArgumentException)
            {
                if (original.BackupFile is null) throw new InvalidDataException("The file cannot be read and has no backup: " + error.Message);
                // The file as it is now (DCS's and the pilot's later changes) is kept next to the backups first.
                var kept = KeepReplaced(original.Path);
                AtomicFile.Write(original.Path, Backup());
                note = $"{original.Path} could not be read ({error.Message}); the whole original file was put back"
                    + (kept is null ? "." : $"; the file as it was is kept as {kept}.");
                wholeFile = $"{System.IO.Path.GetFileName(original.Path)} could not be read, so {WholeFileMarker}. Settings you changed in DCS since then are not in it"
                    + (kept is null ? "." : $"; the file as it was is saved as {kept}.");
            }
            return;
        }
        if (original.BackupFile is not null) AtomicFile.Write(original.Path, Backup());
        else if (File.Exists(original.Path)) AtomicFile.Retry(() => { File.SetAttributes(original.Path, FileAttributes.Normal); File.Delete(original.Path); });
        // Runtime files first, so the folder a removed file leaves empty goes too.
        RuntimeFiles.Remove(original.Path, original.RuntimeLogs);
        if (original.BackupFile is null) RuntimeFiles.RemoveEmptyCreatedFolder(original.Path, original.Root);
    }

    /// <summary>The original options.lua bytes when the file now differs from them only in the owned settings (the
    /// original with the owned settings set to their current values is exactly the current text); null otherwise, and when the
    /// recorded settings are no longer the backup's (<see cref="KeepPilotsChanges"/>).</summary>
    private byte[]? OnlyOwnedSettingsDiffer(OriginalFile original, string current)
    {
        if (original.BackupFile is null || original.Settings is null) return null;
        try
        {
            var bytes = File.ReadAllBytes(PathPolicy.UnderRoot(Directory, original.BackupFile));
            if (Hashing.BytesSha256(bytes) != original.OriginalSha256) return null;
            var probe = StrictUtf8.Encoding.GetString(bytes);
            var now = new LuaOptions(current); var backup = new LuaOptions(probe);
            if (original.Settings.Any(s => !SameLiteral(backup.Get(s.Key.Split('.')), s.Value))) return null;
            foreach (var key in original.Settings.Keys)
            {
                var keys = key.Split('.'); var value = now.Get(keys); var lua = new LuaOptions(probe);
                probe = value is null ? lua.Remove(keys) : lua.Get(keys) == value ? probe : lua.SetLiteral(keys, value);
            }
            return probe == current ? bytes : null;
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException or InvalidDataException or DecoderFallbackException or ArgumentException) { return null; }
    }

    /// <summary>The record, or the previous copy when baseline.json is damaged or missing (then put back in its place, the
    /// damaged file kept as baseline.json.damaged-&lt;time&gt;). Throws <see cref="OriginalsDamagedException"/> when neither
    /// can be read, or when the record has a newer version's format.</summary>
    private OriginalsBaseline LoadCore()
    {
        var hasMain = File.Exists(BaselinePath);
        if (!hasMain && !File.Exists(PreviousPath)) return Convert();
        var problem = "baseline.json is missing";
        if (hasMain)
        {
            if (Parse(File.ReadAllBytes(BaselinePath), out var mainProblem, out var newer) is { } main) return main;
            problem = "baseline.json: " + mainProblem;
            if (newer) throw new OriginalsDamagedException(NewerMessage, problem, newer: true);
        }
        if (!File.Exists(PreviousPath)) throw new OriginalsDamagedException(DamagedMessage, problem + "; no previous copy", newer: false);
        if (hasMain && PreviousIsStale())
            throw new OriginalsDamagedException(DamagedMessage, problem + "; baseline.json.prev is older than the record (saved by a version that does not keep it)", newer: false);
        var bytes = File.ReadAllBytes(PreviousPath);
        if (Parse(bytes, out var previousProblem, out _) is not { } previous)
            throw new OriginalsDamagedException(DamagedMessage, problem + "; baseline.json.prev: " + previousProblem, newer: false);
        try
        {
            string? kept = null;
            if (hasMain) File.Move(BaselinePath, kept = DamagedName(), overwrite: true);
            AtomicFile.Write(BaselinePath, bytes);
            AtomicFile.Write(PreviousPath, bytes);  // written after the record again, as Save does (PreviousIsStale)
            Log($"The record of originals could not be read ({problem}); its previous copy was put back" + (kept is null ? "." : $", the damaged file is kept as {kept}."));
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException) { Log($"The record of originals could not be read ({problem}); its previous copy is used ({e.Message})."); }
        return previous;
    }

    /// <summary>Save writes baseline.json.prev right after baseline.json, so the copy is never older than the record.
    /// One that is (by more than the file system's time step) is from before saves of a version that never writes it
    /// (0.6.6 and earlier, after a round trip): adopting it would bring back an outdated record of originals.</summary>
    private bool PreviousIsStale()
    {
        try { return File.GetLastWriteTimeUtc(PreviousPath) < File.GetLastWriteTimeUtc(BaselinePath) - TimeSpan.FromSeconds(2); }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException) { return false; }
    }

    private string DamagedName() => BaselinePath + ".damaged-" + DateTime.UtcNow.ToString("yyyyMMdd-HHmmss", System.Globalization.CultureInfo.InvariantCulture);

    /// <summary>A record file's content, or null with what is wrong with it. <paramref name="newer"/>: a newer version's
    /// format (not damage).</summary>
    private static OriginalsBaseline? Parse(byte[] bytes, out string? problem, out bool newer)
    {
        problem = null; newer = false;
        try
        {
            var baseline = JsonData.Deserialize<OriginalsBaseline>(Encoding.UTF8.GetString(bytes).TrimStart('﻿'));
            if (baseline.SchemaVersion != Schema)
            {
                newer = baseline.SchemaVersion > Schema;
                problem = "unknown format " + baseline.SchemaVersion;
                return null;
            }
            if (baseline.Files is null || baseline.Files.Any(f => f is null || string.IsNullOrWhiteSpace(f.Path)) || string.IsNullOrEmpty(baseline.State))
            {
                problem = "incomplete";
                return null;
            }
            return baseline;
        }
        catch (Exception e) when (e is System.Text.Json.JsonException or InvalidDataException or NotSupportedException or ArgumentException or InvalidOperationException)
        {
            problem = e.Message;
            return null;
        }
    }

    /// <summary>Back to stock DCS with a damaged record, once DCS Control's own files are removed: the record and its
    /// previous copy are kept aside (renamed, never deleted) and a new, empty record starts, so the app can apply again.
    /// Returns the kept name; null when the record reads now (nothing set aside). Never for a newer version's record.</summary>
    public string? SetAsideDamaged()
    {
        using var exclusive = Lock();
        try { LoadCore(); return null; }
        catch (OriginalsDamagedException e) when (!e.Newer) { }
        var kept = DamagedName();
        if (File.Exists(BaselinePath)) File.Move(BaselinePath, kept, overwrite: true);
        if (File.Exists(PreviousPath)) File.Move(PreviousPath, kept + ".prev", overwrite: true);
        // A new record, so the journals of an earlier version are not converted again.
        Save(new OriginalsBaseline { LastAction = "Started a new record: the old one was damaged", LastActionAt = DateTimeOffset.UtcNow });
        Log($"The damaged record of originals was set aside as {kept}; a new record starts.");
        return kept;
    }

    /// <summary>
    /// Builds the originals from the journals of earlier versions (once). For each path the original is the backup (or
    /// absence) recorded by the oldest journal that touched it and was not restored; each owned options.lua setting
    /// likewise takes the oldest recorded value. Bytes another journal installed, or identical to a DCS Control
    /// component, count as absent. The newest applied journal becomes the applied profile. Backups are copied and
    /// checked before the baseline is written; only then is the old folder renamed (kept, never deleted).
    /// </summary>
    private OriginalsBaseline Convert()
    {
        var folders = (legacyFolders?.Invoke() ?? []).Select(System.IO.Path.GetFullPath).Distinct(StringComparer.OrdinalIgnoreCase).Where(System.IO.Directory.Exists).ToArray();
        var journals = new Dictionary<string, (TransactionJournal Journal, string Folder)>(StringComparer.OrdinalIgnoreCase);
        var notes = new List<string>();
        foreach (var folder in folders)
            foreach (var dir in System.IO.Directory.EnumerateDirectories(folder))
            {
                var path = System.IO.Path.Combine(dir, "journal.json");
                if (!File.Exists(path)) continue;
                try
                {
                    var journal = JsonData.Deserialize<TransactionJournal>(File.ReadAllText(path));
                    if (journal.ProfileId == "application") continue;
                    journals.TryAdd(journal.Id, (journal, dir));
                }
                catch (Exception e) when (e is IOException or UnauthorizedAccessException or System.Text.Json.JsonException or InvalidDataException or NotSupportedException)
                { notes.Add($"Skipped unreadable journal {path}: {e.Message}"); }
            }
        var baseline = new OriginalsBaseline();
        if (journals.Count == 0 && notes.Count == 0) return baseline;
        System.IO.Directory.CreateDirectory(Directory);
        var own = new HashSet<string>(ownHashes?.Invoke() ?? new HashSet<string>(), StringComparer.OrdinalIgnoreCase);
        // Whole files any journal installed are DCS Control's own bytes (an earlier profile's dxgi.dll, for example).
        foreach (var (journal, _) in journals.Values)
            foreach (var entry in journal.Entries.Where(e => e.LuaChanges is null && e.IniValues is null && !e.Deleted)) own.Add(entry.InstalledSha256);
        var active = journals.Values.Where(j => j.Journal.Status != "restored").OrderBy(j => j.Journal.CreatedAt).ToArray();
        notes.Add($"Converting {journals.Count} journals from {string.Join(", ", folders)}: {active.Length} not restored.");
        foreach (var (journal, folder) in active)
        {
            var live = journal.Entries.Where(e => e.Applied && !e.Reverted).ToArray();
            notes.Add($"Journal {journal.Id} ({journal.ProfileId}, {journal.CreatedAt:u}, {journal.Status}): {live.Length} files not restored.");
            foreach (var entry in live)
            {
                var existing = Find(baseline, entry.Path);
                if (existing is not null)
                {
                    if (entry.LuaChanges is not null && existing.Settings is not null)
                        foreach (var change in entry.LuaChanges)
                            if (existing.Settings.TryAdd(change.Path, change.PreviousRaw)) notes.Add($"  {entry.Path}: setting {change.Path} original {change.PreviousRaw ?? "absent"} (from this journal).");
                    if (entry.RuntimeLogs is { Count: > 0 } more) existing.RuntimeLogs = [.. (existing.RuntimeLogs ?? []).Union(more, StringComparer.OrdinalIgnoreCase)];
                    notes.Add($"  {entry.Path}: original already taken from an older journal.");
                    continue;
                }
                var settings = entry.LuaChanges?.ToDictionary(c => c.Path, c => c.PreviousRaw);
                var previous = entry.PreviousSha256;
                if (previous is not null && settings is null && own.Contains(previous))
                {
                    baseline.Files.Add(new() { Path = entry.Path, Root = entry.Root, Leftover = true, RuntimeLogs = entry.RuntimeLogs?.ToList(), Since = journal.CreatedAt });
                    notes.Add($"  {entry.Path}: its backup is a DCS Control file; original counted as absent.");
                    continue;
                }
                string? backup = null;
                if (previous is not null)
                {
                    var source = entry.BackupFile is null ? null : System.IO.Path.Combine(folder, entry.BackupFile);
                    var bytes = source is not null && File.Exists(source) ? File.ReadAllBytes(source) : null;
                    if (bytes is null || Hashing.BytesSha256(bytes) != previous)
                    {
                        notes.Add($"  {entry.Path}: the backup is missing or damaged; this path is left out (its file stays as it is).");
                        continue;
                    }
                    backup = NextBackupName(baseline);
                    AtomicFile.Write(System.IO.Path.Combine(Directory, backup), bytes);
                    if (Hashing.FileSha256(System.IO.Path.Combine(Directory, backup)) != previous) throw new IOException("A converted backup could not be verified: " + entry.Path);
                }
                baseline.Files.Add(new() { Path = entry.Path, Root = entry.Root, OriginalSha256 = previous, BackupFile = backup, Foreign = previous is not null && settings is null, Settings = settings, RuntimeLogs = entry.RuntimeLogs?.ToList(), Since = journal.CreatedAt });
                notes.Add($"  {entry.Path}: " + (settings is not null ? "settings " + string.Join(", ", settings.Select(s => s.Key + "=" + (s.Value ?? "absent"))) + (backup is null ? "" : ", whole file backed up as " + backup)
                    : backup is not null ? "original backed up as " + backup : "created by DCS Control (removed on restore)") + ".");
            }
        }
        var applied = active.Where(j => j.Journal.Status == "applied").ToArray();
        if (applied.Length > 1) notes.Add($"{applied.Length} journals were marked applied at once; the newest ({applied[^1].Journal.Id}) is the applied profile.");
        if (active.Any(j => j.Journal.Status != "applied")) notes.Add("Journals that were not cleanly restored are included: their originals come first.");
        if (applied.Length > 0)
        {
            var newest = applied[^1].Journal;
            baseline.Current = newest with { Entries = [.. newest.Entries.Where(e => e.Applied && !e.Reverted)] };
            baseline.State = "applied";
        }
        baseline.LastAction = $"Converted earlier backups: {baseline.Files.Count} original files"; baseline.LastActionAt = DateTimeOffset.UtcNow;
        Save(baseline);
        // The old folder is kept, renamed, so nothing is lost if the conversion missed something.
        var primary = folders.FirstOrDefault();
        if (primary is not null && System.IO.Path.GetDirectoryName(primary)!.Equals(System.IO.Path.GetDirectoryName(Directory), StringComparison.OrdinalIgnoreCase))
        {
            var target = primary + ".converted";
            if (System.IO.Directory.Exists(target)) target += "-" + DateTimeOffset.UtcNow.ToString("yyyyMMddHHmmss", System.Globalization.CultureInfo.InvariantCulture);
            try { System.IO.Directory.Move(primary, target); notes.Add("Kept the earlier journals as " + target + "."); }
            catch (Exception e) when (e is IOException or UnauthorizedAccessException) { notes.Add("The earlier journals stay in " + primary + " (" + e.Message + ")."); }
        }
        foreach (var other in folders.Skip(1)) notes.Add("Also read (left as it is): " + other);
        notes.Add($"Conversion done: {baseline.Files.Count} original files, applied profile {baseline.Current?.ProfileId ?? "none"}.");
        foreach (var note in notes) Log(note);
        return baseline;
    }

    /// <summary>The recorded original of a path, also when it was recorded under another spelling of the same file (a
    /// junction, subst drive or 8.3 name): two entries for one file would record DCS Control's own file as the original.</summary>
    private static OriginalFile? Find(OriginalsBaseline baseline, string path)
    {
        if (baseline.Files.FirstOrDefault(f => f.Path.Equals(path, StringComparison.OrdinalIgnoreCase)) is { } same) return same;
        var canonical = SystemPaths.Canonical(path);
        return baseline.Files.FirstOrDefault(f => SystemPaths.Canonical(f.Path).Equals(canonical, StringComparison.OrdinalIgnoreCase));
    }

    /// <summary>Copies the file at <paramref name="path"/> into the originals folder as &lt;n&gt;.replaced before it is
    /// overwritten or removed; returns the copy's path, or null when there was no file.</summary>
    private string? KeepReplaced(string path)
    {
        if (!File.Exists(path)) return null;
        System.IO.Directory.CreateDirectory(Directory);
        // Copies are kept 90 days: long enough to recover a file by hand, not forever.
        foreach (var stale in new DirectoryInfo(Directory).EnumerateFiles("*.replaced").Where(f => f.LastWriteTimeUtc < DateTime.UtcNow.AddDays(-90)))
            try { stale.Delete(); } catch (Exception e) when (e is IOException or UnauthorizedAccessException) { }
        var copy = System.IO.Path.Combine(Directory, $"{LogClock.FileName(DateTime.UtcNow)}-{Guid.NewGuid():N}"[..24] + ".replaced");
        AtomicFile.Write(copy, File.ReadAllBytes(path));
        return copy;
    }

    /// <summary>The whole files the applied profile installed, by path, with the hashes it installed there (null when no
    /// complete apply is recorded, so a later change cannot be told from DCS Control's own write). Files that only get
    /// settings or values merged in (options.lua, component INIs) are not listed: they change legitimately.</summary>
    private static Dictionary<string, HashSet<string>>? InstalledHashes(OriginalsBaseline baseline)
    {
        if (baseline.Current is not { } journal) return null;
        var installed = new Dictionary<string, HashSet<string>>(StringComparer.OrdinalIgnoreCase);
        foreach (var entry in journal.Entries.Where(e => e.LuaChanges is null && e.IniValues is null && !e.Deleted))
        {
            var path = SystemPaths.Canonical(entry.Path);
            if (!installed.TryGetValue(path, out var hashes)) installed[path] = hashes = new(StringComparer.OrdinalIgnoreCase);
            hashes.Add(entry.InstalledSha256);
        }
        return installed;
    }

    /// <summary>True when the file now at a path DCS Control installed whole is something else: neither the original,
    /// nor what DCS Control installed there, nor any of its components. Used only for another program's file that DCS
    /// Control replaced (dxgi.dll of ReShade, for example): when that program puts a newer version back, the newer one
    /// is what the pilot has, so it is not overwritten with the older original. DCS Control's own files and the files
    /// it created keep the rule that Back to stock DCS puts back exactly what was there before.</summary>
    private static bool ReplacedAfterInstall(Dictionary<string, HashSet<string>> installed, string path, string now, string? original, IReadOnlySet<string> own)
        => installed.TryGetValue(SystemPaths.Canonical(path), out var hashes) && !hashes.Contains(now)
           && !string.Equals(now, original, StringComparison.OrdinalIgnoreCase) && !own.Contains(now) && !IsCheekyLoader(path);

    /// <summary>True for a Cheeky DLSS loader (dxgi.dll) of any DCS Control version or copy (a dev build, another state
    /// folder): it names its CheekyFoveatedDLSS folder. Never the pilot's own file, so never taken as a newer original.</summary>
    private static bool IsCheekyLoader(string path)
    {
        try
        {
            if (new FileInfo(path).Length > 64L * 1024 * 1024) return false;
            return File.ReadAllBytes(path).AsSpan().IndexOf("CheekyFoveatedDLSS"u8) >= 0;
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException) { return false; }
    }

    /// <summary>The hash of the file now at <paramref name="full"/> when it was replaced after DCS Control installed its
    /// own whole file there (see <see cref="ReplacedAfterInstall"/>); null otherwise, and whenever that cannot be told (no
    /// complete apply recorded, settings files, the app's own folder).</summary>
    private static string? ReplacedSinceInstall(OriginalsBaseline baseline, OriginalFile original, string full, IReadOnlySet<string> own, FileMutation file)
    {
        // Another program's original, or a path that was empty and now holds another program's library (ReShade
        // installed there while the profile was applied). A file DCS Control created and the pilot edited is simply
        // written again.
        if (!(original.Foreign || original.BackupFile is null && IsLibrary(full)) || original.Settings is not null || file.LuaChanges is not null || file.IniValues is not null || file.OwnedLocation || !File.Exists(full)) return null;
        // After an interrupted apply the record is cleared; what that apply's predecessor installed is kept for this.
        if (AllInstalledHashes(baseline) is not { } installed) return null;
        var now = Hashing.FileSha256(full);
        if (now == file.Source.Sha256) return null;
        return ReplacedAfterInstall(installed, full, now, original.OriginalSha256, own) ? now : null;
    }

    /// <summary>The file at <paramref name="full"/> holds bytes of this length and hash now (hashed now, or earlier while
    /// its size and times stayed the same): writing them again would change nothing.</summary>
    internal static bool HoldsAlready(string full, long length, string sha256)
    {
        try { return new FileInfo(full) is { Exists: true } info && info.Length == length && Hashing.FileSha256Cached(full) == sha256; }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException) { return false; }
    }

    /// <summary>A Windows program library (starts with "MZ"): what another program (ReShade, an overlay) puts in DCS's bin.</summary>
    private static bool IsLibrary(string path)
    {
        try
        {
            if (!File.Exists(path)) return false;
            using var stream = SharedFile.Open(path);
            return stream.ReadByte() == 'M' && stream.ReadByte() == 'Z';
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException) { return false; }
    }

    /// <summary>The file now at the entry's path was put there by the pilot or another program after DCS Control installed
    /// its own: another program's newer version of its file (a ReShade update), or another program's library on a path
    /// that was empty (ReShade installed while the profile was applied). It stays where it is.</summary>
    /// <summary>The recorded install hashes with the case-insensitive comparers the live ones use (JSON loses them).</summary>
    private static Dictionary<string, HashSet<string>>? Recorded(Dictionary<string, HashSet<string>>? recorded) =>
        recorded?.ToDictionary(p => p.Key, p => new HashSet<string>(p.Value, StringComparer.OrdinalIgnoreCase), StringComparer.OrdinalIgnoreCase);
    private static Dictionary<string, Dictionary<string, string>>? Recorded(Dictionary<string, Dictionary<string, string>>? recorded) =>
        recorded?.ToDictionary(p => p.Key, p => new Dictionary<string, string>(p.Value, StringComparer.Ordinal), StringComparer.OrdinalIgnoreCase);

    /// <summary>The options.lua values the applied profile installed, by path (null when no complete apply is recorded).</summary>
    private static Dictionary<string, Dictionary<string, string>>? InstalledSettings(OriginalsBaseline baseline)
    {
        if (baseline.Current is not { } journal) return null;
        var installed = new Dictionary<string, Dictionary<string, string>>(StringComparer.OrdinalIgnoreCase);
        foreach (var entry in journal.Entries.Where(e => e.LuaChanges is { Count: > 0 }))
        {
            var path = SystemPaths.Canonical(entry.Path);
            if (!installed.TryGetValue(path, out var values)) installed[path] = InstalledValues(entry.LuaChanges!);
            else foreach (var change in entry.LuaChanges!) values[change.Path] = change.InstalledRaw;
        }
        return installed;
    }
    private static Dictionary<string, string> InstalledValues(IReadOnlyList<LuaValueChange> changes)
    {
        var values = new Dictionary<string, string>(StringComparer.Ordinal);
        foreach (var change in changes) values[change.Path] = change.InstalledRaw;
        return values;
    }

    private static bool PilotsNewerFile(Dictionary<string, HashSet<string>>? installed, OriginalFile original, IReadOnlySet<string> own)
    {
        if (installed is null || original.Settings is not null || !File.Exists(original.Path)) return false;
        if (!original.Foreign && !(original.BackupFile is null && IsLibrary(original.Path))) return false;
        return ReplacedAfterInstall(installed, original.Path, Hashing.FileSha256(original.Path), original.OriginalSha256, own);
    }

    /// <summary>The entry holds something of the pilot's to give back: original settings of options.lua, or the backup of
    /// a whole file. A file DCS Control created (nothing was there) does not.</summary>
    private static bool Parkable(OriginalFile original) => original.Settings is { Count: > 0 } || original.Settings is null && original.BackupFile is not null;

    /// <summary>What the applied profile installed whole, with what is still recorded from before (an interrupted run, or
    /// paths kept for a missing folder).</summary>
    private static Dictionary<string, HashSet<string>>? AllInstalledHashes(OriginalsBaseline baseline)
    {
        var recorded = Recorded(baseline.LastInstalled);
        if (InstalledHashes(baseline) is not { } current) return recorded;
        if (recorded is not null) foreach (var (path, hashes) in recorded) current.TryAdd(path, hashes);
        return current;
    }

    /// <summary>As <see cref="AllInstalledHashes"/>, for the options.lua values.</summary>
    private static Dictionary<string, Dictionary<string, string>>? AllInstalledSettings(OriginalsBaseline baseline)
    {
        var recorded = Recorded(baseline.LastInstalledSettings);
        if (InstalledSettings(baseline) is not { } current) return recorded;
        if (recorded is not null) foreach (var (path, values) in recorded) current.TryAdd(path, values);
        return current;
    }

    /// <summary>The part of <paramref name="installed"/> that belongs to <paramref name="entries"/> (null when none).</summary>
    private static Dictionary<string, T>? Only<T>(Dictionary<string, T>? installed, IReadOnlyCollection<OriginalFile> entries)
    {
        if (installed is null || entries.Count == 0) return null;
        var kept = new Dictionary<string, T>(StringComparer.OrdinalIgnoreCase);
        foreach (var entry in entries)
            if (installed.TryGetValue(SystemPaths.Canonical(entry.Path), out var value)) kept[SystemPaths.Canonical(entry.Path)] = value;
        return kept.Count == 0 ? null : kept;
    }

    /// <summary>
    /// Follows recorded paths whose folder was renamed or moved (DCS.openbeta to DCS in Saved Games, Saved Games moved to
    /// another drive, a renamed DCS install). The same file is looked for under the folders next to the missing one and
    /// under <paramref name="folders"/> (the ones in use now, same folder name); it is taken only with proof that it is
    /// the file DCS Control wrote: a whole file holds the bytes DCS Control installed, options.lua still holds a value DCS
    /// Control set (as recorded, or as <paramref name="planned"/> is about to set it) that differs from the original.
    /// The entry, the applied profile and the installed values then name the new place. Without proof nothing moves.
    /// </summary>
    private void Rehome(OriginalsBaseline baseline, IEnumerable<string>? folders, IReadOnlySet<string> own, Func<string, IReadOnlyDictionary<string, string>?>? planned = null)
    {
        var hints = (folders ?? []).ToArray();
        var hashes = AllInstalledHashes(baseline); var settings = AllInstalledSettings(baseline);
        var changed = false;
        for (var at = 0; at < baseline.Files.Count; at++)
        {
            var entry = baseline.Files[at];
            if (entry.Root is not { } oldRoot || !RootGone(entry)) continue;
            var relative = System.IO.Path.GetRelativePath(oldRoot, entry.Path);
            if (System.IO.Path.IsPathRooted(relative) || relative.StartsWith("..", StringComparison.Ordinal)) continue;
            foreach (var root in CandidateRoots(oldRoot, hints))
            {
                var path = System.IO.Path.GetFullPath(System.IO.Path.Combine(root, relative));
                try
                {
                    if (!File.Exists(path) || Find(baseline, path) is not null) continue;
                    PathPolicy.RejectReparsePoints(path, root);
                    if (!HoldsInstalled(entry, path, hashes, settings, own, planned?.Invoke(path))) continue;
                }
                catch (Exception e) when (e is IOException or UnauthorizedAccessException or InvalidDataException or DecoderFallbackException or ArgumentException) { continue; }
                var prefix = System.IO.Path.TrimEndingDirectorySeparator(oldRoot) + System.IO.Path.DirectorySeparatorChar;
                string Moved(string p) => p.StartsWith(prefix, StringComparison.OrdinalIgnoreCase) ? System.IO.Path.Combine(root, p[prefix.Length..]) : p;
                baseline.Files[at] = entry with { Path = path, Root = root, RuntimeLogs = entry.RuntimeLogs?.Select(Moved).ToList() };
                if (baseline.Current is { } current)
                    for (var i = 0; i < current.Entries.Count; i++)
                        if (current.Entries[i].Path.Equals(entry.Path, StringComparison.OrdinalIgnoreCase))
                            current.Entries[i] = current.Entries[i] with { Path = path, Root = root, RuntimeLogs = current.Entries[i].RuntimeLogs?.Select(Moved).ToList() };
                string from = SystemPaths.Canonical(entry.Path), to = SystemPaths.Canonical(path);
                if (hashes is not null && hashes.Remove(from, out var movedHashes)) hashes[to] = movedHashes;
                if (settings is not null && settings.Remove(from, out var movedSettings)) settings[to] = movedSettings;
                if (Recorded(baseline.LastInstalled) is { } lastHashes && lastHashes.Remove(from, out var h)) { lastHashes[to] = h; baseline.LastInstalled = lastHashes; }
                if (Recorded(baseline.LastInstalledSettings) is { } lastSettings && lastSettings.Remove(from, out var s)) { lastSettings[to] = s; baseline.LastInstalledSettings = lastSettings; }
                Log($"{oldRoot} is missing; {entry.Path} was found again as {path} (it holds what DCS Control installed) and keeps its recorded original.");
                changed = true;
                break;
            }
        }
        if (changed) Save(baseline);
    }

    /// <summary>The folders that may be <paramref name="oldRoot"/> under a new name or place: those in use now with the
    /// same folder name (bin, Config, Scripts), then the same path below each folder next to the missing one.</summary>
    private static string[] CandidateRoots(string oldRoot, IReadOnlyList<string> hints)
    {
        var full = System.IO.Path.TrimEndingDirectorySeparator(System.IO.Path.GetFullPath(oldRoot));
        var seen = new HashSet<string>(StringComparer.OrdinalIgnoreCase) { full };
        var candidates = new List<string>();
        foreach (var hint in hints)
        {
            var folder = System.IO.Path.TrimEndingDirectorySeparator(System.IO.Path.GetFullPath(hint));
            if (System.IO.Path.GetFileName(folder).Equals(System.IO.Path.GetFileName(full), StringComparison.OrdinalIgnoreCase)) candidates.Add(folder);
        }
        try
        {
            string missing = full, below = "";
            var parent = System.IO.Path.GetDirectoryName(missing);
            while (parent is not null && !System.IO.Directory.Exists(parent))
            {
                below = System.IO.Path.Combine(System.IO.Path.GetFileName(missing), below);
                missing = parent; parent = System.IO.Path.GetDirectoryName(missing);
            }
            if (parent is not null)
                candidates.AddRange(System.IO.Directory.EnumerateDirectories(parent).Take(256).Select(d => System.IO.Path.TrimEndingDirectorySeparator(System.IO.Path.Combine(d, below))));
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException) { }
        return candidates.Where(c => seen.Add(c) && System.IO.Directory.Exists(c)).ToArray();
    }

    private static readonly HashSet<string> WeakProof = new(StringComparer.Ordinal) { "graphics.maxFPS", "graphics.sync" };

    /// <summary>The file at <paramref name="path"/> is the one DCS Control wrote for <paramref name="entry"/>.</summary>
    private static bool HoldsInstalled(OriginalFile entry, string path, Dictionary<string, HashSet<string>>? hashes, Dictionary<string, Dictionary<string, string>>? settings,
        IReadOnlySet<string> own, IReadOnlyDictionary<string, string>? planned)
    {
        if (entry.Settings is { } owned)
        {
            // Proof is the values DCS Control set that a pilot's own options.lua would not have by chance: the frame limit
            // and V-sync are written by every plan and often already match, so they never count. Of the others, two must
            // match (or all, when fewer were set): one key alone could be a coincidence too (review 2026-12-13).
            var lua = new LuaOptions(StrictUtf8.Encoding.GetString(File.ReadAllBytes(path)));
            var recorded = SettingsAt(settings, entry.Path);
            int set = 0, matched = 0;
            foreach (var (key, original) in owned)
            {
                if (WeakProof.Contains(key)) continue;
                var now = lua.Get(key.Split('.'));
                var mine = new[] { recorded is not null && recorded.TryGetValue(key, out var r) ? r : null, planned is not null && planned.TryGetValue(key, out var p) ? p : null }
                    .Where(v => v is not null && !SameLiteral(v, original)).ToArray();
                if (mine.Length == 0) continue;
                set++;
                if (mine.Any(v => SameLiteral(now, v))) matched++;
            }
            return matched > 0 && matched >= Math.Min(2, set);
        }
        var hash = Hashing.FileSha256Cached(path);
        return own.Contains(hash) || hashes is not null && hashes.TryGetValue(SystemPaths.Canonical(entry.Path), out var installed) && installed.Contains(hash);
    }

    /// <summary>Removes the temporary files of writes that a crash or power loss interrupted (".dcs-vr-&lt;32 hex&gt;.tmp",
    /// AtomicFile's own name) from <paramref name="directory"/>. One written in the last seconds may be a write still
    /// going on (the CPU Boost helper's status) and stays.</summary>
    internal static void RemoveInterruptedWrites(string? directory)
    {
        try
        {
            if (directory is null || !System.IO.Directory.Exists(directory)) return;
            foreach (var file in new DirectoryInfo(directory).EnumerateFiles(".dcs-vr-*.tmp"))
            {
                if (file.Name.Length != ".dcs-vr-".Length + 32 + ".tmp".Length || !file.Name.StartsWith(".dcs-vr-", StringComparison.Ordinal) || !file.Name.EndsWith(".tmp", StringComparison.Ordinal)
                    || !file.Name.AsSpan(".dcs-vr-".Length, 32).ToString().All(Uri.IsHexDigit) || DateTime.UtcNow - file.LastWriteTimeUtc < TimeSpan.FromSeconds(10)) continue;
                try { file.Attributes = FileAttributes.Normal; file.Delete(); } catch (Exception e) when (e is IOException or UnauthorizedAccessException) { }
            }
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException) { }
    }

    /// <summary>The folder the entry was authorized under no longer exists (that DCS install or variant was removed). A
    /// drive that is only offline (an external disk, a locked volume, a network share) is not "removed": its entries stay.
    /// Neither is a root whose whole path is missing below the drive (the letter may now belong to another disk) or one
    /// that is only unreadable: removed means a parent folder still exists and lists no such folder.</summary>
    private static bool RootGone(OriginalFile original)
    {
        try
        {
            if (original.Root is not { } root || System.IO.Directory.Exists(root)) return false;
            var full = System.IO.Path.TrimEndingDirectorySeparator(System.IO.Path.GetFullPath(root));
            var volume = System.IO.Path.GetPathRoot(full);
            if (string.IsNullOrEmpty(volume) || !System.IO.Directory.Exists(volume)) return false;
            var missing = full;
            var parent = System.IO.Path.GetDirectoryName(missing);
            while (parent is not null && !System.IO.Directory.Exists(parent))
            {
                missing = parent;
                parent = System.IO.Path.GetDirectoryName(missing);
            }
            if (parent is null || string.Equals(System.IO.Path.TrimEndingDirectorySeparator(parent), System.IO.Path.TrimEndingDirectorySeparator(volume), StringComparison.OrdinalIgnoreCase)) return false;
            return !System.IO.Directory.EnumerateFileSystemEntries(parent, System.IO.Path.GetFileName(missing)).Any();
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException) { return false; }
    }

    /// <summary>A name no backup file, no entry of the record and no earlier call of this store uses: an entry whose backup
    /// went missing (quarantined by an antivirus, for example) keeps its name, and a new backup under that name would be
    /// deleted with that entry, or put back in its place.</summary>
    private string NextBackupName(OriginalsBaseline baseline)
    {
        System.IO.Directory.CreateDirectory(Directory);
        static int Number(string? name) => int.TryParse(System.IO.Path.GetFileNameWithoutExtension(name), out var n) ? n : -1;
        var next = System.IO.Directory.EnumerateFiles(Directory, "*.original").Select(Number)
            .Concat(baseline.Files.Select(f => Number(f.BackupFile))).Append(_lastBackup).Max() + 1;
        _lastBackup = next;
        return next.ToString("D4", System.Globalization.CultureInfo.InvariantCulture) + ".original";
    }
    private int _lastBackup = -1;

    private void DeleteBackup(OriginalFile original)
    {
        if (original.BackupFile is null) return;
        try { File.Delete(PathPolicy.UnderRoot(Directory, original.BackupFile)); }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException) { }
    }

    private FileStream Lock()
    {
        System.IO.Directory.CreateDirectory(Directory);
        // The CPU Boost helper or the CLI may hold it for a moment: wait up to about 5 s before giving up.
        for (var attempt = 1; ; attempt++)
        {
            try { return new FileStream(System.IO.Path.Combine(Directory, "originals.lock"), FileMode.OpenOrCreate, FileAccess.ReadWrite, FileShare.None); }
            catch (IOException e) when (attempt < 25 && (e.HResult & 0xFFFF) is 32 or 33) { Thread.Sleep(200); }
        }
    }

    private void Save(OriginalsBaseline baseline)
    {
        System.IO.Directory.CreateDirectory(Directory);
        var text = JsonData.Serialize(baseline);
        AtomicFile.WriteText(BaselinePath, text);
        // The last good save is also kept as baseline.json.prev, written after the record itself (each file atomically):
        // a record damaged later (a disk error, a sync tool, an edit by hand) or deleted falls back to it instead of
        // losing every original. A stop in between leaves it one save behind, which a resumed run handles.
        try { AtomicFile.WriteText(PreviousPath, text); }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException) { }
    }

    /// <summary>Appends a line to <see cref="LogPath"/> (Back to stock DCS's leftover sweep).</summary>
    public void AppendLog(string line) => Log(line);

    private void Log(string line)
    {
        try
        {
            System.IO.Directory.CreateDirectory(Directory);
            var info = new FileInfo(LogPath);
            if (info.Exists && info.Length > 1024 * 1024) File.Move(LogPath, LogPath + ".old", overwrite: true);
            File.AppendAllText(LogPath, $"{LogClock.Seconds(DateTimeOffset.Now)} {line}{Environment.NewLine}");
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException) { }
    }
}
