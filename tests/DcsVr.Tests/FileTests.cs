using System.Diagnostics;
using System.IO.Compression;
using System.Text;
using DcsVr.Core;

namespace DcsVr.Tests;

/// <summary>Files DCS Control reads and writes: options.lua, ZIP packages, INI, manifests, hashes, paths, and the transaction that writes them.</summary>
static class FileTests
{
    /// <summary>A plan's files, one of which another program writes between its check and its backup.</summary>
    private sealed class WrittenMeanwhile(IReadOnlyList<FileMutation> files, int at, Action write) : IReadOnlyList<FileMutation>
    {
        public int Count => files.Count;
        public FileMutation this[int index] { get { if (index == at) write(); return files[index]; } }
        public IEnumerator<FileMutation> GetEnumerator() => files.GetEnumerator();
        System.Collections.IEnumerator System.Collections.IEnumerable.GetEnumerator() => GetEnumerator();
    }

    public static void Register()
    {
        Test("Test-folder pruning skips a run still going (its lock held) and folders touched in the last hour", () =>
        {
            var runs = Path.Combine(root, "prune-runs");
            string Run(string name, bool withLock, DateTime touched)
            {
                var folder = Path.Combine(runs, name); Directory.CreateDirectory(folder); File.WriteAllText(Path.Combine(folder, "fixture.txt"), "x");
                if (withLock) File.WriteAllText(Path.Combine(folder, RunLock), "");
                Directory.SetLastWriteTimeUtc(folder, touched); return folder;
            }
            var held = Run("held", true, DateTime.UtcNow.AddDays(-2)); var finished = Run("finished", true, DateTime.UtcNow.AddDays(-2));
            var noLock = Run("older-version", false, DateTime.UtcNow.AddDays(-3)); var recent = Run("recent", false, DateTime.UtcNow.AddMinutes(-5));
            using (new FileStream(Path.Combine(held, RunLock), FileMode.Open, FileAccess.ReadWrite, FileShare.None)) PruneRuns(runs, 0, DateTime.UtcNow.AddHours(-1));
            Require(Directory.Exists(held) && Directory.Exists(recent) && !Directory.Exists(finished) && !Directory.Exists(noLock), "Only finished runs older than an hour go");
            Require(File.Exists(Path.Combine(root, RunLock)), "This run holds its own lock");
            Throws<IOException>(() => new FileStream(Path.Combine(root, RunLock), FileMode.Open, FileAccess.ReadWrite, FileShare.None).Dispose());
        });
        Test("Lua existing replacement preserves unrelated text", () => { var patched = new LuaOptions(Lua).Set(["VR", "openxr_quadView"], false); Require(patched == Lua.Replace("openxr_quadView = true", "openxr_quadView = false")); });
        Test("Lua missing field in table without trailing comma", () => { var p = new LuaOptions(Lua).Set(["VR", "openxr_eyeGaze"], true); Require(new LuaOptions(p).Get("VR", "openxr_eyeGaze") == "true"); Require(p.Contains("\r\n")); });
        Test("Lua empty table insertion", () => Require(new LuaOptions(new LuaOptions("options={VR={}}").Set(["VR", "enable"], true)).Get("VR", "enable") == "true"));
        Test("Lua strings escape quotes and backslashes", () => { var value = "a\\b\"c\n"; var patched = new LuaOptions(Lua).Set(["graphics", "Upscaling"], value); Require(new LuaOptions(patched).Get("graphics", "Upscaling")!.Contains("\\n")); });
        Test("Lua rejects execution", () => Throws<InvalidDataException>(() => new LuaOptions("options = os.execute('test')")));
        Test("Lua rejects trailing executable code", () => Throws<InvalidDataException>(() => new LuaOptions("options={}\nos.execute('test')")));
        Test("Lua rejects duplicate keys", () => Throws<InvalidDataException>(() => new LuaOptions("options={VR={enable=true,enable=false}}")));
        Test("Lua refuses replacing a table", () => Throws<InvalidDataException>(() => new LuaOptions(Lua).Set(["VR"], false)));
        Test("Lua BOM and long comments", () => Require(new LuaOptions("\uFEFF--[[hello]]\noptions={VR={enable=true}}").Get("VR", "enable") == "true"));
        Test("Lua actual DCS parse and patch without writing", () =>
        {
            // Reads this PC's own options.lua: only on request, so the run never depends on the build machine.
            if (Environment.GetEnvironmentVariable("DCSVR_TEST_REAL_OPTIONS") != "1") { Skip("reads the real Saved Games options.lua (set DCSVR_TEST_REAL_OPTIONS=1)"); return; }
            var path = Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.UserProfile), "Saved Games/DCS/Config/options.lua");
            if (!File.Exists(path)) { Skip("no " + path); return; }
            var before = Hashing.FileSha256(path); var text = File.ReadAllText(path); var patch = LuaOptions.Patch(text, new Dictionary<string, object> { ["VR.openxr_quadView"] = false, ["VR.openxr_eyeGaze"] = false, ["VR.enable"] = true });
            Require(new LuaOptions(patch).Get("VR", "openxr_quadView") == "false"); Require(before == Hashing.FileSha256(path));
        });
        foreach (var unsafePath in new[] { "../outside", "a/../../outside", @"..\outside", @"C:\outside", "file:stream", "CON.txt", "a/NUL", "LPT1.bin", "name.", "name ", "a//b" })
            Test("Reject unsafe path " + unsafePath, () => Throws<InvalidDataException>(() => PathPolicy.UnderRoot(root, unsafePath)));
        Test("ZIP extracts ordinary nested files", () => { var z = Zip("normal.zip", ("a/", ""), ("a/test.txt", "hello")); var d = Path.Combine(root, "unzipped"); ComponentCache.ExtractZip(z, d); Require(File.ReadAllText(Path.Combine(d, "a/test.txt")) == "hello"); });
        Test("ZIP validates all paths before extraction", () => { var z = Zip("hostile.zip", ("valid.txt", "first"), ("../outside.txt", "bad")); var d = Path.Combine(root, "hostile"); Throws<InvalidDataException>(() => ComponentCache.ExtractZip(z, d)); Require(!Directory.Exists(d)); });
        Test("ZIP rejects case-insensitive duplicate paths", () => { var z = Zip("duplicate.zip", ("A.txt", "1"), ("a.txt", "2")); Throws<InvalidDataException>(() => ComponentCache.ExtractZip(z, Path.Combine(root, "duplicate"))); });
        Test("ZIP rejects symbolic links", () =>
        {
            var z = Zip("symlink.zip", ("link", "target")); using (var a = ZipFile.Open(z, ZipArchiveMode.Update)) a.Entries[0].ExternalAttributes = unchecked((int)0xA0000000);
            Throws<InvalidDataException>(() => ComponentCache.ExtractZip(z, Path.Combine(root, "symlink")));
        });
        Test("Package digest rejects modified archive", () => { var z = Zip("digest.zip", ("a", "b")); Throws<InvalidDataException>(() => new ComponentCache(Path.Combine(root, "digest-cache")).Import(PackageCatalog.Get("ofxr"), z)); });
        foreach (var package in PackageCatalog.All)
            Test("Official package integrity " + package.Id, () => { var archive = Path.Combine(workspace, ".cache/packages", package.ArchiveName); Require(Hashing.FileSha256(archive) == package.Sha256); var d = new ComponentCache(Path.Combine(root, "package-cache")).Import(package, archive); Require(Directory.EnumerateFiles(d, "*", SearchOption.AllDirectories).Any()); });
        Test("Explicit manifest keeps extension metadata", () =>
        {
            var dll = Make("manifest/layer.dll", "fixture"); var path = Make("manifest/manifest.json", "{\"api_layer\":{\"name\":\"layer\",\"library_path\":\"layer.dll\",\"disable_environment\":\"DISABLE\",\"instance_extensions\":[{\"name\":\"XR_VARJO_quad_views\"}]}}");
            var result = ConfigurationWriters.ExplicitManifest(File.ReadAllText(path), path); Require(result.Contains("XR_VARJO_quad_views")); Require(!result.Contains("disable_environment")); Require(result.Contains("layer.dll"));
        });
        Test("Explicit manifest rejects missing library", () => Throws<InvalidDataException>(() => ConfigurationWriters.ExplicitManifest("{\"api_layer\":{\"library_path\":\"absent.dll\"}}", Path.Combine(root, "x.json"))));
        Test("Transaction restores bytes exactly and removes new files", () =>
        {
            var old = Make("transaction/original", "old\r\nexact"); var fresh = Path.Combine(root, "transaction/new"); var store = new TransactionStore(Path.Combine(root, "journals/normal"));
            var j = store.Apply(new("fixture", "Test", [new(old, Hashing.FileSha256(old), Encoding.UTF8.GetBytes("new"), "test"), new(fresh, null, new byte[] { 1, 2 }, "new")], new Dictionary<string, string>(), "fixture"));
            Require(File.ReadAllText(old) == "new"); Require(store.Restore(j.Id).Complete); Require(File.ReadAllText(old) == "old\r\nexact"); Require(!File.Exists(fresh)); Require(store.Restore(j.Id).Complete);
        });
        Test("Transaction rolls back partial failure", () =>
        {
            var first = Make("rollback/first", "old"); var second = Path.Combine(root, "rollback/second"); var store = new TransactionStore(Path.Combine(root, "journals/rollback"));
            Throws<IOException>(() => store.Apply(new("fixture", "Test", [new(first, Hashing.FileSha256(first), new byte[] { 4 }, "one"), new(second, null, new byte[] { 5 }, "two")], new Dictionary<string, string>(), "fixture"), i => { if (i == 1) throw new IOException("Injected failure"); }));
            Require(File.ReadAllText(first) == "old"); Require(!File.Exists(second)); Require(store.List()[0].Status == "restored");
        });
        Test("Transaction protects edits after installation", () =>
        {
            var path = Make("conflict/file", "old"); var store = new TransactionStore(Path.Combine(root, "journals/conflict")); var j = store.Apply(new("fixture", "Test", [new(path, Hashing.FileSha256(path), new byte[] { 4 }, "one")], new Dictionary<string, string>(), "fixture"));
            AtomicFile.WriteText(path, "user-edit"); var r = store.Restore(j.Id); Require(!r.Complete && r.Conflicts.Count == 1); Require(File.ReadAllText(path) == "user-edit");
        });
        Test("Transaction detects changes since preview", () =>
        {
            var path = Make("race/file", "old"); var hash = Hashing.FileSha256(path); AtomicFile.WriteText(path, "edit"); var store = new TransactionStore(Path.Combine(root, "journals/race"));
            Throws<IOException>(() => store.Apply(new("fixture", "Test", [new(path, hash, new byte[] { 4 }, "one")], new Dictionary<string, string>(), "fixture"))); Require(File.ReadAllText(path) == "edit");
        });
        Test("Transaction that stops while it makes its backups leaves no folder behind", () =>
        {
            var first = Make("backups-stopped/first", "old"); var second = Make("backups-stopped/second", "old"); var store = new TransactionStore(Path.Combine(root, "journals/backups-stopped"));
            FileMutation Change(string path) => new(path, Hashing.FileSha256(path), new byte[] { 4 }, "one");
            Throws<IOException>(() => store.Apply(new("fixture", "Test", new WrittenMeanwhile([Change(first), Change(second)], 1, () => AtomicFile.WriteText(second, "edit")), new Dictionary<string, string>(), "fixture")));
            Require(File.ReadAllText(first) == "old" && File.ReadAllText(second) == "edit" && store.List().Count == 0, "nothing was written");
            Require(Directory.GetDirectories(store.StateDirectory).Length == 0, "left behind: " + string.Join(", ", Directory.GetFiles(store.StateDirectory, "*", SearchOption.AllDirectories).Select(Path.GetFileName)));
        });
        Test("Transaction detects altered backup", () =>
        {
            var path = Make("corrupt/file", "old"); var store = new TransactionStore(Path.Combine(root, "journals/corrupt")); var j = store.Apply(new("fixture", "Test", [new(path, Hashing.FileSha256(path), new byte[] { 4 }, "one")], new Dictionary<string, string>(), "fixture"));
            AtomicFile.WriteText(Path.Combine(store.StateDirectory, j.Id, j.Entries[0].BackupFile!), "corrupt"); Throws<InvalidDataException>(() => store.Restore(j.Id)); Require(File.ReadAllBytes(path).SequenceEqual(new byte[] { 4 }));
        });
        Test("Transaction rejects unsafe restore ID", () => Throws<InvalidDataException>(() => new TransactionStore(root).Restore("../other")));
        Test("Hashing: cached hashes follow a change of size or time and never cache a file written just now; a scope reads an unchanged file once", () =>
        {
            string Sha(string text) => Hashing.BytesSha256(Encoding.UTF8.GetBytes(text));
            var path = Make("hashing/file.bin", "first content"); var old = DateTime.UtcNow.AddMinutes(-10);
            File.SetLastWriteTimeUtc(path, old); File.SetCreationTimeUtc(path, old);
            Require(Hashing.FileSha256Cached(path) == Sha("first content"));
            File.WriteAllText(path, "other content"); // the same size, written now
            Require(Hashing.FileSha256Cached(path) == Sha("other content"), "Written just now: hashed again");
            File.SetLastWriteTimeUtc(path, old.AddMinutes(1));
            Require(Hashing.FileSha256Cached(path) == Sha("other content"));
            File.WriteAllText(path, "third content"); File.SetLastWriteTimeUtc(path, old.AddMinutes(2));
            Require(Hashing.FileSha256Cached(path) == Sha("third content"), "Another write time: hashed again");
            var bytes = File.ReadAllBytes(path);
            Require(Hashing.ContentSha256(bytes) == Sha("third content") && Hashing.ContentSha256([1, 2, 3]) == Hashing.BytesSha256([1, 2, 3]), "Content hashes");
            using (Hashing.Scope())
            {
                var once = Hashing.FileSha256(path);
                using (Hashing.Scope()) // nested: the outer one's
                using (new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.None))
                    Require(Hashing.FileSha256(path) == once, "Within a scope an unchanged file is not read again");
            }
            using (new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.None)) Throws<IOException>(() => Hashing.FileSha256(path));
            // Only passes are remembered: a refused runtime is checked (and refused) again.
            var junk = Encoding.UTF8.GetBytes("MZ not a real runtime");
            Throws<InvalidDataException>(() => NativeBinary.VerifyNeuralRuntime(junk, allowModified: true));
            Throws<InvalidDataException>(() => NativeBinary.VerifyNeuralRuntime(junk, allowModified: true));
        });
        Test("A restore resumed after a conflict removes the empty folder of a created file, never the root", () =>
        {
            var bin = Path.Combine(root, "resume-folder/bin"); Directory.CreateDirectory(bin);
            var folder = Path.Combine(bin, "Component"); var file = Path.Combine(folder, "settings.ini");
            var store = new TransactionStore(Path.Combine(root, "journals/resume-folder"));
            var journal = store.Apply(new("p", "p", [new FileMutation(file, null, Encoding.UTF8.GetBytes("[A]\nX=1\n"), "test", Root: bin)], new Dictionary<string, string>(), "fixture"));
            File.WriteAllText(file, "edited by the component");
            Require(!store.Restore(journal.Id).Complete && File.Exists(file));
            File.WriteAllText(file, "[A]\nX=1\n");
            Require(store.Restore(journal.Id).Complete && !Directory.Exists(folder) && Directory.Exists(bin));
        });
        Test("Transaction rejects duplicate mutations", () => { var f = new FileMutation(Path.Combine(root, "same"), null, new byte[] { 1 }, "test"); Throws<InvalidDataException>(() => new TransactionStore(Path.Combine(root, "journals/duplicates")).Apply(new("test", "test", [f, f], new Dictionary<string, string>(), "fixture"))); });
        Test("Unsigned malformed DLL rejected", () => { var path = Make("binary/fake.dll", "MZ"); var v = NativeBinary.Inspect(path); Require(!v.IsX64 && !v.TrustedSignature); });
        Test("Package acquisition verifies an imported official archive and rejects altered input", () =>
        {
            var package = PackageCatalog.Get("sboys"); var cache = Path.Combine(root, "acquisition/cache");
            var archive = PackageAcquisition.Acquire(package, cache, Path.Combine(workspace, ".cache/packages", package.ArchiveName)).GetAwaiter().GetResult();
            Require(Hashing.FileSha256(archive) == package.Sha256);
            var bad = Make("acquisition/bad.zip", "bad"); Throws<InvalidDataException>(() => PackageAcquisition.Acquire(package, cache, bad).GetAwaiter().GetResult());
            Require(Hashing.FileSha256(archive) == package.Sha256);
        });
        Test("Downloaded package checks its digest before committing cache bytes", () =>
        {
            var bytes = System.Text.Encoding.UTF8.GetBytes("verified fixture archive");
            var package = new ComponentPackage("fixture", "1", "fixture.zip", "https://example.invalid/fixture.zip", Hashing.BytesSha256(bytes), "MIT", "fixture");
            var cache = Path.Combine(root, "network-fixture/cache");
            using var client = new HttpClient(new FixtureHttpHandler(bytes));
            var path = PackageAcquisition.Acquire(package, cache, client: client).GetAwaiter().GetResult(); Require(File.ReadAllBytes(path).SequenceEqual(bytes));
            AtomicFile.WriteText(path, "corrupt old cache"); using var badClient = new HttpClient(new FixtureHttpHandler([1, 2, 3]));
            Throws<InvalidDataException>(() => PackageAcquisition.Acquire(package, cache, client: badClient).GetAwaiter().GetResult());
            Require(File.ReadAllText(path) == "corrupt old cache");
        });
        Test("Runtime preflight rejects a non-PE or x86 DLL", () =>
        {
            var dll = Make("readiness-bad/runtime.dll", "stub"); var runtime = Make("readiness-bad/runtime.json", JsonData.Serialize(new { runtime = new { library_path = dll } }));
            var report = Readiness.Check(new VrProfile { QuadViews = QuadProvider.None }, new() { PimaxRuntime = runtime }, new ControlService(root, Path.Combine(root, "readiness-bad/state")));
            Require(report.Checks.Single(c => c.Id == "runtime").State == CheckState.Error && !NativeBinary.IsX64(dll));
        });
        Test("Junctions above the authorized root are accepted, links below it are rejected", () =>
        {
            var target = Path.GetFullPath(Path.Combine(root, "junction/target")); Directory.CreateDirectory(target);
            var link = Path.GetFullPath(Path.Combine(root, "junction/moved")); var inner = Path.GetFullPath(Path.Combine(root, "junction/real/linked"));
            Directory.CreateDirectory(Path.Combine(root, "junction/real"));
            try
            {
                foreach (var (from, to) in new[] { (link, target), (inner, target) })
                {
                    using var mklink = Process.Start(new ProcessStartInfo("cmd.exe", $"/c mklink /J \"{from}\" \"{to}\"") { UseShellExecute = false, RedirectStandardOutput = true, CreateNoWindow = true })!;
                    mklink.WaitForExit(); Require(mklink.ExitCode == 0, "mklink /J failed");
                }
                Require(PathPolicy.UnderRoot(link, "Config/options.lua").StartsWith(link, StringComparison.OrdinalIgnoreCase));
                PathPolicy.RejectReparsePoints(Path.Combine(link, "options.lua"));
                Throws<InvalidDataException>(() => PathPolicy.UnderRoot(Path.Combine(root, "junction/real"), "linked/options.lua"));
                Throws<InvalidDataException>(() => PathPolicy.RejectReparsePoints(link));
            }
            finally
            {   // the junctions only: one left here keeps the whole worktree from being cleared away (scripts/prune-worktrees.ps1)
                foreach (var made in new[] { link, inner }) if (Directory.Exists(made)) Directory.Delete(made);
            }
            Require(Directory.Exists(target), "what they pointed to stays");
        });
        Test("Lua decodes numeric, hexadecimal and skip escapes and compares numbers by value", () =>
        {
            var lua = new LuaOptions("options={graphics={maxFPS=0x5A, scale=.5, neg=-1e2, s=\"\\65\\x42\\z   C\"}}");
            Require(LuaOptions.NormalizeLiteral(lua.Get("graphics", "maxFPS")) == LuaOptions.NormalizeLiteral("90.0"));
            Require(LuaOptions.NormalizeLiteral(lua.Get("graphics", "scale")) == LuaOptions.NormalizeLiteral("0.5"));
            Require(LuaOptions.NormalizeLiteral(lua.Get("graphics", "neg")) == LuaOptions.NormalizeLiteral("-100"));
            // DCS uses Lua 5.1: \ddd is decimal; \x and \z are not escapes and keep their letter.
            Require(LuaOptions.NormalizeLiteral(lua.Get("graphics", "s")) == LuaOptions.NormalizeLiteral("\"Ax42z   C\""));
            Throws<InvalidDataException>(() => new LuaOptions("options={a=\"\\300\"}"));
            Throws<InvalidDataException>(() => new LuaOptions("options={a=0x}"));
        });
        Test("NVIDIA signer requires the exact organization", () =>
        {
            Require(NativeBinary.IsNvidiaSigner("CN=NVIDIA Corporation, OU=2-J, O=NVIDIA Corporation, L=Santa Clara, S=California, C=US"));
            Require(!NativeBinary.IsNvidiaSigner("CN=NVIDIA Corporation, O=Not NVIDIA Corporation Ltd, C=US"));
            Require(!NativeBinary.IsNvidiaSigner("CN=NVIDIA Corporation"));
            Require(!NativeBinary.IsNvidiaSigner(null));
        });
        Test("INI comparison is section-aware and ignores trailing comments", () =>
        {
            var owned = IniFile.Parse("[A]\nX=1\n");
            Require(IniFile.Matches("[A]\nX=1 ; added by the component\n[B]\nX=2\n", owned));
            Require(!IniFile.Matches("[B]\nX=1\n[A]\nX=2\n", owned));
            Require(IniFile.Matches("[A] ; owned by the component\nX=1\n", owned));
        });
        Test("INI journals with unqualified keys from earlier builds still match", () =>
        {
            var text = "[CheekyFoveatedDLSS]\nEnabled=1\nNrIntensity=0.349999994\n";
            Require(IniFile.Matches(text, new Dictionary<string, string> { ["Enabled"] = "1", ["NrIntensity"] = "0.35" }));
            Require(!IniFile.Matches(text, new Dictionary<string, string> { ["Enabled"] = "0" }));
            Require(!IniFile.Matches("[A]\nX=1\n[B]\nX=1\n", new Dictionary<string, string> { ["X"] = "1" })); // ambiguous name
        });
    }
}
