using System.IO.Compression;

namespace DcsVr.Core;

public static class PackageCatalog
{
    /// <summary>The Sboys tool's folder: next to the installed programs, not in the app's state folder, which the
    /// uninstaller can delete while SteamVR still runs the driver from there. A state folder that is not the pilot's own (a
    /// test's) keeps the tool inside itself.</summary>
    public static string SboysFolder(string stateRoot) => Path.Combine(
        Path.GetFullPath(stateRoot).Equals(Path.GetFullPath(ControlService.DefaultStateRoot), StringComparison.OrdinalIgnoreCase)
            ? Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "Programs") : Path.Combine(stateRoot, "tools"),
        "CustomHeadset-" + Get("sboys").Version);
    public static IReadOnlyList<ComponentPackage> All { get; } = [
        new("ofxr", "0.2.1", "OFXR-Bridge-v0.2.1-V116.zip", "https://github.com/tig3rmast3r/OFXR-Bridge/releases/download/0.2.1/OFXR-Bridge-v0.2.1-V116.zip", "db224491cbc9553a51fe55d08623d25864c4ec0a3d49bd76e9d6c4d9b2410c67", "LGPL-3.0-or-later", "https://github.com/tig3rmast3r/OFXR-Bridge/tree/0.2.1"),
        new("cheeky", "0.5.4", "CheekyFoveatedDLSS-0.5.4-Standalone-release.zip", "https://github.com/ClarkCheekyKent/CheekyFoveatedDLSS/releases/download/v0.5.4/CheekyFoveatedDLSS-0.5.4-Standalone-release.zip", "d119a8edaacf0924fa748f6b7a2d13486baa39313e965a3eed6e385234f5116c", "GPL-3.0", "https://github.com/ClarkCheekyKent/CheekyFoveatedDLSS/tree/v0.5.4", ["version.dll"]),
        new("sboys", "1.3.1", "CustomHeadset-1.3.1-Pimax-UI.zip", "https://github.com/sboys3/CustomHeadsetOpenVR/releases/download/1.3.1/CustomHeadset-1.3.1-Pimax-UI.zip", "b31b362684a3e191a861948eef36636ade402573bebc52b756813c9659fb429f", "GPL-2.0 and upstream binary terms", "https://github.com/sboys3/CustomHeadsetOpenVR/tree/1.3.1")
    ];
    public static ComponentPackage Get(string id) => All.Single(p => p.Id == id);
}

public sealed class ComponentCache(string directory)
{
    public string DirectoryPath { get; } = Path.GetFullPath(directory);

    public string Import(ComponentPackage package, string archivePath)
    {
        // The bytes checked are the bytes cached: read once (a file replaced between a check and a second read would pass).
        var bytes = File.ReadAllBytes(archivePath);
        if (Hashing.BytesSha256(bytes) != package.Sha256) throw new InvalidDataException($"Invalid digest for package {package.Id}.");
        var cachedArchive = PathPolicy.UnderRoot(DirectoryPath, package.ArchiveName);
        if (!Path.GetFullPath(archivePath).Equals(cachedArchive, StringComparison.OrdinalIgnoreCase))
            AtomicFile.Write(cachedArchive, bytes);
        // And the cached copy, right before it is unpacked.
        if (Hashing.FileSha256(cachedArchive) != package.Sha256) throw new InvalidDataException($"The cached package {package.Id} changed; import it again.");
        // Each plan gets a fresh verified extraction, so edited cache files cannot enter a deployment.
        var staging = PathPolicy.UnderRoot(DirectoryPath, "staging/" + package.Id + "-" + Guid.NewGuid().ToString("N"));
        ExtractZip(cachedArchive, staging, package.ExcludedEntries);
        return staging;
    }

    /// <summary>Unpacks a verified archive into a folder that stays: SteamVR runs the Sboys driver from the folder its tool
    /// registered (from 1.3.1, before it was copied into SteamVR), so that folder may never be a passing copy. A folder that
    /// already holds the archive's files is used as it is, also while SteamVR runs from it; a file that differs is written
    /// again. A program or library the archive does not have is refused: it would be loaded with the verified ones.</summary>
    public string Unpack(ComponentPackage package, string archivePath, string folder)
    {
        folder = Path.GetFullPath(folder);
        var verified = Import(package, archivePath);
        try
        {
            var files = Directory.EnumerateFiles(verified, "*", SearchOption.AllDirectories).Select(f => Path.GetRelativePath(verified, f)).ToHashSet(StringComparer.OrdinalIgnoreCase);
            if (Directory.Exists(folder))
            {
                PathPolicy.RejectReparsePoints(folder);
                if (Directory.EnumerateFiles(folder, "*", SearchOption.AllDirectories).FirstOrDefault(f => Path.GetExtension(f).ToLowerInvariant() is ".exe" or ".dll" && !files.Contains(Path.GetRelativePath(folder, f))) is { } unknown)
                    throw new InvalidDataException($"{unknown} is not part of the official package. Move it out of the folder, then try again.");
            }
            foreach (var file in files)
            {
                var source = Path.Combine(verified, file); var target = PathPolicy.UnderRoot(folder, file);
                if (File.Exists(target) && Hashing.FileSha256(target) == Hashing.FileSha256(source)) continue;
                try { AtomicFile.Write(target, File.ReadAllBytes(source)); }
                catch (Exception e) when (e is IOException or UnauthorizedAccessException)
                { throw new InvalidOperationException($"{target} is in use. Close SteamVR and the Sboys tool, then try again.", e); }
            }
            return folder;
        }
        finally { RemoveStaging(verified); }
    }

    /// <summary>Deletes one extraction created by <see cref="Import"/>. Paths outside the staging folder are ignored.</summary>
    public void RemoveStaging(string directory)
    {
        var staging = Path.Combine(DirectoryPath, "staging") + Path.DirectorySeparatorChar;
        var full = Path.GetFullPath(directory);
        if (!full.StartsWith(staging, StringComparison.OrdinalIgnoreCase) || !Directory.Exists(full)) return;
        try { PathPolicy.RejectReparsePoints(full, DirectoryPath); Directory.Delete(full, recursive: true); }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException or InvalidDataException) { /* Retried by RemoveStaleStaging. */ }
    }

    /// <summary>Cleans extractions left by interrupted previews. Prepared Sboys tools (one per Prepare) stay for
    /// <paramref name="preparedAge"/> (7 days by default), the newest always, and one whose tool is running is never
    /// touched: the user may have it open.</summary>
    public void RemoveStaleStaging(TimeSpan age, TimeSpan? preparedAge = null)
    {
        var staging = Path.Combine(DirectoryPath, "staging");
        if (!Directory.Exists(staging)) return;
        var prepared = new List<string>();
        foreach (var directory in Directory.EnumerateDirectories(staging))
            if (Path.GetFileName(directory).StartsWith("sboys-", StringComparison.OrdinalIgnoreCase)) prepared.Add(directory);
            else if (DateTime.UtcNow - Directory.GetCreationTimeUtc(directory) > age) RemoveStaging(directory);
        foreach (var directory in prepared.OrderByDescending(Directory.GetCreationTimeUtc).Skip(1))
            if (DateTime.UtcNow - Directory.GetCreationTimeUtc(directory) > (preparedAge ?? TimeSpan.FromDays(7)) && !ProgramInUse(directory))
                RemoveStaging(directory);
    }

    /// <summary>True when a program or library in <paramref name="directory"/> cannot be opened exclusively: a running
    /// executable's image is locked, so the folder of an open tool is never half deleted.</summary>
    private static bool ProgramInUse(string directory)
    {
        try
        {
            foreach (var file in Directory.EnumerateFiles(directory, "*", SearchOption.AllDirectories)
                .Where(f => f.EndsWith(".exe", StringComparison.OrdinalIgnoreCase) || f.EndsWith(".dll", StringComparison.OrdinalIgnoreCase)))
                try { using var _ = new FileStream(file, FileMode.Open, FileAccess.ReadWrite, FileShare.None); }
                catch (Exception e) when (e is IOException or UnauthorizedAccessException) { return true; }
            return false;
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException) { return true; }
    }

    public static void ExtractZip(string archivePath, string destination, IReadOnlyList<string>? excludedEntries = null)
    {
        bool Excluded(ZipArchiveEntry entry) => excludedEntries?.Contains(entry.FullName.Replace('\\', '/').TrimStart('/'), StringComparer.OrdinalIgnoreCase) == true;
        using var archive = ZipFile.OpenRead(archivePath);
        if (archive.Entries.Count > 10000) throw new InvalidDataException("The package contains too many files.");
        long total = 0;
        var names = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        foreach (var entry in archive.Entries)
        {
            total = checked(total + entry.Length);
            if (entry.Length > 64 * 1024 * 1024 || total > 256 * 1024 * 1024) throw new InvalidDataException("The package is too large.");
            if (((entry.ExternalAttributes >> 16) & 0xF000) == 0xA000) throw new InvalidDataException("The package contains a symbolic link.");
            var target = PathPolicy.UnderRoot(destination, entry.FullName.TrimEnd('/').Replace('/', Path.DirectorySeparatorChar));
            if (!names.Add(target)) throw new InvalidDataException("The package contains duplicate paths.");
            if (entry.FullName.EndsWith('/')) continue;
        }
        Directory.CreateDirectory(destination);
        foreach (var entry in archive.Entries)
        {
            if (entry.FullName.EndsWith('/') || Excluded(entry)) continue;
            var target = PathPolicy.UnderRoot(destination, entry.FullName.Replace('/', Path.DirectorySeparatorChar));
            using var input = entry.Open();
            using var memory = new MemoryStream();
            input.CopyTo(memory);
            if (memory.Length != entry.Length) throw new InvalidDataException("Extracted file size does not match.");
            AtomicFile.Write(target, memory.ToArray());
        }
    }
}
