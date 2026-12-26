namespace DcsVr.Core;

public sealed record LuaValueChange(string Path, string? PreviousRaw, string InstalledRaw);
/// <param name="IniValues">Owned keys of a configuration file that its component rewrites at runtime (adding defaults,
/// reformatting numbers). Launch checks compare these values instead of the file hash.</param>
/// <param name="OwnHashes">Other bytes of DCS Control's own for this path (the other Cheeky loader variant, for
/// example): an existing file with them is a leftover of ours, not another program's file.</param>
/// <param name="OwnedLocation">The path lies in DCS Control's own folder: whatever is there is ours.</param>
/// <param name="Source">What the entry installs: bytes made by the plan, or a component file read only when it is written
/// (<see cref="FileContent"/>).</param>
public sealed record FileMutation(string Path, string? ExpectedSha256, FileContent Source, string Purpose, IReadOnlyList<LuaValueChange>? LuaChanges = null, bool Delete = false, IReadOnlyDictionary<string, string>? IniValues = null, IReadOnlyList<string>? RuntimeLogs = null, string? Root = null, IReadOnlyCollection<string>? OwnHashes = null, bool OwnedLocation = false)
{
    /// <summary>The bytes to install. For a copied file they are read now and must still be the planned ones
    /// (<see cref="FileContent.Read"/>); use <see cref="FileContent.Sha256"/> and <see cref="FileContent.Length"/> when the
    /// bytes themselves are not needed.</summary>
    public byte[] Content => Source.Read();
}

/// <summary>
/// The content of a plan entry. Generated files (settings, manifests, profile.json) hold their bytes. A copied
/// component (a DLL, the engine hook, the DLSS 5 runtime) holds only its path, length and SHA-256 as planned: a plan
/// that is never applied (Live mode builds several for each edit, the preview) reads nothing, and Apply reads the file
/// when it writes it. Those bytes must hash to the planned SHA-256, or nothing is written from them. The planned SHA-256
/// is the one the checks used: a component's .sha256 (<see cref="FromFile(string, string)"/>), the DLSS 5 runtime's
/// signature check (<see cref="Verified"/>). So the file cannot be swapped between those checks and the deployment.
/// </summary>
public sealed class FileContent
{
    private readonly byte[]? bytes;
    private string? sha256;

    private FileContent(byte[] bytes) { this.bytes = bytes; Length = bytes.LongLength; }
    private FileContent(string path, string sha256, long length) { SourcePath = Path.GetFullPath(path); this.sha256 = sha256; Length = length; }

    public static implicit operator FileContent(byte[] bytes) => new(bytes);

    /// <summary>The file at <paramref name="path"/> as it is now: its hash (cached while its size and times stay the same,
    /// <see cref="Hashing.FileSha256Cached"/>) and length, without keeping its bytes.</summary>
    public static FileContent FromFile(string path)
    {
        var (sha, length) = Hashing.FileSha256AndLength(path);
        return new(path, sha, length);
    }

    /// <summary><see cref="FromFile(string)"/> for a component whose .sha256 names <paramref name="expectedSha256"/>: the
    /// plan's hash is that one, or nothing is planned from the file (InvalidDataException).</summary>
    public static FileContent FromFile(string path, string expectedSha256)
    {
        var content = FromFile(path);
        if (!content.Sha256.Equals(expectedSha256.Trim(), StringComparison.OrdinalIgnoreCase))
            throw new InvalidDataException(Path.GetFileName(path) + " is modified or incomplete: it is not the file its .sha256 names.");
        return content;
    }

    /// <summary>A file whose bytes were already checked and hashed to <paramref name="sha256"/> (the DLSS 5 runtime): what
    /// is written from it must hash to that again.</summary>
    internal static FileContent Verified(string path, string sha256, long length) => new(path, sha256, length);

    /// <summary>The component file this content is read from when written; null for bytes the plan made.</summary>
    public string? SourcePath { get; }
    public long Length { get; }
    /// <summary>SHA-256 of the bytes installed.</summary>
    public string Sha256 => sha256 ??= Hashing.ContentSha256(bytes!);

    /// <summary>The bytes: those the plan made, or the source file read now. A source file that no longer has the planned
    /// length and SHA-256 is refused (IOException), so only the bytes the plan checked are ever written.</summary>
    public byte[] Read()
    {
        if (bytes is not null) return bytes;
        var read = ReadSource(SourcePath!);
        if (read.LongLength != Length || Hashing.BytesSha256(read) != Sha256)
            throw new IOException(SourcePath + " changed after the launch was planned; nothing was written from it. Launch again.");
        return read;
    }

    /// <summary>Writes the content to <paramref name="path"/> (<see cref="AtomicFile"/>). A source file is copied through the
    /// temporary file in 1 MB pieces and hashed on the way, never held whole in memory (the DLSS 5 runtime is 254 MB): the
    /// file is replaced only when the bytes copied have the planned length and SHA-256, otherwise nothing is (IOException).</summary>
    public void WriteTo(string path)
    {
        if (bytes is not null) { AtomicFile.Write(path, bytes); return; }
        Interlocked.Increment(ref reads);
        AtomicFile.Write(path, target =>
        {
            using var source = OpenFile(SourcePath!);
            using var hash = System.Security.Cryptography.IncrementalHash.CreateHash(System.Security.Cryptography.HashAlgorithmName.SHA256);
            var buffer = new byte[1 << 20]; long copied = 0;
            for (int read; (read = source.Read(buffer, 0, buffer.Length)) > 0; copied += read)
            {
                hash.AppendData(buffer, 0, read);
                target.Write(buffer, 0, read);
            }
            if (copied != Length || Convert.ToHexStringLower(hash.GetHashAndReset()) != Sha256)
                throw new IOException(SourcePath + " changed after the launch was planned; nothing was written from it. Launch again.");
        });
    }

    /// <summary>This content with its bytes read now (and checked as in <see cref="Read"/>): for a source in a folder that
    /// goes away once the plan is made (a staged package).</summary>
    public FileContent Loaded() => bytes is not null ? this : new(Read()) { sha256 = Sha256 };

    /// <summary>Test seam: how source files are opened and read, and how many were read so far.</summary>
    internal static Func<string, Stream> OpenFile = path => new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.Read, 1 << 16, FileOptions.SequentialScan);
    internal static Func<string, byte[]> ReadFile = File.ReadAllBytes;
    internal static long Reads => Interlocked.Read(ref reads);
    internal static byte[] ReadSource(string path) { Interlocked.Increment(ref reads); return ReadFile(path); }
    private static long reads;
}
public sealed record ApplyPlan(string ProfileId, string Description, IReadOnlyList<FileMutation> Files, IReadOnlyDictionary<string, string> LaunchEnvironment, string Executable);
public sealed record JournalEntry
{
    public required string Path { get; init; }
    /// <summary>Hash of the bytes this transaction installed (for the applied profile: updated by in-place updates).</summary>
    public required string InstalledSha256 { get; set; }
    /// <summary>Journals of earlier versions: set while an in-place update replaced the file (the hash of the new bytes).
    /// A file holding them is the journal's own, never a user edit.</summary>
    [System.Text.Json.Serialization.JsonIgnore(Condition = System.Text.Json.Serialization.JsonIgnoreCondition.WhenWritingNull)]
    public string? PendingSha256 { get; set; }
    public string? PreviousSha256 { get; init; }
    public string? BackupFile { get; init; }
    public IReadOnlyList<LuaValueChange>? LuaChanges { get; init; }
    /// <summary>The owned component INI values (Cheeky, pupil shift); a live update records the new ones.</summary>
    public IReadOnlyDictionary<string, string>? IniValues { get; set; }
    /// <summary>Log files the installed component writes at runtime. Restore removes them with the component.</summary>
    public IReadOnlyList<string>? RuntimeLogs { get; init; }
    /// <summary>Folder the user authorized (bin, Config, managed state). Links below it are rejected at every write.</summary>
    public string? Root { get; init; }
    public bool Applied { get; set; }
    public bool Reverted { get; set; }
    public bool Deleted { get; init; }
}
public sealed record TransactionJournal
{
    public int SchemaVersion { get; init; } = 1;
    public required string Id { get; init; }
    public required string ProfileId { get; init; }
    public DateTimeOffset CreatedAt { get; init; } = DateTimeOffset.UtcNow;
    /// <summary>The DCS Control version that applied it (null before 0.6.2): Live mode writes the Quad Views, OFXR and
    /// Cheeky files only when their bundled builds reload them (<see cref="LiveSettings.Current"/>).</summary>
    public string? AppVersion { get; init; }
    public string Status { get; set; } = "prepared";
    /// <summary>The application installer's baseline after an update (ApplicationInstaller.Consolidate): it lists every
    /// owned file as created by it, with no backups, so the journals before it no longer count.</summary>
    [System.Text.Json.Serialization.JsonIgnore(Condition = System.Text.Json.Serialization.JsonIgnoreCondition.WhenWritingDefault)]
    public bool Consolidated { get; init; }
    public List<JournalEntry> Entries { get; init; } = [];
}
/// <param name="LeftInPlace">Back to stock DCS left some files where they were (replaced since by the pilot or another
/// program, or in a folder that no longer exists): its summary line, "Restored 12 original files; 2 left as you changed
/// them". Null when every recorded file was put back.</param>
public sealed record RestoreResult(bool Complete, IReadOnlyList<string> Conflicts, string? LeftInPlace = null);

/// <summary>Journals every write, detects concurrent edits, and preserves user changes on restore. Used by the application
/// installer; DCS files go through <see cref="OriginalsStore"/>, which also reads journals of earlier versions.</summary>
public sealed class TransactionStore(string stateDirectory)
{
    public string StateDirectory { get; } = Path.GetFullPath(stateDirectory);

    public TransactionJournal Apply(ApplyPlan plan, Action<int>? beforeWrite = null)
    {
        Directory.CreateDirectory(StateDirectory);
        using var exclusive = new FileStream(Path.Combine(StateDirectory, "transaction.lock"), FileMode.OpenOrCreate, FileAccess.ReadWrite, FileShare.None);
        if (plan.Files.Select(f => Path.GetFullPath(f.Path)).Distinct(StringComparer.OrdinalIgnoreCase).Count() != plan.Files.Count)
            throw new InvalidDataException("The plan contains duplicate destinations.");
        foreach (var file in plan.Files) VerifyExpected(file);
        if (plan.Files.Any(f => f.Delete && (f.ExpectedSha256 is null || f.Source.Length != 0 || f.LuaChanges is not null)))
            throw new InvalidDataException("Deletion requires a verified existing file and an empty payload.");
        // The journals are ordered by this time, so a clock that was set back never makes a new one older than the last.
        var (now, newest) = (DateTimeOffset.UtcNow, List().Select(j => j.CreatedAt).DefaultIfEmpty().Max());
        var journal = new TransactionJournal { Id = Guid.NewGuid().ToString("N"), ProfileId = plan.ProfileId, CreatedAt = newest >= now ? newest.AddTicks(1) : now };
        var root = PathPolicy.UnderRoot(StateDirectory, journal.Id);
        try { BackUp(plan, root, journal); }
        catch
        {
            // Nothing was written yet, and without its journal no list names the folder: it would stay for good.
            try { Directory.Delete(root, recursive: true); } catch (Exception e) when (e is IOException or UnauthorizedAccessException) { }
            throw;
        }
        try
        {
            journal.Status = "applying"; Save(root, journal);
            for (var index = 0; index < plan.Files.Count; index++)
            {
                beforeWrite?.Invoke(index);
                var file = plan.Files[index];
                VerifyExpected(file);
                // Intent is persisted before replacement so an interrupted write is recoverable.
                journal.Entries[index].Applied = true; Save(root, journal);
                if (file.Delete) AtomicFile.Delete(file.Path); else file.Source.WriteTo(file.Path);
            }
            journal.Status = "applied"; Save(root, journal);
            return journal;
        }
        catch (Exception applyError)
        {
            try
            {
                if (!RestoreCore(root, journal).Complete)
                    throw new IOException($"Apply failed ({applyError.Message}) and rollback left files changed by another program. Restore transaction {journal.Id} from Recovery.", applyError);
            }
            catch (IOException rolled) when (rolled.InnerException == applyError) { throw; }
            catch (Exception rollbackError)
            {
                // Keep the original failure visible; the journal remains for a manual restore.
                throw new IOException($"Apply failed ({applyError.Message}) and automatic rollback also failed ({rollbackError.Message}). Restore transaction {journal.Id} from Recovery.",
                    new AggregateException(applyError, rollbackError));
            }
            throw;
        }
    }

    /// <summary>The backups of what <paramref name="plan"/> changes, then the first record of <paramref name="journal"/>.</summary>
    private static void BackUp(ApplyPlan plan, string root, TransactionJournal journal)
    {
        Directory.CreateDirectory(root);
        for (var index = 0; index < plan.Files.Count; index++)
        {
            var file = plan.Files[index];
            string? backup = null;
            if (file.ExpectedSha256 is not null)
            {
                backup = $"{index:D4}.backup";
                var original = File.ReadAllBytes(file.Path);
                if (Hashing.BytesSha256(original) != file.ExpectedSha256) throw new IOException("The file changed while preparing its backup.");
                AtomicFile.Write(PathPolicy.UnderRoot(root, backup), original);
            }
            journal.Entries.Add(new() { Path = Path.GetFullPath(file.Path), PreviousSha256 = file.ExpectedSha256, InstalledSha256 = file.Source.Sha256, BackupFile = backup, LuaChanges = file.LuaChanges, IniValues = file.IniValues, RuntimeLogs = file.RuntimeLogs, Root = file.Root is null ? null : Path.GetFullPath(file.Root), Deleted = file.Delete });
        }
        Save(root, journal);
    }

    public RestoreResult Restore(string transactionId)
    {
        ValidateId(transactionId);
        Directory.CreateDirectory(StateDirectory);
        using var exclusive = new FileStream(Path.Combine(StateDirectory, "transaction.lock"), FileMode.OpenOrCreate, FileAccess.ReadWrite, FileShare.None);
        var root = PathPolicy.UnderRoot(StateDirectory, transactionId);
        var journal = JsonData.Deserialize<TransactionJournal>(File.ReadAllText(PathPolicy.UnderRoot(root, "journal.json")));
        if (journal.Id != transactionId || journal.SchemaVersion != 1) throw new InvalidDataException("Invalid restore ledger.");
        return RestoreCore(root, journal);
    }

    /// <summary>Writes <paramref name="journal"/> over its own record (one atomic file write).</summary>
    public void Replace(TransactionJournal journal)
    {
        ValidateId(journal.Id);
        using var exclusive = new FileStream(Path.Combine(StateDirectory, "transaction.lock"), FileMode.OpenOrCreate, FileAccess.ReadWrite, FileShare.None);
        var root = PathPolicy.UnderRoot(StateDirectory, journal.Id);
        if (!File.Exists(PathPolicy.UnderRoot(root, "journal.json"))) throw new InvalidDataException("No such transaction: " + journal.Id);
        Save(root, journal);
    }

    /// <summary>Deletes a transaction's folder: its record and backups.</summary>
    public void Delete(string transactionId)
    {
        ValidateId(transactionId);
        using var exclusive = new FileStream(Path.Combine(StateDirectory, "transaction.lock"), FileMode.OpenOrCreate, FileAccess.ReadWrite, FileShare.None);
        var root = PathPolicy.UnderRoot(StateDirectory, transactionId);
        PathPolicy.RejectReparsePoints(root, StateDirectory);
        if (Directory.Exists(root)) Directory.Delete(root, recursive: true);
    }

    /// <summary>Deletes the folders of transactions cut off while they made their backups (a power cut): without a journal
    /// they changed nothing and are on no list. One that cannot be deleted now is left for the next time.</summary>
    public void DeleteUnrecorded()
    {
        if (!Directory.Exists(StateDirectory)) return;
        try
        {
            using var exclusive = new FileStream(Path.Combine(StateDirectory, "transaction.lock"), FileMode.OpenOrCreate, FileAccess.ReadWrite, FileShare.None);
            foreach (var folder in Directory.GetDirectories(StateDirectory).Where(d => IsId(Path.GetFileName(d)) && !File.Exists(Path.Combine(d, "journal.json"))))
            {
                PathPolicy.RejectReparsePoints(folder, StateDirectory);
                Directory.Delete(folder, recursive: true);
            }
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException or InvalidDataException) { }
    }

    /// <summary>Deletes a transaction's backup files, keeping its record (a journal that no longer needs them).</summary>
    public void DeleteBackups(string transactionId)
    {
        ValidateId(transactionId);
        using var exclusive = new FileStream(Path.Combine(StateDirectory, "transaction.lock"), FileMode.OpenOrCreate, FileAccess.ReadWrite, FileShare.None);
        var root = PathPolicy.UnderRoot(StateDirectory, transactionId);
        if (Directory.Exists(root)) foreach (var backup in Directory.EnumerateFiles(root, "*.backup")) File.Delete(backup);
    }

    public IReadOnlyList<TransactionJournal> List()
    {
        if (!Directory.Exists(StateDirectory)) return [];
        var result = new List<TransactionJournal>();
        foreach (var dir in Directory.EnumerateDirectories(StateDirectory))
        {
            var path = Path.Combine(dir, "journal.json");
            if (TryRead(path) is { } journal) result.Add(journal);
        }
        return result.OrderByDescending(j => j.CreatedAt).ToArray();
    }

    private static TransactionJournal? TryRead(string path)
    {
        try { return JsonData.Deserialize<TransactionJournal>(File.ReadAllText(path)); }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException or System.Text.Json.JsonException or InvalidDataException or NotSupportedException) { return null; }
    }

    private enum RestoreStep { Original, Replace, MergeLua, Conflict }

    /// <summary>What Restore does with one applied entry; reads only.</summary>
    private static RestoreStep Classify(string root, JournalEntry entry)
    {
        PathPolicy.RejectReparsePoints(entry.Path, entry.Root);
        var current = File.Exists(entry.Path) ? Hashing.FileSha256(entry.Path) : null;
        if (current == entry.PreviousSha256) return RestoreStep.Original;
        // The installed file is gone (an antivirus quarantined it, or it was deleted) and its original is backed up: the
        // original goes back; nothing of anyone else's is at that path to protect.
        if (current is null && !entry.Deleted && entry.BackupFile is not null) return RestoreStep.Replace;
        // A component that normalized its own configuration still holds exactly the owned values: restore it as installed.
        var normalized = current is not null && current != entry.InstalledSha256 && entry.IniValues is { Count: > 0 } && IniFile.Matches(File.ReadAllText(entry.Path), entry.IniValues);
        // Bytes of an interrupted in-place update are the transaction's own, not a user edit.
        var pending = current is not null && current == entry.PendingSha256;
        if (current != (entry.Deleted ? null : entry.InstalledSha256) && !normalized && !pending)
            return current is not null && entry.LuaChanges is { Count: > 0 } && PrepareLuaRestore(root, entry) is not null ? RestoreStep.MergeLua : RestoreStep.Conflict;
        return RestoreStep.Replace;
    }

    private static RestoreResult RestoreCore(string root, TransactionJournal journal)
    {
        var conflicts = new List<string>();
        foreach (var entry in journal.Entries.AsEnumerable().Reverse())
        {
            if (!entry.Applied || entry.Reverted) continue;
            switch (Classify(root, entry))
            {
                case RestoreStep.Original:
                    // A created file the user already deleted still leaves its runtime logs behind.
                    if (!File.Exists(entry.Path)) RuntimeFiles.Remove(entry.Path, entry.RuntimeLogs);
                    entry.Reverted = true; Save(root, journal); continue;
                case RestoreStep.MergeLua:
                    if (TryRestoreLua(root, entry)) { entry.Reverted = true; Save(root, journal); } else conflicts.Add(entry.Path);
                    continue;
                case RestoreStep.Conflict: conflicts.Add(entry.Path); continue;
            }
            if (entry.BackupFile is not null)
            {
                var backup = PathPolicy.UnderRoot(root, entry.BackupFile);
                var bytes = File.ReadAllBytes(backup);
                if (Hashing.BytesSha256(bytes) != entry.PreviousSha256) throw new InvalidDataException("Backup integrity failed: restore stopped.");
                AtomicFile.Write(entry.Path, bytes);
            }
            else AtomicFile.Delete(entry.Path);
            // Runtime files first, so the folder a removed file leaves empty goes too.
            RuntimeFiles.Remove(entry.Path, entry.RuntimeLogs);
            if (entry.BackupFile is null) RuntimeFiles.RemoveEmptyCreatedFolder(entry.Path, entry.Root);
            entry.Reverted = true; Save(root, journal);
        }
        journal.Status = conflicts.Count == 0 ? "restored" : "restore-conflicts"; Save(root, journal);
        return new(conflicts.Count == 0, conflicts);
    }

    private static bool TryRestoreLua(string root, JournalEntry entry)
    {
        if (PrepareLuaRestore(root, entry) is not { } prepared) return false;
        // Detect an edit during merge preparation before writing.
        if (Hashing.FileSha256(entry.Path) != Hashing.BytesSha256(prepared.Current)) return false;
        AtomicFile.Write(entry.Path, prepared.Merged); return true;
    }

    /// <summary>options.lua with the owned values set back to the originals, when every owned value is still the installed
    /// or the original one; null otherwise. Reads only.</summary>
    private static (byte[] Current, byte[] Merged)? PrepareLuaRestore(string root, JournalEntry entry)
    {
        if (entry.BackupFile is null) return null;
        var backup = File.ReadAllBytes(PathPolicy.UnderRoot(root, entry.BackupFile));
        if (Hashing.BytesSha256(backup) != entry.PreviousSha256) throw new InvalidDataException("Backup integrity failed: restore stopped.");
        try
        {
            var utf8 = StrictUtf8.Encoding;
            var original = new LuaOptions(utf8.GetString(backup));
            var currentBytes = File.ReadAllBytes(entry.Path); var merged = utf8.GetString(currentBytes); var current = new LuaOptions(merged);
            foreach (var change in entry.LuaChanges!)
            {
                var keys = change.Path.Split('.'); var actual = current.Get(keys);
                if (original.Get(keys) != change.PreviousRaw) throw new InvalidDataException("Lua restore metadata does not match its backup.");
                var normalized = LuaOptions.NormalizeLiteral(actual);
                if (normalized != LuaOptions.NormalizeLiteral(change.InstalledRaw) && normalized != LuaOptions.NormalizeLiteral(change.PreviousRaw)) return null;
            }
            foreach (var change in entry.LuaChanges!)
            {
                var lua = new LuaOptions(merged); var keys = change.Path.Split('.');
                merged = change.PreviousRaw is null ? lua.Remove(keys) : lua.SetLiteral(keys, change.PreviousRaw);
            }
            return (currentBytes, utf8.GetBytes(merged));
        }
        catch (Exception error) when (error is InvalidDataException or System.Text.DecoderFallbackException) { return null; }
    }

    private static void VerifyExpected(FileMutation file)
    {
        PathPolicy.RejectReparsePoints(file.Path, file.Root);
        var actual = File.Exists(file.Path) ? Hashing.FileSha256(file.Path) : null;
        if (actual != file.ExpectedSha256) throw new IOException($"File changed since preview: {file.Path}");
    }

    private static void ValidateId(string id)
    {
        if (!IsId(id)) throw new InvalidDataException("Invalid restore ID.");
    }
    private static bool IsId(string name) => name.Length == 32 && name.All(char.IsAsciiHexDigit);
    private static void Save(string root, TransactionJournal journal) => AtomicFile.WriteText(PathPolicy.UnderRoot(root, "journal.json"), JsonData.Serialize(journal));
}

/// <summary>Files a component writes while DCS runs (logs, reports, its own working copies), removed with the file that
/// declared them. A declared name may hold a * in its file name; it then stands for the matching files of that folder.</summary>
internal static class RuntimeFiles
{
    // Named: exact names only (a pattern never reaches a .json). warmup.json: the engine module's warm-up state.
    private static readonly string[] Named = [".log", ".flag", ".json", ".tmp"], Patterns = [".log", ".txt", ".csv", ".dll", ".qvc", ".tmp", ".jsonl", ".f32"];

    /// <summary>Declared inside the owner's folder tree. A single named file only as a log or a trigger flag; reports
    /// and the component's copies of its own module (e.g. payload\active_*.dll) only as a pattern, so a named library
    /// or document is never deleted.</summary>
    public static bool Allowed(string full, string owner)
    {
        full = Path.GetFullPath(full);
        if (!full.StartsWith(owner.TrimEnd(Path.DirectorySeparatorChar) + Path.DirectorySeparatorChar, StringComparison.OrdinalIgnoreCase)) return false;
        var name = Path.GetFileName(full);
        if (name.Length == 0 || name.Contains('?') || Path.GetDirectoryName(full)!.Contains('*')) return false;
        var extension = Path.GetExtension(name);
        if (extension.Contains('*')) return false;
        return (name.Contains('*') ? Patterns : Named).Contains(extension, StringComparer.OrdinalIgnoreCase);
    }

    /// <summary>The existing files <paramref name="full"/> names (several for a pattern).</summary>
    public static IEnumerable<string> Matching(string full)
    {
        var folder = Path.GetDirectoryName(full)!; var name = Path.GetFileName(full);
        if (!name.Contains('*')) return File.Exists(full) ? [full] : [];
        if (!Directory.Exists(folder)) return [];
        // EnumerateFiles also matches 8.3 names and longer extensions ("*.dll" matches "x.dllx"): keep exact matches only.
        var regex = new System.Text.RegularExpressions.Regex("^" + System.Text.RegularExpressions.Regex.Escape(name).Replace(@"\*", ".*") + "$", System.Text.RegularExpressions.RegexOptions.IgnoreCase);
        return Directory.EnumerateFiles(folder, name).Where(f => regex.IsMatch(Path.GetFileName(f))).ToArray();
    }

    /// <summary>Removes the runtime files <paramref name="path"/> declared, with the folders below its own that they
    /// leave empty.</summary>
    public static void Remove(string path, IEnumerable<string>? declared)
    {
        if (declared is null) return;
        var owner = Path.GetDirectoryName(path)!;
        foreach (var log in declared)
        {
            // Only declared runtime files inside the component's own folder tree; never anything that was not declared.
            var full = Path.GetFullPath(log);
            if (!Allowed(full, owner)) continue;
            // Best effort: a log held open by a viewer must never leave the restore half done.
            try
            {
                PathPolicy.RejectReparsePoints(full, owner);
                foreach (var file in Matching(full)) AtomicFile.Retry(() => File.Delete(file));
                var folder = Path.GetDirectoryName(full)!;
                if (!folder.Equals(owner, StringComparison.OrdinalIgnoreCase) && Directory.Exists(folder) && !Directory.EnumerateFileSystemEntries(folder).Any()) Directory.Delete(folder);
            }
            catch (Exception e) when (e is IOException or UnauthorizedAccessException or InvalidDataException) { }
        }
    }

    /// <summary>A file DCS Control created was removed: the empty folders left behind below the authorized root (for
    /// example bin\CheekyFoveatedDLSS, or managed\profiles\&lt;id&gt; once its last subfolder went) go too. The root
    /// itself is never removed.</summary>
    public static void RemoveEmptyCreatedFolder(string path, string? root)
    {
        try
        {
            if (root is not { } authorized) return;
            var stop = Path.GetFullPath(authorized).TrimEnd(Path.DirectorySeparatorChar) + Path.DirectorySeparatorChar;
            for (var folder = Path.GetDirectoryName(path); folder is not null && folder.StartsWith(stop, StringComparison.OrdinalIgnoreCase); folder = Path.GetDirectoryName(folder))
            {
                PathPolicy.RejectReparsePoints(folder, authorized);
                if (!Directory.Exists(folder) || Directory.EnumerateFileSystemEntries(folder).Any()) return;
                Directory.Delete(folder);
            }
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException or InvalidDataException) { }
    }
}
