using System.Diagnostics;
using System.Text;

namespace DcsVr.Core;

public sealed record ReleaseFile(string Path, string Sha256, long Bytes);
/// <param name="Commit">The commit the release was built from, "-dirty" after it when the tree had uncommitted changes
/// (scripts/build-release.ps1); null in releases before 0.7 (0.6.6 and earlier) and in a build outside a git checkout. A record, never a condition.</param>
public sealed record ReleaseManifest(int SchemaVersion, string Product, string Version, List<ReleaseFile> Files, string? Commit = null);

/// <summary>Installs only application payload files. Never changes DCS, registry, or VR drivers.</summary>
public sealed class ApplicationInstaller(string destination)
{
    public string Root { get; } = ValidateRoot(destination);
    public TransactionStore Transactions => new(Path.Combine(Root, ".installer"));
    /// <summary>The command at the top of the downloaded release that runs the installer; not copied into an installation.</summary>
    public const string InstallCommand = "Install DCS Control.cmd";
    public static string DefaultDestination => Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "Programs/DcsControl");
    public static ReleaseManifest VerifySource(string source)
    {
        var root = Path.GetFullPath(source);
        var manifest = JsonData.Deserialize<ReleaseManifest>(File.ReadAllText(Path.Combine(root, "release-manifest.json")));
        // Releases before 0.5.0 were published as DcsVrControl (DCS VR Control).
        if (manifest.Product is not ("DcsControl" or "DcsVrControl") || manifest.SchemaVersion != 1 || manifest.Files.Count == 0 || manifest.Files.Count > 10000)
            throw new InvalidDataException("Invalid release manifest.");
        var names = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        foreach (var file in manifest.Files)
        {
            var path = PathPolicy.UnderRoot(root, file.Path);
            if (!names.Add(path) || file.Path.StartsWith(".installer", StringComparison.OrdinalIgnoreCase) || file.Path.Equals("installation.json", StringComparison.OrdinalIgnoreCase))
                throw new InvalidDataException("Invalid or duplicate payload path.");
            if (new FileInfo(path).Length != file.Bytes || Hashing.FileSha256(path) != file.Sha256)
                throw new InvalidDataException("Release integrity failed: " + file.Path);
        }
        return manifest;
    }
    /// <param name="stateRoot">The app's state folder when this installation is the pilot's own (the CLI decides):
    /// before a newer version's first start, the draft and presets are copied as the replaced version left them
    /// (<see cref="Rollback.Snapshot"/>), so going back finds settings that version can read. Null: no copy.</param>
    /// <param name="movedStateRoot">Resolves the pilot's state only when the verified former application folder is absent.</param>
    public TransactionJournal Install(string source, Action<int>? beforeWrite = null, string? stateRoot = null,
        Func<string, string?>? movedStateRoot = null)
    {
        EnsureAppClosed();
        var sourceRoot = Path.GetFullPath(source).TrimEnd(Path.DirectorySeparatorChar);
        if (Root.Equals(sourceRoot, StringComparison.OrdinalIgnoreCase) || Root.StartsWith(sourceRoot + Path.DirectorySeparatorChar, StringComparison.OrdinalIgnoreCase) || sourceRoot.StartsWith(Root + Path.DirectorySeparatorChar, StringComparison.OrdinalIgnoreCase))
            throw new InvalidDataException("Source and destination must be separate application folders.");
        var manifest = VerifySource(sourceRoot);
        // Journals an earlier update left before its consolidated baseline (cut short while pruning) go first.
        PruneSuperseded();
        var journals = Live(Transactions.List());
        journals = RebaseMovedBaseline(journals, out var previousRoot, out var movedBaseline);
        ValidateJournalScope(journals);
        if (stateRoot is null && previousRoot is not null)
            stateRoot = movedStateRoot?.Invoke(previousRoot);
        // An update cut short (power loss, the setup ended) is rolled back first, so the next update can run.
        var interrupted = Interrupted(journals);
        // A reinstall takes this same path, so the message says what clears it instead (a file held open, most often).
        foreach (var journal in interrupted)
            if (Transactions.Restore(journal.Id) is { Complete: false } failed)
                throw new InvalidOperationException("The interrupted application update could not be rolled back" + (failed.Conflicts.Count > 0 ? " (" + failed.Conflicts[0] + ")" : "")
                    + ". Close DCS Control and anything using its folder, then run the setup again; if it keeps failing, report it with the logs.");
        if (interrupted.Length > 0) journals = Live(Transactions.List());
        // Read here, not before: an update ended after its last file had already written the new version's number.
        var replaced = InstalledVersion();
        if (journals.Any(j => j.Status is not ("applied" or "restored"))) throw new InvalidOperationException("Restore the interrupted application installation before updating.");
        var owned = CurrentOwned(journals);
        foreach (var entry in owned.Values) VerifyOwned(entry, Root);
        var changes = new List<FileMutation>();
        // Files this release has with the bytes already installed: neither rewritten nor backed up, only carried into the
        // consolidated baseline.
        var unchanged = new List<JournalEntry>();
        var payload = manifest.Files.Where(f => !f.Path.Equals(InstallCommand, StringComparison.OrdinalIgnoreCase)).ToArray();
        foreach (var file in payload)
        {
            var path = PathPolicy.UnderRoot(Root, file.Path);
            var old = owned.GetValueOrDefault(path);
            if (File.Exists(path) && old is null) throw new IOException("Existing unowned file retained: " + path);
            // VerifyOwned above checked that the file holds old.InstalledSha256.
            if (old is { Deleted: false } && File.Exists(path) && string.Equals(old.InstalledSha256, file.Sha256, StringComparison.OrdinalIgnoreCase))
            { unchanged.Add(new() { Path = path, InstalledSha256 = old.InstalledSha256, Root = Root, Applied = true }); continue; }
            // The bytes installed are checked again: VerifySource read the files earlier, by path.
            var bytes = File.ReadAllBytes(PathPolicy.UnderRoot(sourceRoot, file.Path));
            if (bytes.LongLength != file.Bytes || Hashing.BytesSha256(bytes) != file.Sha256) throw new InvalidDataException("Release integrity failed: " + file.Path);
            changes.Add(new(path, old is null || old.Deleted || !File.Exists(path) ? null : old.InstalledSha256, bytes, "Application payload", Root: Root));
        }
        var ledger = PathPolicy.UnderRoot(Root, "installation.json");
        var retainedPaths = payload.Select(f => PathPolicy.UnderRoot(Root, f.Path)).Append(ledger).ToHashSet(StringComparer.OrdinalIgnoreCase);
        foreach (var obsolete in owned.Values.Where(e => !e.Deleted && !retainedPaths.Contains(e.Path) && File.Exists(e.Path)))
            changes.Add(new(obsolete.Path, obsolete.InstalledSha256, Array.Empty<byte>(), "Remove obsolete owned application file", Delete: true, Root: Root));
        var previousLedger = owned.GetValueOrDefault(ledger);
        if (File.Exists(ledger) && previousLedger is null) throw new IOException("Unowned installation ledger retained.");
        var ledgerBytes = Encoding.UTF8.GetBytes(JsonData.Serialize(manifest));
        if (previousLedger is { Deleted: false } && File.Exists(ledger) && previousLedger.InstalledSha256 == Hashing.BytesSha256(ledgerBytes))
            unchanged.Add(new() { Path = ledger, InstalledSha256 = previousLedger.InstalledSha256, Root = Root, Applied = true });
        else changes.Add(new(ledger, previousLedger?.InstalledSha256, ledgerBytes, "Application installation ledger", Root: Root));
        // Keep the old location available for another attempt if validation fails.
        if (movedBaseline is not null) Transactions.Replace(movedBaseline);
        var applied = Transactions.Apply(new("application", "DCS Control " + manifest.Version, changes, new Dictionary<string, string>(), ""), beforeWrite);
        var baseline = Consolidate(applied, unchanged);
        // What this version replaced, for Go back (one step). The state copy only on the way up: on the way down the
        // app has already put the earlier version's settings in place. Neither can fail the installation.
        if (replaced is not null && ReleaseVersion.Parse(manifest.Version) is { } installed && ReleaseVersion.Parse(replaced) is { } before && installed.CompareTo(before) != 0)
        {
            var now = DateTimeOffset.UtcNow;
            Rollback.Record(Root, replaced, manifest.Version, now);
            // An install that changed the version ends any going back: the note above may not have been written, and
            // the next start must not take this for a going back that did not happen.
            if (stateRoot is not null) Rollback.Forget(stateRoot);
            if (stateRoot is not null && installed.CompareTo(before) > 0)
                try { Rollback.Snapshot(stateRoot, replaced, setAside: false, now); }
                catch (Exception e) when (e is IOException or UnauthorizedAccessException) { }
        }
        return baseline;
    }

    /// <summary>What the app says at start when <see cref="Unfinished"/>.</summary>
    public const string UnfinishedMessage = "A DCS Control update did not finish, so files of two versions may be mixed here.\n\nRun the setup again to complete it. If a setup is running right now, let it finish first.\n\nStart DCS Control anyway?";

    /// <summary>Whether an installation or update of <see cref="Root"/> began and did not end: its setup was ended while
    /// it wrote files (or is writing them now), or its rollback met files it could not put back. The files are then a
    /// mix of two versions until a setup runs again (<see cref="Install"/> rolls the unfinished one back first). Read
    /// only, never throws: the app asks at start.</summary>
    public bool Unfinished()
    {
        try { return Interrupted(Live(Transactions.List())).Length > 0; }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException or InvalidDataException or System.Text.Json.JsonException or NotSupportedException) { return false; }
    }

    /// <summary>The app's question at start: whether the installation above <paramref name="appBaseDirectory"/> (the
    /// files\ folder the app runs from) is <see cref="Unfinished"/>. False for a folder that was never installed into
    /// (an unzipped copy has no .installer) and for one that cannot be read. Never throws.</summary>
    public static bool UnfinishedAbove(string appBaseDirectory)
    {
        try
        {
            var installation = Path.GetDirectoryName(Path.TrimEndingDirectorySeparator(Path.GetFullPath(appBaseDirectory)));
            return installation is not null && Directory.Exists(Path.Combine(installation, ".installer")) && new ApplicationInstaller(installation).Unfinished();
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException or ArgumentException or InvalidDataException or NotSupportedException) { return false; }
    }

    /// <summary>The journals of an install, update or rollback that began and did not end. Install and Uninstall roll
    /// these back first; <see cref="Unfinished"/> reports them.</summary>
    private static TransactionJournal[] Interrupted(IReadOnlyList<TransactionJournal> journals) =>
        journals.Where(j => j.Status is "prepared" or "applying" or "restore-conflicts").ToArray();

    /// <summary>The version installed in <see cref="Root"/> (its ledger, installation.json); null when there is none.</summary>
    public string? InstalledVersion()
    {
        try
        {
            var ledger = Path.Combine(Root, "installation.json");
            if (!File.Exists(ledger)) return null;
            using var document = System.Text.Json.JsonDocument.Parse(File.ReadAllText(ledger));
            return document.RootElement.TryGetProperty("version", out var version) && version.ValueKind == System.Text.Json.JsonValueKind.String ? version.GetString() : null;
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException or System.Text.Json.JsonException) { return null; }
    }

    /// <summary>Whether <see cref="Root"/> is the pilot's own installation: the standard folder, or the one Settings >
    /// Apps names. Only then does an update copy the app's settings (a test installation in a scratch folder never
    /// touches them).</summary>
    public bool IsRegistered() => IsRegistered(Root);

    public static bool IsRegistered(string root)
    {
        if (root.Equals(Path.GetFullPath(DefaultDestination).TrimEnd(Path.DirectorySeparatorChar), StringComparison.OrdinalIgnoreCase)) return true;
        try
        {
            using var key = Microsoft.Win32.Registry.CurrentUser.OpenSubKey(@"Software\Microsoft\Windows\CurrentVersion\Uninstall\DcsControl");
            return key?.GetValue("InstallLocation") is string location && Path.IsPathFullyQualified(location)
                && root.Equals(Path.GetFullPath(location).TrimEnd(Path.DirectorySeparatorChar), StringComparison.OrdinalIgnoreCase);
        }
        catch (Exception e) when (e is System.Security.SecurityException or IOException or UnauthorizedAccessException or ArgumentException) { return false; }
    }

    /// <summary>
    /// After an update has applied, its journal becomes the installation's only baseline: every owned file is listed once
    /// as created by it, with no backup, and the earlier journals and this one's backups go. That is exact, because the
    /// install folder is dedicated (Install refuses a file it does not own), so before the first install nothing of
    /// DCS Control's was there: Uninstall restoring this journal removes every file. Without it each update kept a full
    /// copy of the version before it in .installer, forever. The baseline is written first, in one atomic file write;
    /// from then on the earlier journals no longer count (<see cref="Live"/>), so stopping before they are deleted is
    /// harmless and the next install finishes the pruning.
    /// </summary>
    private TransactionJournal Consolidate(TransactionJournal applied, IReadOnlyList<JournalEntry> unchanged)
    {
        var entries = applied.Entries.Where(e => e.Applied && !e.Reverted && !e.Deleted)
            .Select(e => e with { PreviousSha256 = null, BackupFile = null, LuaChanges = null, RuntimeLogs = null })
            .Concat(unchanged).ToList();
        var baseline = applied with { Consolidated = true, Entries = entries };
        Transactions.Replace(baseline);
        try { Transactions.DeleteBackups(baseline.Id); PruneSuperseded(); }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException) { /* finished by the next install */ }
        return baseline;
    }

    /// <summary>The journals that count: from the newest consolidated baseline on (all of them before the first one).</summary>
    private static IReadOnlyList<TransactionJournal> Live(IReadOnlyList<TransactionJournal> journals)
    {
        var baseline = journals.Where(j => j.Consolidated && j.Status == "applied").OrderByDescending(j => j.CreatedAt).FirstOrDefault();
        return baseline is null ? journals : journals.Where(j => j.Id == baseline.Id || j.CreatedAt > baseline.CreatedAt).ToArray();
    }

    /// <summary>Deletes the journals a consolidated baseline superseded, and what an update cut off before its journal left.</summary>
    private void PruneSuperseded()
    {
        Transactions.DeleteUnrecorded();
        var all = Transactions.List();
        var live = Live(all).Select(j => j.Id).ToHashSet(StringComparer.OrdinalIgnoreCase);
        foreach (var journal in all.Where(j => !live.Contains(j.Id))) Transactions.Delete(journal.Id);
    }
    public RestoreResult Uninstall() => Uninstall(out _);

    /// <param name="previousRoot">The verified former application folder, when it no longer exists.</param>
    public RestoreResult Uninstall(out string? previousRoot)
    {
        EnsureAppClosed();
        var journals = Live(Transactions.List());
        journals = RebaseMovedBaseline(journals, out previousRoot, out var movedBaseline);
        ValidateJournalScope(journals);
        if (!journals.Any(j => j.Status != "restored")) throw new InvalidOperationException("No application installation to restore.");
        // An update cut short is rolled back first, as before an update, so its half-written files are not "modified".
        var interrupted = Interrupted(journals);
        foreach (var journal in interrupted)
            if (Transactions.Restore(journal.Id) is { Complete: false } partial) return partial;
        if (interrupted.Length > 0) journals = Live(Transactions.List());
        foreach (var entry in CurrentOwned(journals).Values) VerifyOwned(entry, Root);
        if (movedBaseline is not null) Transactions.Replace(movedBaseline);
        foreach (var journal in journals.Where(j => j.Status != "restored"))
        {
            var result = Transactions.Restore(journal.Id);
            if (!result.Complete) return result;
        }
        try { File.Delete(Rollback.RecordPath(Root)); } catch (Exception e) when (e is IOException or UnauthorizedAccessException) { }
        return new(true, []);
    }
    private static Dictionary<string, JournalEntry> CurrentOwned(IReadOnlyList<TransactionJournal> journals)
    {
        var result = new Dictionary<string, JournalEntry>(StringComparer.OrdinalIgnoreCase);
        foreach (var journal in journals.Where(j => j.Status != "restored"))
        foreach (var entry in journal.Entries.Where(e => e.Applied && !e.Reverted)) result.TryAdd(entry.Path, entry);
        return result;
    }
    // A moved folder still has absolute paths from the previous location. Rebase only a completed baseline whose
    // entries match the local release ledger and whose remaining payload is unmodified. An interrupted journal can contain
    // backups and delete operations tied to its original destination, so it still has to be recovered there.
    private IReadOnlyList<TransactionJournal> RebaseMovedBaseline(IReadOnlyList<TransactionJournal> journals,
        out string? previousLocation, out TransactionJournal? movedBaseline)
    {
        previousLocation = null;
        movedBaseline = null;
        if (journals is not [ { Consolidated: true, Status: "applied", ProfileId: "application" } journal ] ||
            journal.Entries.FirstOrDefault()?.Root is not { } previousRoot ||
            !Path.IsPathFullyQualified(previousRoot) ||
            Root.Equals(previousRoot, StringComparison.OrdinalIgnoreCase))
            return journals;

        var ledger = PathPolicy.UnderRoot(Root, "installation.json");
        if (!File.Exists(ledger)) return journals;
        var ledgerBytes = File.ReadAllBytes(ledger);
        ReleaseManifest manifest;
        try { manifest = JsonData.Deserialize<ReleaseManifest>(Encoding.UTF8.GetString(ledgerBytes)); }
        catch (System.Text.Json.JsonException) { return journals; }
        if (manifest.SchemaVersion != 1 || manifest.Product is not ("DcsControl" or "DcsVrControl") ||
            manifest.Files is not { Count: > 0 and <= 10000 })
            return journals;

        var expected = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase)
        {
            ["installation.json"] = Hashing.BytesSha256(ledgerBytes)
        };
        foreach (var file in manifest.Files.Where(f => !f.Path.Equals(InstallCommand, StringComparison.OrdinalIgnoreCase)))
        {
            var path = PathPolicy.UnderRoot(Root, file.Path);
            if (file.Path.StartsWith(".installer", StringComparison.OrdinalIgnoreCase) ||
                !expected.TryAdd(Path.GetRelativePath(Root, path), file.Sha256))
                return journals;
        }
        if (expected.Count != journal.Entries.Count) return journals;

        var formerRoot = Path.GetFullPath(previousRoot).TrimEnd(Path.DirectorySeparatorChar);
        var prior = formerRoot + Path.DirectorySeparatorChar;
        var entries = new List<JournalEntry>(journal.Entries.Count);
        foreach (var entry in journal.Entries)
        {
            if (entry is not { Applied: true, Reverted: false, Deleted: false, BackupFile: null, PreviousSha256: null,
                    PendingSha256: null, IniValues: null, LuaChanges: null, RuntimeLogs: null } ||
                !string.Equals(entry.Root, previousRoot, StringComparison.OrdinalIgnoreCase) ||
                !Path.IsPathFullyQualified(entry.Path) ||
                !entry.Path.StartsWith(prior, StringComparison.OrdinalIgnoreCase))
                return journals;

            var path = PathPolicy.UnderRoot(Root, entry.Path[prior.Length..]);
            if (!expected.Remove(Path.GetRelativePath(Root, path), out var digest) ||
                !string.Equals(digest, entry.InstalledSha256, StringComparison.OrdinalIgnoreCase))
                return journals;
            // As in VerifyOwned, a missing file can be restored from the release. A directory or modified file stays protected.
            if (Directory.Exists(path) || File.Exists(path) && !string.Equals(Hashing.FileSha256(path), digest, StringComparison.OrdinalIgnoreCase))
                return journals;
            entries.Add(entry with { Path = path, Root = Root });
        }

        var rebased = journal with { Entries = entries };
        movedBaseline = rebased;
        if (FormerFolderIsAbsent(formerRoot)) previousLocation = formerRoot;
        return [rebased];
    }

    private static bool FormerFolderIsAbsent(string fullPath)
    {
        try
        {
            // An unavailable volume is not evidence that the registered application was moved.
            if (fullPath.StartsWith(@"\\", StringComparison.Ordinal) || Path.GetPathRoot(fullPath) is not { } volume || !Directory.Exists(volume)) return false;
            _ = File.GetAttributes(fullPath);
            return false;
        }
        catch (Exception e) when (e is FileNotFoundException or DirectoryNotFoundException) { return true; }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException or ArgumentException or NotSupportedException) { return false; }
    }

    private void ValidateJournalScope(IReadOnlyList<TransactionJournal> journals)
    {
        foreach (var entry in journals.SelectMany(j => j.Entries))
            if (!Path.GetFullPath(entry.Path).StartsWith(Root + Path.DirectorySeparatorChar, StringComparison.OrdinalIgnoreCase))
                throw new InvalidDataException("Application journal contains an out-of-scope destination. If you moved the DCS Control folder, return it to its previous location or install in a new empty folder. Keep the old folder until recovery is complete.");
    }
    /// <summary>Owned files must be unmodified. A missing file is tolerated: antivirus may have quarantined it
    /// (Defender removes the version.dll that 0.4.1 and earlier installed), and there is nothing left to protect.</summary>
    private static void VerifyOwned(JournalEntry entry, string root)
    {
        PathPolicy.RejectReparsePoints(entry.Path, root);
        if (!entry.Deleted && !File.Exists(entry.Path) && !Directory.Exists(entry.Path)) return;
        if (entry.Deleted ? File.Exists(entry.Path) || Directory.Exists(entry.Path) : !File.Exists(entry.Path) || Hashing.FileSha256(entry.Path) != entry.InstalledSha256)
            throw new IOException("Modified or missing application file retained: " + entry.Path);
    }
    private static string ValidateRoot(string destination)
    {
        var root = Path.GetFullPath(destination).TrimEnd(Path.DirectorySeparatorChar);
        if (root.Length <= 3 || root.Equals(Environment.GetFolderPath(Environment.SpecialFolder.UserProfile), StringComparison.OrdinalIgnoreCase))
            throw new InvalidDataException("Select a dedicated application folder.");
        PathPolicy.RejectReparsePoints(root); return root;
    }
    /// <summary>Set by the test suite (and so in the installers it starts): only a DCS Control started from the folder
    /// being installed counts as running. The suite installs into its own folders, and the pilot's app open on the same PC
    /// stopped every installer test (32 of them) for nothing. Unset, as for every real install: any DCS Control counts.</summary>
    internal const string TestRootOnlyVariable = "DCSC_TESTS_INSTALL_ROOT_ONLY";

    /// <summary>How long the CPU Boost helper may still run once DCS has closed: it waits 30 s for a DCS that restarts
    /// itself (BoostRuntime.RestartGrace), then puts back what it changed.</summary>
    internal static TimeSpan HelperWait { get; set; } = TimeSpan.FromSeconds(45);

    private void EnsureAppClosed()
    {
        var rootOnly = Environment.GetEnvironmentVariable(TestRootOnlyVariable) == "1";
        // The app as it is named now and as it was named before (DCS VR Control).
        var processes = Process.GetProcessesByName("DcsControl").Concat(Process.GetProcessesByName("DcsVrControl")).ToArray();
        // One that exited but is still listed (another program holds a handle to it, as with DCS in GitHub #49) is closed.
        try
        {
            if (processes.Any(p => !DcsProcess.HasExited(p) && (!rootOnly || SystemPaths.ProcessImagePath(p.Id) is not { } image
                || Path.GetFullPath(image).StartsWith(Root + Path.DirectorySeparatorChar, StringComparison.OrdinalIgnoreCase))))
                throw new InvalidOperationException("Close DCS Control before installing or uninstalling it.");
        }
        finally { foreach (var p in processes) p.Dispose(); }
        // The CPU Boost helper (DcsVr.Cli from this installation) runs until DCS exits and holds its files open. The
        // installer itself is a DcsVr.Cli too, possibly from this folder: it never counts. After DCS has closed it ends by
        // itself, so it is waited for.
        for (var waited = Stopwatch.StartNew(); HelperRuns(); Thread.Sleep(500))
        {
            if (DcsProcess.AnyRunning()) throw new InvalidOperationException("CPU Boost from this installation is still running with DCS. Close DCS first, then install or uninstall DCS Control.");
            if (waited.Elapsed >= HelperWait) throw new InvalidOperationException("CPU Boost from this installation is still running. Try again in a minute.");
        }
    }

    private bool HelperRuns()
    {
        var helpers = Process.GetProcessesByName("DcsVr.Cli");
        try
        {
            foreach (var helper in helpers)
            {
                if (helper.Id == Environment.ProcessId || DcsProcess.HasExited(helper)) continue;
                // QueryFullProcessImageName reads an elevated helper too (MainModule is refused); a helper whose path
                // cannot be read at all may be this installation's, so it blocks as well.
                var image = SystemPaths.ProcessImagePath(helper.Id);
                if (image is null || Path.GetFullPath(image).StartsWith(Root + Path.DirectorySeparatorChar, StringComparison.OrdinalIgnoreCase)) return true;
            }
            return false;
        }
        finally { foreach (var p in helpers) p.Dispose(); }
    }
}
