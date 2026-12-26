using System.Text;
using DcsVr.Core;

namespace DcsVr.Tests;

/// <summary>The record of original files: backups, Back to stock DCS, leftovers, renamed folders and journals of older versions.</summary>
static class OriginalsTests
{
    // A lost record of originals (a reinstalled Windows, a cleaned %LOCALAPPDATA%): DCS Control's own files are still in DCS.
    internal static (string Bin, string SavedGames, HashSet<string> Own) LeftoverFixture(string name)
    {
        var prefix = "leftovers/" + name;
        var own = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        string Ours(string relative, string text) { var path = Make(prefix + "/" + relative, text); own.Add(Hashing.FileSha256(path)); return path; }
        Ours("dcs/bin/dxgi.dll", "MZ DCS Control's Cheeky loader " + name);
        Make(prefix + "/dcs/bin/dxgi2.dll", "MZ ReShade " + name);
        Ours("dcs/bin/CheekyFoveatedDLSS/CheekyFoveatedDLSSHost.dll", "host " + name);
        Ours("dcs/bin/CheekyFoveatedDLSS/CheekyFoveatedDLSSRuntime.dll", "runtime " + name);
        Make(prefix + "/dcs/bin/CheekyFoveatedDLSS/CheekyFoveatedDLSS.ini", "[CheekyFoveatedDLSS]\nEnabled=1\n");
        Make(prefix + "/dcs/bin/CheekyFoveatedDLSS/nvngx_dlssnr.dll", "the pilot's DLSS 5 runtime copy");
        Make(prefix + "/dcs/bin/CheekyFoveatedDLSS/CheekyFoveatedDLSS-Host.log", "log");
        Make(prefix + "/dcs/bin/CheekyFoveatedDLSS-Loader.log", "log");
        Make(prefix + "/dcs/bin/DCS.exe", "Never execute this fixture");
        Ours("sg/DCS/Scripts/Hooks/DcsQvCull.lua", "hook " + name);
        Make(prefix + "/sg/DCS/Scripts/Hooks/SHTelemetry.lua", "another program's hook");
        Ours("sg/DCS/Scripts/DcsQvCull/DcsQvCull.dll", "module " + name);
        Ours("sg/DCS/Scripts/DcsQvCull/payload/DcsQvCullPayload.dll", "payload " + name);
        Make(prefix + "/sg/DCS/Scripts/DcsQvCull/DcsQvCull.ini", "; Written by DCS Control");
        Make(prefix + "/sg/DCS/Scripts/DcsQvCull/report_1.txt", "a bench report");
        Make(prefix + "/sg/DCS/Config/options.lua", Lua);
        return (Path.GetFullPath(Path.Combine(root, prefix, "dcs/bin")), Path.GetFullPath(Path.Combine(root, prefix, "sg/DCS")), own);
    }
    internal static string MarkRuntime() { Make("mark/runtime.dll", "Never load this fixture"); return Make("mark/runtime.json", "{\"runtime\":{\"library_path\":\"runtime.dll\"}}"); }

    public static void Register()
    {
        Test("Originals: the first write backs up, later applies overwrite anything without conflicts, Back to stock DCS puts back exact bytes", () =>
        {
            var replaced = Make("originals/basic/replaced.cfg", "original\r\nexact"); var created = Path.Combine(root, "originals/basic/created.json");
            var store = new OriginalsStore(Path.Combine(root, "originals/basic/state"));
            var first = store.Apply(Plan("one", Write(replaced, "installed"), Write(created, "{}")));
            Require(File.ReadAllText(replaced) == "installed" && File.ReadAllText(created) == "{}" && first.ReplacedForeign.SequenceEqual([replaced]), "Written; the existing file was another program's");
            // A file DCS Control created, edited by the user or left by anything else: the next apply simply overwrites it.
            // (Another program's file changed after DCS Control replaced it has its own test below.)
            AtomicFile.WriteText(created, "edited");
            var second = store.Apply(Plan("two", Write(replaced, "second"), Write(created, "{\"v\":2}")));
            Require(File.ReadAllText(replaced) == "second" && second.ReplacedForeign.Count == 0 && store.Status() is { Count: 2, State: "applied", ProfileId: "two" }, "Overwritten");
            Require(Directory.GetFiles(store.Directory, "*.original").Length == 1, "One backup: the original, taken the first time");
            AtomicFile.WriteText(created, "edited again");
            Require(store.RestoreOriginals().Complete && File.ReadAllText(replaced) == "original\r\nexact" && !File.Exists(created), "Originals back; a created file goes whatever it held");
            Require(store.Status() is { Count: 0, State: "clean", Current: null } && Directory.GetFiles(store.Directory, "*.original").Length == 0, "Nothing left to restore");
            Require(store.Status().LastAction == "Restored 2 original files", store.Status().LastAction ?? "no last action");
            Require(store.RestoreOriginals() is { Complete: true, LeftInPlace: null }, "Restoring twice is harmless");
        });
        Test("Originals: a re-apply leaves a file that already holds the planned bytes untouched, records it as written, and writes changed ones", () =>
        {
            var dll = Path.Combine(root, "originals/same/bin/component.dll"); var ini = Make("originals/same/bin/component.ini", "a=1");
            var store = new OriginalsStore(Path.Combine(root, "originals/same/state"));
            store.Apply(Plan("one", Write(dll, "component v1"), Write(ini, "a=2")));
            var before = store.Read().Current!.Entries.Single(e => e.Path == Path.GetFullPath(dll));
            var old = DateTime.UtcNow.AddHours(-1); File.SetLastWriteTimeUtc(dll, old); File.SetCreationTimeUtc(dll, old);
            var again = store.Apply(Plan("one", Write(dll, "component v1"), Write(ini, "a=3")));
            Require(File.GetLastWriteTimeUtc(dll) == old && File.ReadAllText(dll) == "component v1", "The identical file is not written again");
            Require(File.ReadAllText(ini) == "a=3", "The changed file is written");
            var after = again.Current.Entries.Single(e => e.Path == Path.GetFullPath(dll));
            Require(after.InstalledSha256 == before.InstalledSha256 && after.PreviousSha256 == before.PreviousSha256 && after.Applied, "Recorded exactly as a written file");
            // Changed since (other bytes of the same length, another write time): written again.
            File.WriteAllText(dll, "component v2"); File.SetLastWriteTimeUtc(dll, old.AddMinutes(5)); File.SetCreationTimeUtc(dll, old);
            store.Apply(Plan("one", Write(dll, "component v1"), Write(ini, "a=3")));
            Require(File.ReadAllText(dll) == "component v1", "A changed file is written again");
            Require(store.RestoreOriginals().Complete && !File.Exists(dll) && File.ReadAllText(ini) == "a=1", "Back to stock DCS as before");
        });
        Test("Originals: another program's file is backed up once, replaced, reported and brought back", () =>
        {
            var bin = Path.Combine(root, "originals/foreign/bin"); var dxgi = Make("originals/foreign/bin/dxgi.dll", "ReShade");
            var store = new OriginalsStore(Path.Combine(root, "originals/foreign/state"));
            var applied = store.Apply(Plan("cheeky", Write(dxgi, "cheeky loader", bin)));
            Require(applied.ReplacedForeign.SequenceEqual([dxgi]) && store.Status().Files.Single() is { Action: "restore", Foreign: true }, "Reported as another program's file");
            Require(store.Apply(Plan("cheeky", Write(dxgi, "cheeky loader v2", bin))).ReplacedForeign.Count == 0, "Reported once");
            Require(store.RestoreOriginals().Complete && File.ReadAllText(dxgi) == "ReShade");
        });
        Test("Leftovers: DCS Control's files without a record go, the pilot's chained dxgi.dll comes back, other files stay", () =>
        {
            var f = LeftoverFixture("sweep");
            var found = Leftovers.Find([f.Bin], [f.SavedGames], f.Own, []).ToList();
            Require(found.Count == 11, "Cheeky runtime and companions, loader log, chained dxgi2.dll, hook, module, payload and INI: " + found.Count);
            Require(found.Single(l => l.RenameTo is not null) is { } chained && chained.Path.EndsWith("dxgi2.dll") && chained.RenameTo!.EndsWith("dxgi.dll"), "dxgi2.dll is put back, not removed");
            Require(!found.Any(l => l.Path.EndsWith(@"bin\dxgi.dll")), "The loader goes when dxgi2.dll takes its place, not before");
            Require(Leftovers.Remove(found, _ => { }).Count == 0, "Nothing refused");
            Require(File.ReadAllText(Path.Combine(f.Bin, "dxgi.dll")).StartsWith("MZ ReShade") && !File.Exists(Path.Combine(f.Bin, "dxgi2.dll")), "The pilot's own dxgi.dll is back under its name");
            Require(!Directory.Exists(Path.Combine(f.Bin, "CheekyFoveatedDLSS")) && !File.Exists(Path.Combine(f.Bin, "CheekyFoveatedDLSS-Loader.log")) && File.Exists(Path.Combine(f.Bin, "DCS.exe")), "Cheeky's folder goes, DCS stays");
            Require(File.Exists(Path.Combine(f.SavedGames, "Scripts/Hooks/SHTelemetry.lua")) && !File.Exists(Path.Combine(f.SavedGames, "Scripts/Hooks/DcsQvCull.lua")), "Only DCS Control's hook goes");
            var module = Path.Combine(f.SavedGames, "Scripts/DcsQvCull");
            Require(File.Exists(Path.Combine(module, "report_1.txt")) && !Directory.Exists(Path.Combine(module, "payload")) && !File.Exists(Path.Combine(module, "DcsQvCull.ini")), "An unknown file keeps its folder; the emptied payload folder goes");
            Require(Leftovers.Find([f.Bin], [f.SavedGames], f.Own, []).Count == 0, "A second pass finds nothing");
        });
        Test("Leftovers: a dxgi2.dll that cannot be moved leaves the DLSS 5 loader and what tells it is ours, so the next try puts it back", () =>
        {
            var f = LeftoverFixture("held");
            var dxgi = Path.Combine(f.Bin, "dxgi.dll"); var chained = Path.Combine(f.Bin, "dxgi2.dll"); var cheeky = Path.Combine(f.Bin, "CheekyFoveatedDLSS");
            // The loader of Cheeky's public release, as up to 0.7.8: only the runtime beside it tells that it is DCS Control's.
            var upstream = new HashSet<string>([Hashing.FileSha256(dxgi)], StringComparer.OrdinalIgnoreCase);
            var first = Leftovers.Find([f.Bin], [f.SavedGames], f.Own, [], upstream); IReadOnlyList<string> problems;
            using (new FileStream(chained, FileMode.Open, FileAccess.Read, FileShare.Read)) problems = Leftovers.Remove(first, _ => { });
            Require(problems.Count == 1 && problems[0].Contains("dxgi2.dll"), string.Join(" | ", problems));
            Require(File.ReadAllText(dxgi).StartsWith("MZ DCS Control's") && File.ReadAllText(chained).StartsWith("MZ ReShade") && File.Exists(Path.Combine(cheeky, "CheekyFoveatedDLSSRuntime.dll")), "bin is as it was");
            Require(!File.Exists(Path.Combine(f.SavedGames, "Scripts/Hooks/DcsQvCull.lua")), "the other files are gone");
            // Released, over a loader that is read-only by now.
            File.SetAttributes(dxgi, FileAttributes.ReadOnly);
            Require(Leftovers.Remove(Leftovers.Find([f.Bin], [f.SavedGames], f.Own, [], upstream), _ => { }).Count == 0, "Nothing refused");
            Require(File.ReadAllText(dxgi).StartsWith("MZ ReShade") && !File.Exists(chained) && !Directory.Exists(cheeky), "The pilot's own dxgi.dll is back, DLSS 5's files are gone");
            // One that cannot even be read, on a PC that never read it before: nothing tells that it is DCS Control's.
            f = LeftoverFixture("closed"); dxgi = Path.Combine(f.Bin, "dxgi.dll"); chained = Path.Combine(f.Bin, "dxgi2.dll"); cheeky = Path.Combine(f.Bin, "CheekyFoveatedDLSS");
            upstream = new HashSet<string>([Hashing.FileSha256(dxgi)], StringComparer.OrdinalIgnoreCase);
            using (new FileStream(chained, FileMode.Open, FileAccess.Read, FileShare.None)) problems = Leftovers.Remove(Leftovers.Find([f.Bin], [f.SavedGames], f.Own, [], upstream), _ => { });
            Require(problems.Count == 1 && problems[0].Contains("dxgi2.dll"), "unread: " + string.Join(" | ", problems));
            Require(File.ReadAllText(dxgi).StartsWith("MZ DCS Control's") && File.Exists(chained) && File.Exists(Path.Combine(cheeky, "CheekyFoveatedDLSSRuntime.dll")), "unread: bin is as it was");
            Require(Leftovers.Remove(Leftovers.Find([f.Bin], [f.SavedGames], f.Own, [], upstream), _ => { }).Count == 0 && File.ReadAllText(dxgi).StartsWith("MZ ReShade") && !File.Exists(chained) && !Directory.Exists(cheeky), "unread: the next try");
        });
        Test("Leftovers: the empty menu scene goes too (its presence alone turns Unload menu hangar on); a scene of the pilot's stays", () =>
        {
            var f = LeftoverFixture("menu-scene");
            var scene = Path.Combine(f.SavedGames, "Scripts", "DcsQvCull", ConfigurationWriters.EmptyMenuScene);
            AtomicFile.WriteText(scene, "-- my own scene");
            Require(!Leftovers.Find([f.Bin], [f.SavedGames], f.Own, []).Any(l => l.Path == scene), "not ours");
            AtomicFile.WriteText(scene, ConfigurationWriters.EmptyMenuSceneText());
            Require(!Leftovers.Find([f.Bin], [f.SavedGames], f.Own, [scene]).Any(l => l.Path == scene), "recorded: the record's");
            Require(Leftovers.Remove(Leftovers.Find([f.Bin], [f.SavedGames], f.Own, []), _ => { }).Count == 0 && !File.Exists(scene), "removed");
        });
        Test("Leftovers: a Cheeky, ReShade or file the pilot installed, and anything the record lists, is never a leftover", () =>
        {
            var f = LeftoverFixture("foreign");
            var dxgi = Path.Combine(f.Bin, "dxgi.dll"); var host = Path.Combine(f.Bin, "CheekyFoveatedDLSS/CheekyFoveatedDLSSHost.dll");
            // Upstream Cheeky (another build) and ReShade: bytes DCS Control never shipped.
            AtomicFile.WriteText(dxgi, "MZ upstream Cheeky loader"); AtomicFile.WriteText(host, "upstream host");
            var found = Leftovers.Find([f.Bin], [f.SavedGames], f.Own, []).ToList();
            Require(!found.Any(l => l.Path.Equals(dxgi, StringComparison.OrdinalIgnoreCase) || l.Path.EndsWith("dxgi2.dll")), "Another loader, and the dxgi2.dll it chains, stay");
            Require(found.Any(l => l.Path.EndsWith("CheekyFoveatedDLSSRuntime.dll")) && !found.Any(l => l.Path.Equals(host, StringComparison.OrdinalIgnoreCase)), "Only the file with DCS Control's bytes is ours");
            var hook = Path.Combine(f.SavedGames, "Scripts/Hooks/DcsQvCull.lua");
            var recorded = Leftovers.Find([f.Bin], [f.SavedGames], f.Own, [hook, Path.Combine(f.SavedGames, "Scripts/DcsQvCull/DcsQvCull.dll"), Path.Combine(f.SavedGames, "Scripts/DcsQvCull/payload/DcsQvCullPayload.dll")]);
            Require(!recorded.Any(l => l.Path.Contains(@"Scripts\")), "Files the record lists are Back to stock DCS's normal work, and the INI only goes with a leftover module");
            Require(Leftovers.Find([], [], f.Own, []).Count == 0, "No folders, nothing found");
        });
        Test("Leftovers: files identical to Cheeky's public release are ours only with proof (a runtime DCS Control built, or its mark)", () =>
        {
            var f = LeftoverFixture("upstream");
            var dxgi = Path.Combine(f.Bin, "dxgi.dll"); var cheeky = Path.Combine(f.Bin, "CheekyFoveatedDLSS");
            var host = Path.Combine(cheeky, "CheekyFoveatedDLSSHost.dll"); var runtime = Path.Combine(cheeky, "CheekyFoveatedDLSSRuntime.dll");
            // The stereo route: loader, Host and Runtime all byte-identical to Cheeky's release, as a pilot's own install would be.
            var upstream = new HashSet<string>(new[] { dxgi, host, runtime }.Select(Hashing.FileSha256), StringComparer.OrdinalIgnoreCase);
            var bare = Leftovers.Find([f.Bin], [], f.Own, [], upstream);
            Require(bare.Count == 0, "Without proof nothing in bin is a leftover (a Cheeky the pilot installed): " + string.Join(", ", bare.Select(l => Path.GetFileName(l.Path))));
            Make("leftovers/upstream/dcs/bin/CheekyFoveatedDLSS/" + Leftovers.OwnerMark, Leftovers.OwnerMarkText);
            var marked = Leftovers.Find([f.Bin], [], f.Own, [], upstream);
            Require(marked.Any(l => l.RenameTo == dxgi) && marked.Any(l => l.Path == host) && marked.Any(l => l.Path.EndsWith(Leftovers.OwnerMark)), "With DCS Control's mark they are ours, the mark too");
            // The focus route: the runtime DCS Control built is proof for the upstream loader beside it.
            File.Delete(Path.Combine(cheeky, Leftovers.OwnerMark));
            var focus = Leftovers.Find([f.Bin], [], f.Own, [], new HashSet<string>([Hashing.FileSha256(dxgi)], StringComparer.OrdinalIgnoreCase));
            Require(focus.Any(l => l.RenameTo == dxgi) && focus.Any(l => l.Path == host), "A DCS Control-built runtime proves the loader is ours");
            Require(Leftovers.UpstreamHashes.Contains("d9401877c6609106bd0d121eed5c29ecc5261e2c99378b1321ee16ad19ad3b0c") && !Leftovers.UpstreamHashes.Contains(Leftovers.KnownComponentHashes.First(h => !Leftovers.UpstreamHashes.Contains(h))),
                "The pinned loader is upstream-identical; DCS Control's own builds are not");
            // GitHub #80: from 0.8.0 the loader is DCS Control's own build, recorded under the same component names.
            Require(Leftovers.IsUpstreamEntry("cheeky-focus/dxgi.dll", Leftovers.UpstreamLoaderSha256) && Leftovers.IsUpstreamEntry("cheeky/dxgi.dll", Leftovers.UpstreamLoaderSha256.ToUpperInvariant())
                && !Leftovers.IsUpstreamEntry("cheeky-focus/dxgi.dll", new string('a', 64)) && !Leftovers.IsUpstreamEntry("cheeky/dxgi.dll", new string('b', 64))
                && Leftovers.IsUpstreamEntry("cheeky/CheekyFoveatedDLSS/CheekyFoveatedDLSSHost.dll", new string('c', 64)), "A built loader is DCS Control's own; the archive's loader and host stay upstream");
            // The stereo route's runtime carries DCS Control's decode shader; the one shipped up to 0.8.1 was the archive's.
            Require(Leftovers.UpstreamHashes.Contains(Leftovers.UpstreamRuntimeSha256) && Leftovers.IsUpstreamEntry("cheeky/CheekyFoveatedDLSS/CheekyFoveatedDLSSRuntime.dll", Leftovers.UpstreamRuntimeSha256)
                && !Leftovers.IsUpstreamEntry("cheeky/CheekyFoveatedDLSS/CheekyFoveatedDLSSRuntime.dll", new string('d', 64)), "The corrected runtime is DCS Control's own; the archive's stays upstream");
        });
        Test("A Cheeky profile writes DCS Control's mark next to Cheeky's runtime, and Back to stock DCS removes it", () =>
        {
            var plan = new DeploymentPlanner(new(null, new ComponentCache(Path.Combine(root, "mark/cache")).Import(PackageCatalog.Get("cheeky"), Path.Combine(workspace, ".cache/packages", PackageCatalog.Get("cheeky").ArchiveName)), Path.Combine(workspace, "artifacts/native/cheeky/bin/Release/CheekyOpenXRLayer.dll")))
                .Build(new VrProfile { QuadViews = QuadProvider.None, FoveatedDlss = true }, new() { DcsExecutable = Make("mark/bin/DCS.exe", "fixture"), OptionsPath = Make("mark/options.lua", Lua), PimaxRuntime = MarkRuntime() }, Path.Combine(root, "mark/managed"));
            var mark = plan.Files.Single(p => p.Path.EndsWith(@"CheekyFoveatedDLSS\" + Leftovers.OwnerMark, StringComparison.OrdinalIgnoreCase));
            Require(mark.ExpectedSha256 is null && Encoding.UTF8.GetString(mark.Content) == Leftovers.OwnerMarkText, "Created by the plan");
            var store = new OriginalsStore(Path.Combine(root, "mark/state")); store.Apply(plan);
            Require(File.Exists(mark.Path) && store.RestoreOriginals().Complete && !File.Exists(mark.Path), "Recorded like the other files, so Back to stock DCS removes it");
        });
        Test("Leftovers: every component DCS Control shipped is known, so any version's leftover is recognized", () =>
        {
            var known = Leftovers.KnownComponentHashes;
            Require(known.Count >= 60 && known.All(h => h.Length == 64 && h.All(Uri.IsHexDigit)), "The embedded list loads: " + known.Count);
            Require(known.Contains("d9401877c6609106bd0d121eed5c29ecc5261e2c99378b1321ee16ad19ad3b0c"), "The Cheeky loader of 0.2.3-0.6.2");
            // This version's release folder only, when it was built here: packages of other versions and branches on disk do
            // not decide the result. And only the components that can land in DCS's folders (the list scripts/release-gates.ps1 records).
            var components = Path.Combine(workspace, "artifacts/release", $"DcsControl-{ProductInfo.Version}-win-x64", "files", "components");
            var recorded = Leftovers.RecordedComponentFolders;
            var built = Directory.Exists(components)
                ? Directory.EnumerateFiles(components, "*.sha256", SearchOption.AllDirectories).Where(p => recorded.Any(folder => Path.GetRelativePath(components, p).Replace(Path.DirectorySeparatorChar, '/').StartsWith(folder, StringComparison.OrdinalIgnoreCase))).ToArray() : [];
            var missing = built.Where(p => File.ReadAllText(p).Trim().Split(' ')[0] is { Length: 64 } h && !known.Contains(h)).ToArray();
            Require(missing.Length == 0, "Components built here but not in src/DcsVr.Core/KnownComponents.txt (scripts/build-release.ps1 adds them): " + string.Join(", ", missing.Take(5)));
            var script = File.ReadAllText(Path.Combine(workspace, "scripts/release-gates.ps1"));
            Require(script.Contains("$RecordedComponentFolders = @(" + string.Join(", ", recorded.Select(folder => "'" + folder + "'")) + ")"), "release-gates.ps1 records the same component folders as Leftovers.RecordedComponentFolders");
        });
        Test("Back to stock DCS with a lost record removes DCS Control's files in the DCS shown, and only there", () =>
        {
            var f = LeftoverFixture("service");
            var distribution = Path.Combine(root, "leftovers/service-distribution");
            foreach (var (hash, i) in f.Own.Select((h, i) => (h, i))) Make($"leftovers/service-distribution/components/c{i}.dll.sha256", hash);
            var service = new ControlService(distribution, Path.Combine(root, "leftovers/service-state"));
            var exe = Path.Combine(f.Bin, "DCS.exe"); var options = Path.Combine(f.SavedGames, "Config/options.lua");
            Require(service.LeftoverFiles(null, null).Count == 0, "Without a DCS given, nothing is searched (never the pilot's real Saved Games)");
            Require(service.LeftoverFiles(exe, options).Count == 11 && service.Originals.Status().Count == 0, "Found, though the record is empty");
            Require(service.RestoreOriginals(exe, options).Complete, "Back to stock DCS completes");
            Require(service.LeftoverFiles(exe, options).Count == 0 && File.ReadAllText(Path.Combine(f.Bin, "dxgi.dll")).StartsWith("MZ ReShade"), "Removed, and the pilot's dxgi.dll is back");
            Require(File.ReadAllText(service.Originals.LogPath).Contains("Leftover without a record: removed"), "Each one is logged");
        });
        Test("Originals: a damaged or deleted baseline.json falls back to its previous copy, so no original is lost", () =>
        {
            var bin = Path.Combine(root, "originals/record-prev/bin"); var dxgi = Make("originals/record-prev/bin/dxgi.dll", "ReShade");
            var store = new OriginalsStore(Path.Combine(root, "originals/record-prev/state"));
            var baseline = Path.Combine(store.Directory, "baseline.json");
            store.Apply(Plan("cheeky", Write(dxgi, "cheeky loader", bin)));
            Require(File.Exists(baseline + ".prev") && store.Status() is { State: "applied", Count: 1 }, "The previous generation is kept next to the record");
            // Cut short (a disk error, a sync tool): before 0.7 every Status() threw and the whole interface failed.
            File.WriteAllText(baseline, File.ReadAllText(baseline)[..40]);
            Require(store.Status() is { Count: 1, Problem: null } status && status.State != "damaged", "The previous copy is used");
            Require(File.Exists(baseline) && Directory.EnumerateFiles(store.Directory, "baseline.json.damaged-*").Any(), "Put back in place; the damaged file is kept");
            Require(File.ReadAllText(store.LogPath).Contains("its previous copy was put back"), "Logged");
            Require(store.RestoreOriginals().Complete && File.ReadAllText(dxgi) == "ReShade", "Back to stock DCS puts the original back");
            // Deleted by hand: the next apply would otherwise take DCS Control's own file for the original.
            store.Apply(Plan("cheeky", Write(dxgi, "cheeky loader", bin)));
            store.Apply(Plan("cheeky", Write(dxgi, "cheeky loader 2", bin)));
            File.Delete(baseline);
            Require(store.ReadCurrent() is not null && store.Status() is { State: "applied", Count: 1 }, "A deleted record comes back from its copy");
            Require(store.RestoreOriginals().Complete && File.ReadAllText(dxgi) == "ReShade");
            // A round trip through 0.6.6 (saves baseline.json, never .prev) leaves the copy behind: a record damaged after that
            // shows the damaged state instead of adopting the outdated copy.
            store.Apply(Plan("cheeky", Write(dxgi, "cheeky loader", bin)));
            File.SetLastWriteTimeUtc(baseline + ".prev", DateTime.UtcNow.AddMinutes(-10));
            File.WriteAllText(baseline, File.ReadAllText(baseline)[..40]);
            Require(store.Status() is { State: "damaged", Problem: { } stale } && stale.Contains("older than the record"), "A stale copy is refused");
            Require(store.ReadCurrent() is null, "Quick reads do not take the stale copy either");
        });
        Test("Back to stock DCS with a damaged record (and its copy) removes only DCS Control's own files and starts a new record", () =>
        {
            var f = LeftoverFixture("damaged-record");
            foreach (var (hash, i) in f.Own.Select((h, i) => (h, i))) Make($"leftovers/damaged-record-distribution/components/c{i}.dll.sha256", hash);
            var service = new ControlService(Path.Combine(root, "leftovers/damaged-record-distribution"), Path.Combine(root, "leftovers/damaged-record-state"));
            var exe = Path.Combine(f.Bin, "DCS.exe"); var options = Path.Combine(f.SavedGames, "Config/options.lua");
            var baseline = Path.Combine(service.Originals.Directory, "baseline.json");
            Directory.CreateDirectory(service.Originals.Directory);
            // A newer version's record is not damage: nothing is touched, and the page says to install that version.
            File.WriteAllText(baseline, "{\"schemaVersion\": 3, \"files\": [], \"state\": \"clean\"}");
            Require(service.Originals.Status() is { State: "damaged", Problem: { } newer } && newer.Contains("newer version"), "Newer record shown, no exception");
            Require(service.RestoreOriginals(exe, options) is { Complete: false } refused && refused.Conflicts.Single() == OriginalsStore.NewerMessage && service.LeftoverFiles(exe, options).Count == 11, "Refused, nothing removed");
            File.WriteAllText(baseline, "{\"schemaVersion\": 2, \"files\": [{\"path\": "); File.WriteAllText(baseline + ".prev", "\0\0\0");
            Require(service.Originals.Status() is { State: "damaged", Count: 0, Problem: { } problem } && problem.StartsWith(OriginalsStore.DamagedMessage), "A plain damaged state, never an exception");
            Require(service.Originals.ReadCurrent() is null && service.ReadAppliedProfile() is null && service.LeftoverFiles(exe, options).Count == 11, "Reads that only look keep working");
            var shown = new InventorySnapshot { DcsExecutable = exe, OptionsPath = options, DcsSettings = new Dictionary<string, string> { ["graphics.maxFPS"] = "89" } };
            Require(ReferenceEquals(service.WithOwnFrameCap(shown), shown), "so does the pilot's own frame limit, which the page reads with every state");
            Throws<OriginalsDamagedException>(() => service.SyncApplied(new VrProfile { FpsLimit = FpsLimitMode.Custom, RenderedFpsCap = 60 }, new() { DcsExecutable = exe, OptionsPath = options }));
            Require(File.ReadAllText(options) == Lua, "Launch refuses: nothing guessed, nothing written");
            var result = service.RestoreOriginals(exe, options);
            Require(result.Complete && result.Conflicts[0].Contains("damaged") && result.Conflicts[0].Contains("options.lua"), string.Join("; ", result.Conflicts));
            Require(service.LeftoverFiles(exe, options).Count == 0 && File.ReadAllText(Path.Combine(f.Bin, "dxgi.dll")).StartsWith("MZ ReShade"), "DCS Control's own files went, the pilot's dxgi.dll is back");
            Require(service.Originals.Status() is { State: "clean", Count: 0, Problem: null } && Directory.EnumerateFiles(service.Originals.Directory, "baseline.json.damaged-*").Count() == 2, "A new record starts; the damaged one and its copy are kept");
        });
        Test("Back to stock DCS leaves an owned options.lua setting the pilot changed after DCS Control set it", () =>
        {
            var config = Path.Combine(root, "originals/lua-pilot/Config"); var path = Make("originals/lua-pilot/Config/options.lua", Lua);
            var store = new OriginalsStore(Path.Combine(root, "originals/lua-pilot/state"));
            FileMutation Settings(params (string Key, string? Before, string After)[] changes)
            {
                var text = File.ReadAllText(path); foreach (var c in changes) text = new LuaOptions(text).SetLiteral(c.Key.Split('.'), c.After);
                return new(path, Hashing.FileSha256(path), Encoding.UTF8.GetBytes(text), "options", changes.Select(c => new LuaValueChange(c.Key, c.Before, c.After)).ToArray(), Root: config);
            }
            store.Apply(Plan("a", Settings(("graphics.maxFPS", "89", "60"), ("VR.enable", "false", "true"), ("VR.openxr_eyeGaze", null, "true"))));
            // The pilot sets Max FPS in DCS afterwards; DCS Control's other values stay as it set them.
            AtomicFile.WriteText(path, new LuaOptions(File.ReadAllText(path)).SetLiteral(["graphics", "maxFPS"], "120"));
            // A profile that no longer owns Max FPS stops owning it without undoing the pilot's value.
            AtomicFile.WriteText(path, new LuaOptions(File.ReadAllText(path)).SetLiteral(["VR", "openxr_eyeGaze"], "false"));
            store.Apply(Plan("b", Settings(("graphics.maxFPS", "89", "120"), ("VR.enable", "false", "true"))));
            Require(new LuaOptions(File.ReadAllText(path)).Get("VR", "openxr_eyeGaze") == "false", "Dropped by the new profile, the pilot's value stays");
            AtomicFile.WriteText(path, new LuaOptions(File.ReadAllText(path)).SetLiteral(["graphics", "maxFPS"], "144"));
            Require(store.RestoreOriginals().Complete);
            var lua = new LuaOptions(File.ReadAllText(path));
            Require(lua.Get("graphics", "maxFPS") == "144" && lua.Get("VR", "enable") == "false", "The pilot's 144 stays; the untouched setting goes back");
            Require(File.ReadAllText(store.LogPath).Contains("graphics.maxFPS changed after DCS Control set it"), "Logged");
            // Unchanged since: back to the exact original bytes, as before.
            AtomicFile.WriteText(path, Lua);
            store.Apply(Plan("c", Settings(("graphics.maxFPS", "89", "60"))));
            Require(store.RestoreOriginals().Complete && File.ReadAllText(path) == Lua);
        });
        // Audit 2026-12-26 F-A1: only a complete apply recorded the values it set, so after a stopped one its own value counted
        // as the pilot's, stayed in options.lua, and nothing was left recorded.
        Test("Back to stock DCS after an apply that stopped half way puts the original options.lua settings back", () =>
        {
            var config = Path.Combine(root, "originals/lua-half/Config"); var state = Path.Combine(root, "originals/lua-half/state");
            var path = Make("originals/lua-half/Config/options.lua", Lua); var second = Path.Combine(config, "second.txt");
            FileMutation Fps(string value) => new(path, Hashing.FileSha256(path), Encoding.UTF8.GetBytes(new LuaOptions(File.ReadAllText(path)).SetLiteral(["graphics", "maxFPS"], value)), "options",
                [new("graphics.maxFPS", "89", value)], Root: config);
            string? Now() => new LuaOptions(File.ReadAllText(path)).Get("graphics", "maxFPS");
            void Stopped(OriginalsStore store, string value)
            {
                Throws<IOException>(() => store.Apply(Plan("stopped", Fps(value), Write(second, "never written", config)), i => { if (i == 1) throw new IOException("the disk is full"); }));
                Require(Now() == value && !File.Exists(second), "options.lua was written, the file after it was not");
            }
            foreach (var before in new[] { "72", null })
            {
                AtomicFile.WriteText(path, Lua);
                var store = new OriginalsStore(state);
                if (before is not null) store.Apply(Plan("a", Fps(before)));
                Stopped(store, "90");
                Require(store.RestoreOriginals().Complete && Now() == "89" && store.Status().Count == 0, $"after {before ?? "no apply"}: 89 comes back, maxFPS is {Now()}");
                // What the pilot sets after the stop is still the pilot's.
                AtomicFile.WriteText(path, Lua);
                if (before is not null) store.Apply(Plan("a", Fps(before)));
                Stopped(store, "90");
                AtomicFile.WriteText(path, new LuaOptions(File.ReadAllText(path)).SetLiteral(["graphics", "maxFPS"], "144"));
                Require(store.RestoreOriginals().Complete && Now() == "144", $"after {before ?? "no apply"}: the pilot's 144 stays, maxFPS is {Now()}");
            }
        });
        Test("Originals: Back to stock DCS counts restored files apart from files left as changed and files in a folder that is gone", () =>
        {
            // Review 10: "Restored 2 original files; 1 left as you changed it; 1 in a folder that no longer exists".
            var bin = Path.Combine(root, "originals/summary/bin"); var gone = Path.GetFullPath(Path.Combine(root, "originals/summary/other-drive"));
            var cfg = Make("originals/summary/bin/a.cfg", "original a"); var dxgi = Make("originals/summary/bin/dxgi.dll", "ReShade 6.0");
            var created = Path.Combine(bin, "created.json"); var lost = Make("originals/summary/other-drive/Config/lost.cfg", "original lost");
            var store = new OriginalsStore(Path.Combine(root, "originals/summary/state"));
            store.Apply(Plan("mixed", Write(cfg, "installed a", bin), Write(dxgi, "cheeky loader", bin), Write(created, "{}", bin), Write(lost, "installed lost", gone)));
            AtomicFile.WriteText(dxgi, "ReShade 6.2"); // replaced after DCS Control installed it
            Directory.Delete(gone, true);              // the folder of one file is gone (another drive, a removed install)
            var result = store.RestoreOriginals();
            Require(result.Complete && File.ReadAllText(cfg) == "original a" && !File.Exists(created) && File.ReadAllText(dxgi) == "ReShade 6.2" && !Directory.Exists(gone), "Restored, removed, left as changed, not rebuilt");
            var last = store.Status().LastAction;
            // The pilot's file in the missing folder had a backup: it stays recorded with it, and the result names the folder.
            Require(last == "Restored 2 original files; 1 left as you changed it; 1 kept for a folder that is missing" && result.LeftInPlace == last, last ?? "no last action");
            Require(result.Conflicts.Single().StartsWith("Not put back: 1 file it replaced in " + gone + ". This folder is missing.") && store.Status() is { Count: 1, State: "clean" } status
                && status.Files[0].Detail == "its folder is missing; the original is kept" && Directory.EnumerateFiles(store.Directory, "*.original").Count() == 1, string.Join("; ", result.Conflicts));
            Require(OriginalsStore.RestoreSummary(12, 2, 1, 0) == "Restored 12 original files; 2 left as you changed them; 1 in a folder that no longer exists"
                && OriginalsStore.RestoreSummary(3, 0, 0, 2) == "Restored 3 original files; 2 could not be restored" && OriginalsStore.RestoreSummary(0, 0, 0, 0) == "Restored 0 original files", "Zero parts left out");
        });
        Test("Originals: a renamed Saved Games variant and DCS install are followed, Back to stock DCS puts the originals back there", () =>
        {
            // ED's advice after the branch merge: Saved Games\DCS.openbeta becomes DCS. The install folder is renamed too.
            var top = Path.Combine(root, "originals/renamed-Jürgen");
            var config = Path.Combine(top, "Saved Games/DCS.openbeta/Config"); var path = Make("originals/renamed-Jürgen/Saved Games/DCS.openbeta/Config/options.lua", Lua);
            var bin = Path.Combine(top, "DCS World OpenBeta/bin"); var dxgi = Make("originals/renamed-Jürgen/DCS World OpenBeta/bin/dxgi.dll", "MZ ReShade 6.0");
            var created = Path.Combine(bin, "CheekyFoveatedDLSS/created.json");
            var store = new OriginalsStore(Path.Combine(top, "state"));
            var changes = new[] { new LuaValueChange("graphics.maxFPS", "89", "60"), new LuaValueChange("VR.enable", "false", "true"), new LuaValueChange("VR.openxr_eyeGaze", null, "true") };
            store.Apply(Plan("a", new FileMutation(path, Hashing.FileSha256(path), Encoding.UTF8.GetBytes(Lua), "options", changes, Root: config), Write(dxgi, "MZ cheeky loader", bin), Write(created, "{}", bin)));
            Directory.Move(Path.Combine(top, "Saved Games/DCS.openbeta"), Path.Combine(top, "Saved Games/DCS"));
            Directory.Move(Path.Combine(top, "DCS World OpenBeta"), Path.Combine(top, "DCS World"));
            var moved = Path.GetFullPath(Path.Combine(top, "Saved Games/DCS/Config/options.lua")); var movedDxgi = Path.Combine(top, "DCS World/bin/dxgi.dll");
            // DCS rewrote Max FPS meanwhile: that one is the pilot's, the others still hold what DCS Control set.
            AtomicFile.WriteText(moved, new LuaOptions(File.ReadAllText(moved)).SetLiteral(["graphics", "maxFPS"], "120"));
            var result = store.RestoreOriginals();
            var lua = new LuaOptions(File.ReadAllText(moved));
            Require(result.Complete && result.Conflicts.Count == 0 && result.LeftInPlace is null, string.Join("; ", result.Conflicts));
            Require(lua.Get("VR", "enable") == "false" && lua.Get("VR", "openxr_eyeGaze") is null && lua.Get("graphics", "maxFPS") == "120", "The owned settings are back in the renamed folder; the pilot's later value stays");
            Require(File.ReadAllText(movedDxgi) == "MZ ReShade 6.0" && !File.Exists(Path.Combine(top, "DCS World/bin/CheekyFoveatedDLSS/created.json")) && !Directory.Exists(config) && !Directory.Exists(bin), "The other program's file is back, DCS Control's file is gone, nothing rebuilt in the old place");
            Require(store.Status() is { Count: 0, State: "clean" } && !Directory.EnumerateFiles(store.Directory, "*.original").Any() && File.ReadAllText(store.LogPath).Contains("was found again as " + moved), "Nothing left recorded");
        });
        Test("Originals: a Launch after the Saved Games folder was renamed never records DCS Control's own values as originals", () =>
        {
            var top = Path.Combine(root, "originals/renamed-launch-Łukasz");
            var config = Path.Combine(top, "Saved Games/DCS.openbeta/Config"); var path = Make("originals/renamed-launch-Łukasz/Saved Games/DCS.openbeta/Config/options.lua", Lua);
            var store = new OriginalsStore(Path.Combine(top, "state"));
            FileMutation Settings(string file, params (string Key, string? Before, string After)[] values) =>
                new(file, Hashing.FileSha256(file), File.ReadAllBytes(file), "options", values.Select(c => new LuaValueChange(c.Key, c.Before, c.After)).ToArray(), Root: Path.GetDirectoryName(file));
            store.Apply(Plan("a", Settings(path, ("graphics.maxFPS", "89", "60"), ("VR.enable", "false", "true"))));
            Directory.Move(Path.Combine(top, "Saved Games/DCS.openbeta"), Path.Combine(top, "Saved Games/DCS"));
            var moved = Path.GetFullPath(Path.Combine(top, "Saved Games/DCS/Config/options.lua"));
            // What the planner asks before a Launch: the recorded originals, now for the new place.
            var owned = store.OwnedSettings(moved);
            Require(owned is { Count: 2 } && owned["graphics.maxFPS"] == "89" && owned["VR.enable"] == "false", "The originals follow the folder");
            // The worst case: a plan made from the file as it is now, with DCS Control's own values as the values "before".
            store.Apply(Plan("b", Settings(moved, ("graphics.maxFPS", "60", "72"), ("VR.enable", "true", "true"))));
            Require(store.Status() is { Count: 1 } one && one.Files[0].Path == moved, "One entry, at the new place");
            Require(store.RestoreOriginals().Complete && File.ReadAllText(moved) == Lua && store.Status().Count == 0, "Back to stock DCS puts the pilot's values back, exactly");
            // Without the planner's question (an older caller): Apply itself follows the folder, by the values it is about to set.
            store.Apply(Plan("c", Settings(moved, ("graphics.maxFPS", "89", "60"), ("VR.enable", "false", "true"))));
            Directory.Move(Path.Combine(top, "Saved Games/DCS"), Path.Combine(top, "Saved Games/DCS.release"));
            var again = Path.Combine(top, "Saved Games/DCS.release/Config/options.lua");
            store.Apply(Plan("d", Settings(again, ("graphics.maxFPS", "60", "60"), ("VR.enable", "true", "true"))));
            Require(store.RestoreOriginals().Complete && File.ReadAllText(again) == Lua && store.Status().Count == 0, "Followed inside Apply too");
        });
        Test("Originals: a folder moved where it cannot be found keeps its originals recorded, says which folder is missing, and is put back once shown", () =>
        {
            var top = Path.Combine(root, "originals/moved-away-Zoë");
            var config = Path.GetFullPath(Path.Combine(top, "Saved Games/DCS.openbeta/Config")); var path = Make("originals/moved-away-Zoë/Saved Games/DCS.openbeta/Config/options.lua", Lua);
            var other = Make("originals/moved-away-Zoë/bin/a.cfg", "original a"); var bin = Path.GetDirectoryName(other)!;
            var store = new OriginalsStore(Path.Combine(top, "state"));
            var changes = new[] { new LuaValueChange("graphics.maxFPS", "89", "60"), new LuaValueChange("VR.enable", "false", "true") };
            store.Apply(Plan("a", new FileMutation(path, Hashing.FileSha256(path), Encoding.UTF8.GetBytes(Lua), "options", changes, Root: config), Write(other, "installed a", bin)));
            // Saved Games moved with Properties > Location: another drive in real life, another parent folder here.
            Directory.CreateDirectory(Path.Combine(top, "D-drive/Giochi salvati"));
            Directory.Move(Path.Combine(top, "Saved Games/DCS.openbeta"), Path.Combine(top, "D-drive/Giochi salvati/DCS"));
            var movedConfig = Path.Combine(top, "D-drive/Giochi salvati/DCS/Config"); var moved = Path.Combine(movedConfig, "options.lua");
            var result = store.RestoreOriginals();
            Require(result.Complete && File.ReadAllText(other) == "original a" && new LuaOptions(File.ReadAllText(moved)).Get("graphics", "maxFPS") == "60", "The rest is back; the moved file is not touched");
            Require(result.Conflicts.Single() == $"Not put back: the DCS settings DCS Control changed in {config}. This folder is missing. If you renamed or moved it, select the new DCS folder in DCS Control and press Back to stock DCS again. The originals stay saved in {store.Directory}.", string.Join("; ", result.Conflicts));
            Require(result.LeftInPlace == "Restored 1 original file; 1 kept for a folder that is missing", result.LeftInPlace ?? "none");
            // What the uninstaller looks at before it deletes the settings: the backup is still there, so the folder stays.
            Require(store.Status() is { Count: 1, State: "clean" } && Directory.EnumerateFiles(store.Directory, "*.original").Count() == 1, "The entry and its backup stay");
            // A Launch on something else meanwhile keeps the entry, and what was installed there stays known.
            store.Apply(Plan("b", Write(other, "installed a again", bin)));
            Require(store.Status().Count == 2 && !Directory.Exists(config), "Still recorded, nothing rebuilt");
            // The pilot shows DCS Control the folder in use now: the same Back to stock DCS finds the file by the values it set.
            var shown = store.RestoreOriginals([movedConfig]);
            Require(shown.Complete && shown.Conflicts.Count == 0 && File.ReadAllText(moved) == Lua && File.ReadAllText(other) == "original a", string.Join("; ", shown.Conflicts));
            Require(store.Status().Count == 0 && !Directory.EnumerateFiles(store.Directory, "*.original").Any(), "Nothing left");
            // A fresh options.lua there (none of DCS Control's values in it) is not taken for the recorded one.
            var fresh = new OriginalsStore(Path.Combine(top, "state-fresh")); AtomicFile.WriteText(moved, Lua);
            fresh.Apply(Plan("a", new FileMutation(moved, Hashing.FileSha256(moved), Encoding.UTF8.GetBytes(Lua), "options", changes, Root: movedConfig)));
            Directory.Move(Path.Combine(top, "D-drive/Giochi salvati/DCS"), Path.Combine(top, "D-drive/Giochi salvati/DCS.old"));
            Directory.CreateDirectory(Path.Combine(top, "D-drive/Giochi salvati/DCS.new/Config")); var pilots = Path.Combine(top, "D-drive/Giochi salvati/DCS.new/Config/options.lua");
            AtomicFile.WriteText(Path.Combine(top, "D-drive/Giochi salvati/DCS.old/Config/options.lua"), Lua); AtomicFile.WriteText(pilots, Lua);
            Require(fresh.RestoreOriginals().Conflicts.Single().StartsWith("Not put back: ") && File.ReadAllText(pilots) == Lua && fresh.Status().Count == 1, "No proof, nothing moves");
            // Review 2026-12-13: the pilot's own options.lua with the same frame limit by chance (and VR off) is no proof either.
            AtomicFile.WriteText(pilots, Lua.Replace("maxFPS=89", "maxFPS=60"));
            var chance = File.ReadAllText(pilots);
            Require(new LuaOptions(chance).Get("graphics", "maxFPS") == "60" && fresh.RestoreOriginals().Conflicts.Single().StartsWith("Not put back: ") && File.ReadAllText(pilots) == chance,
                "a matching frame limit alone moves nothing");
        });
        Test("Originals: Back to stock DCS says when options.lua could not be read and the whole first file was put back", () =>
        {
            var config = Path.Combine(root, "originals/unreadable-lua/Config"); var path = Make("originals/unreadable-lua/Config/options.lua", Lua);
            var store = new OriginalsStore(Path.Combine(root, "originals/unreadable-lua/state"));
            store.Apply(Plan("a", new FileMutation(path, Hashing.FileSha256(path), Encoding.UTF8.GetBytes(Lua), "options", [new LuaValueChange("graphics.maxFPS", "89", "60")], Root: config)));
            // Edited by hand into something the strict reader refuses (an expression), with a setting changed since.
            var edited = File.ReadAllText(path).Replace("Upscaling = \"DLSS\"", "Upscaling = \"DLAA\", aspect = 16 / 9");
            AtomicFile.WriteText(path, edited);
            var result = store.RestoreOriginals();
            Require(result.Complete && File.ReadAllText(path) == Lua, "The first file is back");
            var line = result.Conflicts.Single(); var kept = Directory.EnumerateFiles(store.Directory, "*.replaced").Single();
            Require(line == $"options.lua could not be read, so the whole file from before DCS Control's first change was put back. Settings you changed in DCS since then are not in it; the file as it was is saved as {kept}." && File.ReadAllText(kept) == edited, line);
            // A file that reads keeps the usual result: nothing to say.
            store.Apply(Plan("b", new FileMutation(path, Hashing.FileSha256(path), Encoding.UTF8.GetBytes(Lua), "options", [new LuaValueChange("graphics.maxFPS", "89", "60")], Root: config)));
            Require(store.RestoreOriginals() is { Complete: true, Conflicts.Count: 0 } && File.ReadAllText(path) == Lua);
        });
        Test("Originals: Back to stock DCS removes the temporary files of interrupted writes, and only those", () =>
        {
            var bin = Path.Combine(root, "originals/interrupted/bin"); var cfg = Make("originals/interrupted/bin/a.cfg", "original a");
            var runtime = Path.Combine(bin, "CheekyFoveatedDLSS/nvngx_dlssnr.dll");
            var store = new OriginalsStore(Path.Combine(root, "originals/interrupted/state"));
            store.Apply(Plan("a", Write(cfg, "installed a", bin), Write(runtime, "MZ runtime", bin)));
            // A power loss while the runtime was copied: AtomicFile's temporary file stays beside it.
            string Temp(string folder, string id, int ageSeconds) { var file = Make(Path.GetRelativePath(root, Path.Combine(folder, ".dcs-vr-" + id + ".tmp")), "partial"); File.SetLastWriteTimeUtc(file, DateTime.UtcNow.AddSeconds(-ageSeconds)); return file; }
            var partial = Temp(Path.GetDirectoryName(runtime)!, "3f2a9c41d0b84e6f9a7715c2e08b6d54", 90); var readOnly = Temp(bin, "0a1b2c3d4e5f60718293a4b5c6d7e8f9", 7200);
            File.SetAttributes(readOnly, FileAttributes.ReadOnly);
            var current = Temp(bin, "ffeeddccbbaa99887766554433221100", 0); var notOurs = Temp(bin, "report", 30); var pilots = Make("originals/interrupted/bin/.dcs-vr-notes.tmp.txt", "mine");
            Require(store.RestoreOriginals().Complete && File.ReadAllText(cfg) == "original a");
            Require(!File.Exists(partial) && !File.Exists(readOnly) && !Directory.Exists(Path.GetDirectoryName(runtime)), "The interrupted writes are gone, and the folder DCS Control created with them");
            Require(File.Exists(current) && File.Exists(notOurs) && File.Exists(pilots), "A write still going on and files with other names stay");
        });
        Test("Originals: another program's file updated after DCS Control replaced it is backed up again and never downgraded", () =>
        {
            var bin = Path.Combine(root, "originals/foreign-update/bin"); var dxgi = Make("originals/foreign-update/bin/dxgi.dll", "ReShade 6.0");
            var store = new OriginalsStore(Path.Combine(root, "originals/foreign-update/state"));
            store.Apply(Plan("cheeky", Write(dxgi, "cheeky loader", bin)));
            // ReShade's updater puts its newer dxgi.dll back over DCS Control's loader.
            AtomicFile.WriteText(dxgi, "ReShade 6.1");
            var again = store.Apply(Plan("cheeky", Write(dxgi, "cheeky loader", bin)));
            Require(File.ReadAllText(dxgi) == "cheeky loader" && again.ReplacedForeign.SequenceEqual([dxgi]), "The newer file is backed up before it is replaced, and reported");
            Require(store.RestoreOriginals() is { Complete: true, LeftInPlace: null } && File.ReadAllText(dxgi) == "ReShade 6.1", "Back to stock DCS brings back the newer file, not the older original");
            Require(store.Status().LastAction == "Restored 1 original file", store.Status().LastAction ?? "no last action");
            // Updated again after the last apply, then Back to stock DCS: the newer file stays; nothing older is written over it.
            AtomicFile.WriteText(dxgi, "ReShade 6.0");
            store.Apply(Plan("cheeky", Write(dxgi, "cheeky loader", bin)));
            AtomicFile.WriteText(dxgi, "ReShade 6.2");
            var leftNewer = store.RestoreOriginals();
            Require(leftNewer.Complete && File.ReadAllText(dxgi) == "ReShade 6.2", "A newer file found at restore is left as it is");
            // Review 10: a file left in place is not counted as restored.
            Require(store.Status().LastAction == "Restored 0 original files; 1 left as you changed it" && leftNewer.LeftInPlace == store.Status().LastAction, store.Status().LastAction ?? "no last action");
            Require(store.Status() is { Count: 0, State: "clean" }, "Nothing left to restore");
            // Another DCS Control copy (a dev build, another state folder) writes its own Cheeky loader there: never the pilot's.
            store.Apply(Plan("cheeky", Write(dxgi, "cheeky loader", bin)));
            var backups = Directory.GetFiles(store.Directory, "*.original").Length;
            AtomicFile.WriteText(dxgi, "another copy's CheekyFoveatedDLSS loader");
            Require(store.Apply(Plan("cheeky", Write(dxgi, "cheeky loader", bin))).ReplacedForeign.Count == 0, "A Cheeky loader is not taken as a newer original");
            Require(store.RestoreOriginals().Complete && File.ReadAllText(dxgi) == "ReShade 6.2", "Back to stock DCS still brings back the pilot's file");
            // A newer file taking over leaves no orphaned backup of the older one.
            store.Apply(Plan("cheeky", Write(dxgi, "cheeky loader", bin))); AtomicFile.WriteText(dxgi, "ReShade 6.3");
            store.Apply(Plan("cheeky", Write(dxgi, "cheeky loader", bin)));
            Require(Directory.GetFiles(store.Directory, "*.original").Length == backups, "The superseded backup is deleted");
            Require(store.RestoreOriginals().Complete && File.ReadAllText(dxgi) == "ReShade 6.3");
        });
        Test("Originals: a backup that went missing (an antivirus quarantine) never has its name reused for the next backup", () =>
        {
            var bin = Path.Combine(root, "originals/quarantined/bin"); var dxgi = Make("originals/quarantined/bin/dxgi.dll", "ReShade 6.0");
            var store = new OriginalsStore(Path.Combine(root, "originals/quarantined/state"));
            store.Apply(Plan("cheeky", Write(dxgi, "cheeky loader", bin)));
            // The only (so the highest-numbered) backup disappears, then ReShade's updater puts its newer dxgi.dll back.
            var lost = Directory.GetFiles(store.Directory, "*.original").Single(); File.Delete(lost);
            AtomicFile.WriteText(dxgi, "ReShade 6.1");
            store.Apply(Plan("cheeky", Write(dxgi, "cheeky loader", bin)));
            // Before: the new backup took the lost one's name, and deleting the superseded entry's backup deleted it.
            Require(Directory.GetFiles(store.Directory, "*.original") is [var kept] && kept != lost && File.ReadAllText(kept) == "ReShade 6.1", "The newer file's backup is kept under a new name");
            Require(store.RestoreOriginals().Complete && File.ReadAllText(dxgi) == "ReShade 6.1", "Back to stock DCS brings back the newer file");
        });
        Test("Originals: another program's library the pilot installs where DCS Control's file was (an empty path before) is backed up, and a newer one survives a profile without it", () =>
        {
            var bin = Path.GetFullPath(Path.Combine(root, "originals/pilot-install/bin")); System.IO.Directory.CreateDirectory(bin); var dxgi = Path.Combine(bin, "dxgi.dll"); var other = Path.Combine(bin, "other.dll");
            var store = new OriginalsStore(Path.Combine(root, "originals/pilot-install/state"));
            store.Apply(Plan("cheeky", Write(dxgi, "cheeky loader", bin)));
            // ReShade installed while the profile is applied: the next apply backs it up before writing the loader again.
            AtomicFile.WriteText(dxgi, "MZ ReShade 6.0");
            Require(store.Apply(Plan("cheeky", Write(dxgi, "cheeky loader", bin))).ReplacedForeign.SequenceEqual([dxgi]), "Backed up and reported");
            Require(store.RestoreOriginals().Complete && File.ReadAllText(dxgi) == "MZ ReShade 6.0", "Back to stock DCS brings it back");
            // ReShade updated after DCS Control replaced it, then a profile without the loader: the newer file stays.
            store.Apply(Plan("cheeky", Write(dxgi, "cheeky loader", bin)));
            AtomicFile.WriteText(dxgi, "MZ ReShade 6.1");
            store.Apply(Plan("plain", Write(other, "other", bin)));
            Require(File.ReadAllText(dxgi) == "MZ ReShade 6.1", "The older original is not written over the newer file");
            Require(store.RestoreOriginals().Complete && File.ReadAllText(dxgi) == "MZ ReShade 6.1" && !File.Exists(other));
            // A library the pilot installed over DCS Control's on a path that was empty, then a profile without the loader:
            // the pilot's file stays (it was never backed up, so putting the path back would delete it).
            File.Delete(dxgi); store.Apply(Plan("cheeky", Write(dxgi, "cheeky loader", bin)));
            AtomicFile.WriteText(dxgi, "MZ OpenKneeboard");
            store.Apply(Plan("plain", Write(other, "other", bin)));
            Require(File.ReadAllText(dxgi) == "MZ OpenKneeboard", "Kept across a profile switch");
            Require(store.RestoreOriginals().Complete && File.ReadAllText(dxgi) == "MZ OpenKneeboard", "and by Back to stock DCS");
        });
        Test("Originals: bytes of DCS Control's own components already there count as absent", () =>
        {
            var bin = Path.Combine(root, "originals/leftover/bin"); var managed = Path.Combine(root, "originals/leftover/managed");
            var loader = Make("originals/leftover/bin/dxgi.dll", "focus loader"); var host = Make("originals/leftover/bin/Cheeky/Host.dll", "cheeky host");
            var profile = Make("originals/leftover/managed/profiles/p/profile.json", "an older profile");
            var store = new OriginalsStore(Path.Combine(root, "originals/leftover/state"), ownHashes: () => new HashSet<string> { Hashing.BytesSha256(Encoding.UTF8.GetBytes("cheeky host")) });
            var applied = store.Apply(Plan("p",
                new(loader, Hashing.FileSha256(loader), Encoding.UTF8.GetBytes("upstream loader"), "loader", Root: bin, OwnHashes: [Hashing.BytesSha256(Encoding.UTF8.GetBytes("focus loader"))]),
                Write(host, "cheeky host v2", bin), new(profile, Hashing.FileSha256(profile), Encoding.UTF8.GetBytes("{}"), "profile", Root: managed, OwnedLocation: true)));
            Require(applied.ReplacedForeign.Count == 0 && store.Status().Files.All(f => f.Action == "remove" && !f.Foreign), "Leftovers of ours are not another program's files");
            Require(store.RestoreOriginals().Complete && !File.Exists(loader) && !File.Exists(host) && !File.Exists(profile) && !Directory.Exists(Path.Combine(bin, "Cheeky")) && Directory.Exists(bin), "Removed with their empty folder, never the root");
        });
        Test("Originals: options.lua keeps every user edit; only owned settings go back, and an unreadable file gets the whole original", () =>
        {
            var config = Path.Combine(root, "originals/lua/Config"); var path = Make("originals/lua/Config/options.lua", Lua);
            var store = new OriginalsStore(Path.Combine(root, "originals/lua/state"));
            FileMutation Settings(params (string Key, string? Before, string After)[] changes)
            {
                var text = File.ReadAllText(path); foreach (var c in changes) text = new LuaOptions(text).SetLiteral(c.Key.Split('.'), c.After);
                return new(path, Hashing.FileSha256(path), Encoding.UTF8.GetBytes(text), "options", changes.Select(c => new LuaValueChange(c.Key, c.Before, c.After)).ToArray(), Root: config);
            }
            store.Apply(Plan("a", Settings(("VR.enable", "false", "true"), ("VR.openxr_eyeGaze", null, "true"))));
            var lua = new LuaOptions(File.ReadAllText(path)); Require(lua.Get("VR", "enable") == "true" && lua.Get("VR", "openxr_eyeGaze") == "true");
            // The user (or DCS) changes other settings and even an owned one.
            AtomicFile.WriteText(path, File.ReadAllText(path).Replace("maxFPS=89", "maxFPS=120").Replace("\"DLSS\"", "'DLSS'"));
            AtomicFile.WriteText(path, new LuaOptions(File.ReadAllText(path)).SetLiteral(["VR", "enable"], "false"));
            // A second profile owns graphics.maxFPS too; its original is the user's 120, eyeGaze is no longer used and goes back.
            store.Apply(Plan("b", Settings(("VR.enable", "false", "true"), ("graphics.maxFPS", "120", "45"))));
            lua = new LuaOptions(File.ReadAllText(path));
            Require(lua.Get("VR", "enable") == "true" && lua.Get("graphics", "maxFPS") == "45" && lua.Get("VR", "openxr_eyeGaze") is null, "Settings the new profile no longer uses went back");
            Require(store.Status().Files.Single() is { Action: "settings" } item && item.Detail!.Contains("graphics.maxFPS") && !item.Detail.Contains("openxr_eyeGaze"));
            AtomicFile.WriteText(path, File.ReadAllText(path).Replace("-- preserve comment", "-- DCS was here"));
            Require(store.RestoreOriginals().Complete);
            lua = new LuaOptions(File.ReadAllText(path));
            Require(lua.Get("VR", "enable") == "false" && lua.Get("graphics", "maxFPS") == "120" && lua.Get("VR", "openxr_eyeGaze") is null && lua.Get("graphics", "Upscaling") == "'DLSS'" && File.ReadAllText(path).Contains("-- DCS was here"), "Owned settings back, the rest kept");
            // A file that can no longer be parsed (never executed) gets the whole original back.
            store.Apply(Plan("c", Settings(("VR.enable", "false", "true"))));
            AtomicFile.WriteText(path, "options={}\nos.execute('never')");
            Require(store.RestoreOriginals().Complete && new LuaOptions(File.ReadAllText(path)).Get("VR", "enable") == "false");
        });
        Test("Originals: an interrupted apply keeps every original; the next apply or Back to stock DCS finishes it", () =>
        {
            var a = Make("originals/interrupted/a.cfg", "A"); var b = Path.Combine(root, "originals/interrupted/b.cfg");
            var store = new OriginalsStore(Path.Combine(root, "originals/interrupted/state"));
            try { store.Apply(Plan("p", Write(a, "a1"), Write(b, "b1")), i => { if (i == 1) throw new IOException("Injected failure"); }); throw new Exception("No failure"); }
            catch (IOException e) { Require(e.Message.Contains("Back to stock DCS") && e.Message.Contains("Injected failure"), e.Message); }
            Require(File.ReadAllText(a) == "a1" && !File.Exists(b) && store.Status() is { Count: 2, State: "applying", Current: null }, "Both originals recorded before anything was written");
            Require(store.Apply(Plan("p", Write(a, "a2"), Write(b, "b2"))).Current.Status == "applied" && File.ReadAllText(b) == "b2", "Launching again completes it");
            Require(store.RestoreOriginals().Complete && File.ReadAllText(a) == "A" && !File.Exists(b));
        });
        Test("Originals: a damaged backup is reported and kept listed; every other path is restored", () =>
        {
            var a = Make("originals/damaged/a.cfg", "A"); var b = Make("originals/damaged/b.cfg", "B");
            var store = new OriginalsStore(Path.Combine(root, "originals/damaged/state"));
            store.Apply(Plan("p", Write(a, "a1"), Write(b, "b1")));
            File.WriteAllText(Directory.GetFiles(store.Directory, "*.original").Order().First(), "corrupt");
            var result = store.RestoreOriginals();
            Require(!result.Complete && result.Conflicts.Single().StartsWith(a) && File.ReadAllText(a) == "a1" && File.ReadAllText(b) == "B", "Damaged backup never written");
            Require(store.Status() is { Count: 1, State: "restoring" } && store.Apply(Plan("p", Write(a, "a2"))).Current is not null, "Still listed, and never blocks the next apply");
        });
        Test("Originals: a path a new profile drops, with a damaged backup, stays listed and does not block the apply", () =>
        {
            var a = Make("originals/stale-damaged/a.cfg", "A"); var b = Make("originals/stale-damaged/b.cfg", "B");
            var store = new OriginalsStore(Path.Combine(root, "originals/stale-damaged/state"));
            store.Apply(Plan("p", Write(a, "a1"), Write(b, "b1")));
            File.WriteAllText(Directory.GetFiles(store.Directory, "*.original").Order().First(), "corrupt");
            Require(store.Apply(Plan("q", Write(b, "b2"))).Current.Status == "applied" && File.ReadAllText(a) == "a1" && store.Status().Count == 2, "Applied; the damaged path is kept for Back to stock DCS");
            var result = store.RestoreOriginals();
            Require(!result.Complete && result.Conflicts.Single().StartsWith(a) && File.ReadAllText(b) == "B");
        });
        Test("Originals: options.lua settings a new profile drops keep their originals when the write fails", () =>
        {
            var config = Path.Combine(root, "originals/lua-fail/Config"); var path = Make("originals/lua-fail/Config/options.lua", Lua);
            var store = new OriginalsStore(Path.Combine(root, "originals/lua-fail/state"));
            FileMutation Settings(params (string Key, string? Before, string After)[] changes)
            {
                var text = File.ReadAllText(path); foreach (var c in changes) text = new LuaOptions(text).SetLiteral(c.Key.Split('.'), c.After);
                return new(path, Hashing.FileSha256(path), Encoding.UTF8.GetBytes(text), "options", changes.Select(c => new LuaValueChange(c.Key, c.Before, c.After)).ToArray(), Root: config);
            }
            store.Apply(Plan("a", Settings(("VR.enable", "false", "true"), ("VR.openxr_eyeGaze", null, "true"))));
            Throws<IOException>(() => store.Apply(Plan("b", Settings(("VR.enable", "false", "true"))), _ => throw new IOException("Injected failure")));
            Require(store.Status().Files.Single().Detail!.Contains("openxr_eyeGaze"), "The dropped setting's original is still recorded");
            Require(store.RestoreOriginals().Complete && new LuaOptions(File.ReadAllText(path)) is var lua && lua.Get("VR", "openxr_eyeGaze") is null && lua.Get("VR", "enable") == "false", "Back to stock DCS still puts it back");
        });
        Test("Originals: an in-place update records the new bytes and Back to stock DCS still brings the original back", () =>
        {
            var settings = Make("originals/update/settings.cfg", "original"); var lua = Make("originals/update/options.lua", "options={VR={enable=false}}");
            var store = new OriginalsStore(Path.Combine(root, "originals/update/state"));
            Throws<InvalidOperationException>(() => store.UpdateInstalled([(settings, [1])])); // nothing applied
            store.Apply(Plan("p", Write(settings, "v1"), new(lua, Hashing.FileSha256(lua), Encoding.UTF8.GetBytes("options={VR={enable=true}}"), "lua", [new("VR.enable", "false", "true")])));
            AtomicFile.WriteText(settings, "edited");
            store.UpdateInstalled([(settings, Encoding.UTF8.GetBytes("v2"))]);
            Require(File.ReadAllText(settings) == "v2" && store.ReadCurrent()!.Entries.Single(e => e.Path == settings).InstalledSha256 == Hashing.FileSha256(settings), "Overwritten and recorded");
            Throws<InvalidOperationException>(() => store.UpdateInstalled([(lua, [9])]));
            Throws<InvalidOperationException>(() => store.UpdateInstalled([(Path.Combine(root, "originals/update/other"), [9])]));
            Throws<InvalidDataException>(() => store.UpdateInstalled([(settings, [9]), (settings, [8])]));
            Require(store.RestoreOriginals().Complete && File.ReadAllText(settings) == "original" && new LuaOptions(File.ReadAllText(lua)).Get("VR", "enable") == "false");
        });
        // This PC on 2026-10-05: an app started inside another app's sandbox kept its journals in a private copy of
        // %LOCALAPPDATA% (Packages\<package>\LocalCache\Local\DcsControl). Its profile (journal A, applied) owned the DCS files;
        // the normally started app could not see A, so its own apply (journal B) found A's files: Cheeky's host, runtime and INI
        // and the managed files were gone (removed in between, recorded nowhere), dxgi.dll, dxgi2.dll and nvngx_dlssnr.dll were
        // A's bytes and were "backed up" as originals, and options.lua already held A's settings. Both journals say "applied".
        Test("Conversion: two applied journals (this PC's state) give the true originals; Back to stock DCS and a new apply work", () =>
        {
            var dir = Path.Combine(root, "convert-two-applied"); var bin = Path.Combine(dir, "DCSWorld/bin"); var config = Path.Combine(dir, "Saved Games/DCS/Config");
            var managed = Path.Combine(dir, "state/managed"); var profileDir = Path.Combine(managed, "profiles/pimax-qv-dlss5-fg-boost");
            Directory.CreateDirectory(bin); Directory.CreateDirectory(managed);
            var original = "options = {\n\t[\"graphics\"] = {\n\t\t[\"sync\"] = false,\n\t\t[\"maxFPS\"] = 90,\n\t},\n\t[\"miscellaneous\"] = {\n\t\t[\"launcher\"] = true,\n\t},\n\t[\"VR\"] = {\n\t\t[\"enable\"] = true,\n\t},\n}\n";
            var options = Make("convert-two-applied/Saved Games/DCS/Config/options.lua", original);
            var dxgi = Path.Combine(bin, "dxgi.dll"); var dxgi2 = Path.Combine(bin, "dxgi2.dll"); var cheekyDir = Path.Combine(bin, "CheekyFoveatedDLSS");
            var host = Path.Combine(cheekyDir, "CheekyFoveatedDLSSHost.dll"); var runtimeDll = Path.Combine(cheekyDir, "CheekyFoveatedDLSSRuntime.dll");
            var ini = Path.Combine(cheekyDir, "CheekyFoveatedDLSS.ini"); var nvngx = Path.Combine(cheekyDir, "nvngx_dlssnr.dll");
            var layer = Path.Combine(profileDir, "cheeky/CheekyOpenXRLayer.dll"); var profileJson = Path.Combine(profileDir, "profile.json"); var launchJson = Path.Combine(profileDir, "launch.json");
            var loaderLog = Path.Combine(bin, "CheekyFoveatedDLSS-Loader.log"); var hostLog = Path.Combine(cheekyDir, "CheekyFoveatedDLSS-Host.log");
            var userFile = Make("convert-two-applied/DCSWorld/bin/user-mod.txt", "not ours");
            FileMutation Bin(string path, string content, IReadOnlyList<string>? logs = null) => new(path, File.Exists(path) ? Hashing.FileSha256(path) : null, Encoding.UTF8.GetBytes(content), "fixture", RuntimeLogs: logs, Root: bin);
            FileMutation Managed(string path, string content) => new(path, File.Exists(path) ? Hashing.FileSha256(path) : null, Encoding.UTF8.GetBytes(content), "fixture", Root: managed);
            FileMutation Options(params (string Key, string Before, string After)[] changes)
            {
                var text = File.ReadAllText(options); foreach (var c in changes) text = new LuaOptions(text).SetLiteral(c.Key.Split('.'), c.After);
                return new(options, Hashing.FileSha256(options), Encoding.UTF8.GetBytes(text), "options", changes.Select(c => new LuaValueChange(c.Key, c.Before, c.After)).ToArray(), Root: config);
            }
            var sandboxCopy = new TransactionStore(Path.Combine(dir, "Packages/Claude_fixture/LocalCache/Local/DcsControl/transactions"));
            var realStore = new TransactionStore(Path.Combine(dir, "state/transactions"));
            // Older history in the real store, fully restored: ignored.
            var old = realStore.Apply(Plan("pimax-qv-dlss5-fg-boost", Bin(dxgi, "loader v0"), Managed(profileJson, "{\"v\":0}")));
            Require(realStore.Restore(old.Id).Complete && !File.Exists(dxgi));
            // Journal A (17:37Z, sandboxed app): options.lua MOD (launcher true -> false), everything else NEW.
            var logs = new[] { loaderLog, hostLog };
            var a = sandboxCopy.Apply(Plan("pimax-qv-dlss5-fg-boost", Options(("miscellaneous.launcher", "true", "false")), Bin(dxgi, "focus loader", logs), Bin(dxgi2, "prefetch fix"),
                Bin(host, "host A"), Bin(runtimeDll, "runtime A"), Bin(ini, "[A]\nX=1\n"), Managed(layer, "layer A"), Bin(nvngx, "user runtime 310.8"), Managed(profileJson, "{\"v\":1}"), Managed(launchJson, "{\"v\":1}")));
            File.WriteAllText(loaderLog, "log"); File.WriteAllText(hostLog, "log");
            // In between: the Cheeky files and the managed files disappear without any journal noting it.
            foreach (var gone in new[] { host, runtimeDll, ini, layer, profileJson, launchJson }) File.Delete(gone);
            // Journal B (21:20Z, normally started app): options.lua MOD (graphics.sync false -> false), dxgi.dll, dxgi2.dll and
            // nvngx_dlssnr.dll MOD with A's bytes as "originals", Cheeky files and managed files NEW.
            var b = realStore.Apply(Plan("pimax-qv-dlss5-fg-boost", Options(("graphics.sync", "false", "false")), Bin(dxgi, "focus loader", logs), Bin(dxgi2, "prefetch fix"),
                Bin(host, "host B"), Bin(runtimeDll, "runtime B"), Bin(ini, "[B]\nX=2\n"), Managed(layer, "layer B"), Bin(nvngx, "user runtime 310.8"), Managed(profileJson, "{\"v\":2}"), Managed(launchJson, "{\"v\":2}")));
            Require(a.Status == "applied" && b.Status == "applied" && b.Entries.Count(e => e.PreviousSha256 is not null) == 4, "The fixture reproduces two applied journals with 4 MOD and 6 NEW entries in B");
            var store = new OriginalsStore(Path.Combine(dir, "state/originals"), () => [realStore.StateDirectory, sandboxCopy.StateDirectory]);
            var status = store.Status();
            Require(status.Count == 10 && status.State == "applied" && status.ProfileId == "pimax-qv-dlss5-fg-boost" && status.Current!.Id == b.Id, "Ten paths, the newest applied journal is the applied profile");
            var lua = status.Files.Single(f => f.Path == options);
            Require(lua.Action == "settings" && lua.Detail == "miscellaneous.launcher, graphics.sync", "options.lua: launcher from A (true), sync from B: " + lua.Detail);
            Require(status.Files.Where(f => f.Path != options).All(f => f.Action == "remove" && !f.Foreign), "Every other path was absent before DCS Control: " + string.Join(", ", status.Files.Where(f => f.Action != "remove").Select(f => f.Path)));
            Require(Directory.Exists(realStore.StateDirectory + ".converted") && !Directory.Exists(realStore.StateDirectory) && Directory.Exists(sandboxCopy.StateDirectory), "The old folder is kept renamed; the sandbox copy is left as it is");
            Require(File.ReadAllText(store.LogPath).Contains("2 journals were marked applied at once"), "The conversion is logged");
            // The launch contract reads the applied profile; Back to stock DCS puts back the true originals.
            Require(store.ReadCurrent()!.Entries.Count == 10);
            Require(store.RestoreOriginals().Complete, "Back to stock DCS completes");
            Require(File.ReadAllText(options) == original, "options.lua is the true original");
            Require(!File.Exists(dxgi) && !File.Exists(dxgi2) && !Directory.Exists(cheekyDir) && !File.Exists(loaderLog) && !Directory.Exists(profileDir + "/cheeky") && !File.Exists(profileJson), "DCS Control's files are gone, A's leftovers included");
            Require(File.ReadAllText(userFile) == "not ours" && Directory.Exists(bin), "Nothing else touched");
            // A new apply works on the clean state and is restorable again.
            var again = store.Apply(Plan("next", Options(("miscellaneous.launcher", "true", "false")), Bin(dxgi, "focus loader"), Managed(profileJson, "{\"v\":3}")));
            Require(again.ReplacedForeign.Count == 0 && store.Status().Count == 3 && store.RestoreOriginals().Complete && File.ReadAllText(options) == original && !File.Exists(dxgi));
        });
        Test("Conversion: unreadable or damaged journals are skipped and logged, never deleted", () =>
        {
            var dir = Path.Combine(root, "convert-damaged"); var legacy = Path.Combine(dir, "state/transactions");
            var file = Make("convert-damaged/bin/settings.cfg", "original");
            var journal = new TransactionStore(legacy).Apply(Plan("p", Write(file, "installed")));
            File.WriteAllText(Path.Combine(legacy, journal.Id, journal.Entries[0].BackupFile!), "damaged");
            var broken = Path.Combine(legacy, new string('a', 32)); Directory.CreateDirectory(broken); File.WriteAllText(Path.Combine(broken, "journal.json"), "{\"schemaVersion\":1,\"futureField\":true");
            var store = new OriginalsStore(Path.Combine(dir, "state/originals"), () => [legacy]);
            Require(store.Status() is { Count: 0, State: "applied" }, "The damaged path is left out; the profile is still known");
            var log = File.ReadAllText(store.LogPath);
            Require(log.Contains("Skipped unreadable journal") && log.Contains("backup is missing or damaged"), log);
            Require(File.Exists(Path.Combine(legacy + ".converted", new string('a', 32), "journal.json")) && File.ReadAllText(file) == "installed", "Kept for inspection; the file stays as it is");
        });
        Test("Back to stock DCS merges owned settings back and keeps later graphics edits", () =>
        {
            var path = Make("lua-merge/options.lua", Lua); var patched = LuaOptions.Patch(Lua, new Dictionary<string, object> { ["VR.enable"] = true, ["VR.openxr_eyeGaze"] = true });
            var before = new LuaOptions(Lua); var after = new LuaOptions(patched);
            var changes = new[] { "VR.enable", "VR.openxr_eyeGaze" }.Select(k => new LuaValueChange(k, before.Get(k.Split('.')), after.Get(k.Split('.'))!)).ToArray();
            var store = new OriginalsStore(Path.Combine(root, "originals/lua-merge")); store.Apply(new("lua", "Lua test", [new(path, Hashing.FileSha256(path), Encoding.UTF8.GetBytes(patched), "options", changes)], new Dictionary<string, string>(), "fixture"));
            AtomicFile.WriteText(path, File.ReadAllText(path).Replace("maxFPS=89", "maxFPS=120")); Require(store.RestoreOriginals().Complete);
            var result = new LuaOptions(File.ReadAllText(path)); Require(result.Get("VR", "enable") == "false"); Require(result.Get("VR", "openxr_eyeGaze") is null); Require(result.Get("graphics", "maxFPS") == "120"); Require(File.ReadAllText(path).Contains("preserve comment"));
        });
        Test("Back to stock DCS keeps an owned setting the pilot edited since, never refusing", () =>
        {
            var path = Make("lua-conflict/options.lua", Lua); var change = new LuaValueChange("graphics.Upscaling", "\"DLSS\"", "\"DLSS\""); var store = new OriginalsStore(Path.Combine(root, "originals/lua-conflict"));
            store.Apply(new("lua", "Lua test", [new(path, Hashing.FileSha256(path), Encoding.UTF8.GetBytes(Lua), "options", [change])], new Dictionary<string, string>(), "fixture"));
            AtomicFile.WriteText(path, Lua.Replace("\"DLSS\"", "\"FSR\"").Replace("maxFPS=89", "maxFPS=120")); Require(store.RestoreOriginals().Complete);
            // 0.7: the pilot's later value stays (before, Back to stock DCS overwrote it with the original).
            Require(new LuaOptions(File.ReadAllText(path)).Get("graphics", "Upscaling") == "\"FSR\"" && new LuaOptions(File.ReadAllText(path)).Get("graphics", "maxFPS") == "120");
        });
        Test("Back to stock DCS recognizes equivalent Lua string quoting", () =>
        {
            var path = Make("lua-quotes/options.lua", Lua); var change = new LuaValueChange("graphics.Upscaling", "\"DLSS\"", "\"DLSS\""); var store = new OriginalsStore(Path.Combine(root, "originals/lua-quotes"));
            store.Apply(new("lua", "Lua test", [new(path, Hashing.FileSha256(path), Encoding.UTF8.GetBytes(Lua), "options", [change])], new Dictionary<string, string>(), "fixture"));
            var quoted = Lua.Replace("\"DLSS\"", "'DLSS'").Replace("maxFPS=89", "maxFPS=120"); AtomicFile.WriteText(path, quoted); Require(store.RestoreOriginals().Complete); Require(File.ReadAllText(path) == quoted, "An equivalent value is left exactly as written");
        });
        Test("Back to stock DCS puts the whole original back when options.lua can no longer be read, without executing it", () =>
        {
            var path = Make("lua-execution/options.lua", Lua); var change = new LuaValueChange("VR.enable", "false", "true"); var store = new OriginalsStore(Path.Combine(root, "originals/lua-execution"));
            store.Apply(new("lua", "Lua test", [new(path, Hashing.FileSha256(path), Encoding.UTF8.GetBytes(Lua.Replace("enable=false", "enable=true")), "options", [change])], new Dictionary<string, string>(), "fixture"));
            AtomicFile.WriteText(path, "options={}\nos.execute('unsupported')"); Require(store.RestoreOriginals().Complete); Require(File.ReadAllText(path) == Lua);
            Require(File.ReadAllText(store.LogPath).Contains("could not be read"));
        });
    }
}
