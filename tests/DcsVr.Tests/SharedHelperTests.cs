using System.Text;
using DcsVr.Core;

namespace DcsVr.Tests;

/// <summary>Helpers merged in the 2026-11-29 technical-debt pass. Each test compares the shared helper with a copy of
/// the code it replaced, so the merge is proven to keep the exact behaviour.</summary>
static class SharedHelperTests
{
    public static void Register(Action<string, Action> test, Action<bool, string> require, string root)
    {
        test("SharedFile reads a log's head and tail as the readers it replaced did", () =>
        {
            var folder = Directory.CreateDirectory(Path.Combine(root, "shared-file")).FullName;
            // A multi-byte character on every boundary tried below, so a cut character is checked too.
            var text = string.Concat(Enumerable.Range(0, 400).Select(i => $"line {i} é ü 漢\n"));
            var bytes = Encoding.UTF8.GetBytes(text);
            var path = Path.Combine(folder, "log.txt");
            File.WriteAllBytes(path, bytes);
            File.WriteAllBytes(Path.Combine(folder, "empty.txt"), []);
            // Another program writing the file: it holds it open for writing and shares reading.
            using var writer = new FileStream(path, FileMode.Open, FileAccess.ReadWrite, FileShare.ReadWrite | FileShare.Delete);
            foreach (var size in new long[] { 0, 1, 7, 8, 9, 4096, bytes.Length - 1, bytes.Length, bytes.Length + 1, 1 << 20 })
            {
                require(SharedFile.ReadHead(path, size) == OldHead(path, size), $"head of {size} bytes as before");
                require(SharedFile.ReadTail(path, size) == OldTail(path, size), $"tail of {size} bytes as before");
            }
            require(SharedFile.ReadHead(path, 1 << 20) == text && SharedFile.ReadTail(path, 1 << 20) == text, "a shorter file is read whole");
            require(SharedFile.ReadHead(path, 8).EndsWith('\uFFFD'), "a character cut at the edge decodes as U+FFFD");
            var empty = Path.Combine(folder, "empty.txt");
            require(SharedFile.ReadHead(empty, 100) == "" && SharedFile.ReadTail(empty, 100) == "", "an empty file reads empty");
            var missing = Path.Combine(folder, "missing.txt");
            require(Throws<FileNotFoundException>(() => SharedFile.ReadHead(missing, 10)) && Throws<FileNotFoundException>(() => SharedFile.ReadTail(missing, 10)),
                "a missing file throws as before (the callers catch IOException)");
        });

        test("ProcessList.ByName lists by name and treats a failed listing as none", () =>
        {
            var self = System.Diagnostics.Process.GetCurrentProcess();
            var found = ProcessList.ByName(self.ProcessName);
            try { require(found.Any(p => p.Id == self.Id), "this process is listed by its own name"); }
            finally { foreach (var p in found) p.Dispose(); }
            require(ProcessList.ByName("no-such-process-dcsc-" + Guid.NewGuid().ToString("N")).Length == 0, "an unknown name lists nothing");
            require(ProcessList.ByName("x", _ => throw new InvalidOperationException("counters missing")).Length == 0, "InvalidOperationException = none");
            require(ProcessList.ByName("x", _ => throw new System.ComponentModel.Win32Exception(5)).Length == 0, "Win32Exception = none");
            require(Throws<ArgumentException>(() => ProcessList.ByName("x", _ => throw new ArgumentException("bad"))), "any other exception still goes to the caller");
        });

        test("LastFlight finds the module folder of a dcs.log as before", () =>
        {
            foreach (var log in new[] { Path.Combine(root, "Saved Games", "DCS", "Logs", "dcs.log"), Path.Combine(root, "Saved Games", "DCS.openbeta", "Logs", "dcs.log"), @"C:\dcs.log", @"C:\Logs\dcs.log" })
            {
                var savedGames = Path.GetDirectoryName(Path.GetDirectoryName(Path.GetFullPath(log)));
                var oldPrefetch = savedGames is not null ? Path.Combine(savedGames, "Scripts", "DcsQvCull", "DcsQvCullPrefetch.log") : null;
                var oldModuleLog = savedGames is not null ? EngineOptimizations.ModuleLog(Path.Combine(savedGames, "Scripts", "DcsQvCull")) : null;
                require(LastFlight.PrefetchLog(log) == oldPrefetch, "prefetch log as before: " + log);
                require(LastFlight.ModuleLog(log) == oldModuleLog, "module log as before: " + log);
            }
            require(LastFlight.ModuleFolderOf(@"C:\dcs.log") is null, "a log at a drive root has no module folder");
        });
    }

    static bool Throws<T>(Action action) where T : Exception
    {
        try { action(); } catch (T) { return true; }
        return false;
    }

    // The replaced code, verbatim (LastFlight.ReadHead / ReadTail before the merge; HeadsetRuntime, HeadsetRefresh and
    // PimaxFovea had the same lines inline).
    static string OldHead(string path, long bytes)
    {
        using var stream = new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.ReadWrite | FileShare.Delete);
        var buffer = new byte[Math.Min(bytes, stream.Length)]; stream.ReadExactly(buffer);
        return Encoding.UTF8.GetString(buffer);
    }
    static string OldTail(string path, long bytes)
    {
        using var stream = new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.ReadWrite | FileShare.Delete);
        var length = Math.Min(bytes, stream.Length); stream.Seek(-length, SeekOrigin.End);
        var buffer = new byte[length]; stream.ReadExactly(buffer);
        return Encoding.UTF8.GetString(buffer);
    }
}
