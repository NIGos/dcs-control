using System.Diagnostics;
using System.Text;
using DcsVr.Core;

namespace DcsVr.Tests;

/// <summary>Installing, updating, uninstalling and going back, and the update check with its signatures.</summary>
static class InstallerTests
{
    internal static int Journals(ApplicationInstaller installer) => Directory.GetDirectories(installer.Transactions.StateDirectory).Length;
    internal static int Backups(ApplicationInstaller installer) => Directory.GetFiles(installer.Transactions.StateDirectory, "*.backup", SearchOption.AllDirectories).Length;
    internal static Exception? Failure(Task task) { try { task.Wait(); return null; } catch (AggregateException e) { return e.InnerException; } }
    internal const string ReleaseDownload = "https://github.com/NIGos/dcs-control/releases/download/";
    internal static string ReleaseList(params object[] releases) => System.Text.Json.JsonSerializer.Serialize(releases);
    internal static object GitHubRelease(string tag, bool draft = false, bool assets = true, string? body = null, string? assetRoot = null) => new
    {
        tag_name = tag, draft, prerelease = tag.Contains('-'), html_url = Updates.ReleasesPage + "/tag/" + tag, body = body ?? "Notes for " + tag, published_at = "2026-10-11T10:00:00Z",
        assets = assets ? new object[] {
            new { name = $"DcsControl-{tag.TrimStart('v')}-win-x64.zip", browser_download_url = (assetRoot ?? ReleaseDownload + tag + "/") + $"DcsControl-{tag.TrimStart('v')}-win-x64.zip", size = 900 },
            new { name = $"DcsControl-{tag.TrimStart('v')}-Setup.exe", browser_download_url = (assetRoot ?? ReleaseDownload + tag + "/") + $"DcsControl-{tag.TrimStart('v')}-Setup.exe", size = 1000 },
            new { name = $"DcsControl-{tag.TrimStart('v')}-Setup.exe.sig", browser_download_url = (assetRoot ?? ReleaseDownload + tag + "/") + $"DcsControl-{tag.TrimStart('v')}-Setup.exe.sig", size = 88 } } : Array.Empty<object>()
    };
    internal static string? StateText(string state, string relative) => File.Exists(Path.Combine(state, relative)) ? File.ReadAllText(Path.Combine(state, relative)) : null;

    public static void Register()
    {
        Test("An installation from before the rename keeps its state folder; a new one uses DcsControl", () =>
        {
            var fresh = Path.Combine(root, "rename/fresh"); Directory.CreateDirectory(fresh);
            Require(ControlService.StateRootIn(fresh) == Path.Combine(fresh, "DcsControl"));
            var earlier = Path.Combine(root, "rename/earlier"); Directory.CreateDirectory(Path.Combine(earlier, "DcsVrControl"));
            Require(ControlService.StateRootIn(earlier) == Path.Combine(earlier, "DcsVrControl"), "the backups of an existing install stay where they are");
            Directory.CreateDirectory(Path.Combine(earlier, "DcsControl")); File.WriteAllText(Path.Combine(earlier, "DcsControl", "settings.json"), "{}");
            Require(ControlService.StateRootIn(earlier) == Path.Combine(earlier, "DcsControl"));
        });
        Test("Application install, upgrade, uninstall preserve unowned files", () =>
        {
            var source1 = ReleaseFixture("upgrade-v1", "1", "first"); var source2 = ReleaseFixture("upgrade-v2", "2", "second"); var target = Path.Combine(root, "app-install/upgrade");
            var installer = new ApplicationInstaller(target); installer.Install(source1); Require(File.ReadAllText(Path.Combine(target, "app.bin")) == "first");
            installer.Install(source2); Require(File.ReadAllText(Path.Combine(target, "app.bin")) == "second"); AtomicFile.WriteText(Path.Combine(target, "user-notes.txt"), "user");
            Require(installer.Uninstall().Complete); Require(!File.Exists(Path.Combine(target, "app.bin"))); Require(!File.Exists(Path.Combine(target, "installation.json"))); Require(File.ReadAllText(Path.Combine(target, "user-notes.txt")) == "user");
        });
        Test("Upgrade removes obsolete owned files, reinstalls them and uninstalls cleanly", () =>
        {
            var v1 = ReleaseFixture("obsolete-v1", "1", "first"); var v2 = ReleaseFixture("obsolete-v2", "2", "second");
            var manifestPath = Path.Combine(v2, "release-manifest.json"); var manifest = JsonData.Deserialize<ReleaseManifest>(File.ReadAllText(manifestPath));
            AtomicFile.WriteText(manifestPath, JsonData.Serialize(manifest with { Files = manifest.Files.Where(f => f.Path != "readme.txt").ToList() }));
            var target = Path.Combine(root, "app-install/obsolete"); var installer = new ApplicationInstaller(target); installer.Install(v1);
            var owned = Path.Combine(target, "readme.txt"); var notes = Path.Combine(target, "user-notes.txt"); AtomicFile.WriteText(notes, "user");
            installer.Install(v2); Require(!File.Exists(owned)); installer.Install(v2); Require(!File.Exists(owned));
            installer.Install(v1); Require(File.Exists(owned)); Require(installer.Uninstall().Complete && !File.Exists(owned) && File.ReadAllText(notes) == "user");
        });
        Test("Failed upgrade recovers an obsolete file removed earlier in the transaction", () =>
        {
            var v1 = ReleaseFixture("obsolete-failure-v1", "1", "first"); var v2 = ReleaseFixture("obsolete-failure-v2", "2", "second");
            var manifestPath = Path.Combine(v2, "release-manifest.json"); var manifest = JsonData.Deserialize<ReleaseManifest>(File.ReadAllText(manifestPath));
            AtomicFile.WriteText(manifestPath, JsonData.Serialize(manifest with { Files = manifest.Files.Where(f => f.Path != "readme.txt").ToList() }));
            var target = Path.Combine(root, "app-install/obsolete-failure"); var installer = new ApplicationInstaller(target); installer.Install(v1);
            var path = Path.Combine(target, "readme.txt"); var bytes = File.ReadAllBytes(path);
            Throws<IOException>(() => installer.Install(v2, i => { if (i == 2) throw new IOException("Failure after obsolete deletion"); }));
            Require(File.ReadAllBytes(path).SequenceEqual(bytes) && File.ReadAllText(Path.Combine(target, "app.bin")) == "first" && installer.Uninstall().Complete);
        });
        Test("Modified obsolete files are retained before any upgrade writes", () =>
        {
            var v1 = ReleaseFixture("obsolete-edited-v1", "1", "first"); var v2 = ReleaseFixture("obsolete-edited-v2", "2", "second");
            var manifestPath = Path.Combine(v2, "release-manifest.json"); var manifest = JsonData.Deserialize<ReleaseManifest>(File.ReadAllText(manifestPath));
            AtomicFile.WriteText(manifestPath, JsonData.Serialize(manifest with { Files = manifest.Files.Where(f => f.Path != "readme.txt").ToList() }));
            var target = Path.Combine(root, "app-install/obsolete-edited"); var installer = new ApplicationInstaller(target); installer.Install(v1);
            AtomicFile.WriteText(Path.Combine(target, "readme.txt"), "my changes"); Throws<IOException>(() => installer.Install(v2));
            Require(File.ReadAllText(Path.Combine(target, "readme.txt")) == "my changes" && File.ReadAllText(Path.Combine(target, "app.bin")) == "first");
        });
        Test("Failed application upgrade rolls back to the old version", () =>
        {
            var source1 = ReleaseFixture("failure-v1", "1", "first"); var source2 = ReleaseFixture("failure-v2", "2", "second"); var target = Path.Combine(root, "app-install/failure");
            var installer = new ApplicationInstaller(target); installer.Install(source1);
            Throws<IOException>(() => installer.Install(source2, i => { if (i == 1) throw new IOException("Injected failure"); }));
            Require(File.ReadAllText(Path.Combine(target, "app.bin")) == "first"); Require(installer.Uninstall().Complete);
        });
        Test("Application uninstall refuses edits before removing any files", () =>
        {
            var source = ReleaseFixture("edits", "1", "first"); var target = Path.Combine(root, "app-install/edits"); var installer = new ApplicationInstaller(target); installer.Install(source);
            AtomicFile.WriteText(Path.Combine(target, "app.bin"), "user-edit"); Throws<IOException>(() => installer.Uninstall()); Require(File.Exists(Path.Combine(target, "readme.txt"))); Require(File.ReadAllText(Path.Combine(target, "app.bin")) == "user-edit");
        });
        Test("Application install refuses modified source payload", () =>
        {
            var source = ReleaseFixture("bad-source", "1", "first"); AtomicFile.WriteText(Path.Combine(source, "app.bin"), "tampered");
            Throws<InvalidDataException>(() => new ApplicationInstaller(Path.Combine(root, "app-install/bad-source")).Install(source));
        });
        Test("Application installer rejects out-of-scope journal paths", () =>
        {
            var source = ReleaseFixture("scope", "1", "first"); var target = Path.Combine(root, "app-install/scope"); var installer = new ApplicationInstaller(target); var journal = installer.Install(source);
            var outside = Make("outside-ledger/file", "protected"); journal.Entries[0] = journal.Entries[0] with { Path = outside };
            AtomicFile.WriteText(Path.Combine(installer.Transactions.StateDirectory, journal.Id, "journal.json"), JsonData.Serialize(journal));
            Throws<InvalidDataException>(() => installer.Uninstall()); Require(File.ReadAllText(outside) == "protected");
        });
        Test("A moved application with an intact baseline can be upgraded and uninstalled", () =>
        {
            var initial = ReleaseFixture("moved-v1", "1", "first");
            var update = ReleaseFixture("moved-v2", "2", "second");
            var original = Path.Combine(root, "app-install/moved-original");
            var target = Path.Combine(root, "app-install/moved-target");
            new ApplicationInstaller(original).Install(initial);
            AtomicFile.WriteText(Path.Combine(original, "notes.txt"), "keep");
            Directory.Move(original, target);

            var installer = new ApplicationInstaller(target);
            installer.Install(update);
            Require(File.ReadAllText(Path.Combine(target, "app.bin")) == "second");
            Require(!Directory.Exists(original));
            Require(installer.Uninstall().Complete);
            Require(File.ReadAllText(Path.Combine(target, "notes.txt")) == "keep");
        });
        Test("A moved installation can recover a missing owned file without touching user files", () =>
        {
            var source = ReleaseFixture("moved-missing-v1", "1", "first");
            var original = Path.Combine(root, "app-install/moved-missing-original");
            var target = Path.Combine(root, "app-install/moved-missing-target");
            new ApplicationInstaller(original).Install(source);
            AtomicFile.WriteText(Path.Combine(original, "notes.txt"), "keep");
            File.Delete(Path.Combine(original, "app.bin"));
            Directory.Move(original, target);

            var installer = new ApplicationInstaller(target);
            installer.Install(source);
            Require(File.ReadAllText(Path.Combine(target, "app.bin")) == "first");
            Require(File.ReadAllText(Path.Combine(target, "notes.txt")) == "keep");
            Require(!Directory.Exists(original));
        });
        Test("A moved registered update snapshots the profiles from the version it replaces", () =>
        {
            var first = ReleaseFixture("moved-registered-v1", "0.7.1-preview", "first");
            var second = ReleaseFixture("moved-registered-v2", "0.7.2-preview", "second");
            var registered = Path.Combine(root, "app-install/moved-registered-old");
            var target = Path.Combine(root, "app-install/moved-registered-new");
            var state = RollbackState("moved-registered", "draft-71", ("Day.json", "day-71"));
            new ApplicationInstaller(registered).Install(first);
            Directory.Move(registered, target);

            var extra = Path.Combine(second, "extra.txt");
            AtomicFile.WriteText(extra, "belongs to the update");
            var manifestPath = Path.Combine(second, "release-manifest.json");
            var manifest = JsonData.Deserialize<ReleaseManifest>(File.ReadAllText(manifestPath));
            manifest.Files.Add(new("extra.txt", Hashing.FileSha256(extra), new FileInfo(extra).Length));
            AtomicFile.WriteText(manifestPath, JsonData.Serialize(manifest));
            var installer = new ApplicationInstaller(target);
            var existing = Path.Combine(target, "extra.txt");
            AtomicFile.WriteText(existing, "belongs to the pilot");
            Throws<IOException>(() => installer.Install(second));
            Require(File.ReadAllText(existing) == "belongs to the pilot");
            File.Delete(existing);

            installer.Install(second, movedStateRoot: previous =>
            {
                Require(string.Equals(previous, Path.GetFullPath(registered), StringComparison.OrdinalIgnoreCase), "only the verified former location identifies the registration");
                return state;
            });

            var rollback = new Rollback(state, target, "0.7.2-preview");
            Require(rollback.Target().Version == "0.7.1-preview" && rollback.HasSnapshot("0.7.1-preview"));
            Require(StateText(state, "versions/0.7.1-preview/presets/Day.json") == "day-71");
            Require(StateText(state, "draft.json") == "draft-71");
        });
        Test("Uninstall identifies the former folder only when the verified installation was moved", () =>
        {
            var source = ReleaseFixture("moved-uninstall-v1", "0.7.2-preview", "first");
            foreach (var anotherInstall in new[] { false, true })
            {
                var original = Path.Combine(root, $"app-install/moved-uninstall-old-{anotherInstall}");
                var target = Path.Combine(root, $"app-install/moved-uninstall-new-{anotherInstall}");
                new ApplicationInstaller(original).Install(source);
                AtomicFile.WriteText(Path.Combine(original, "notes.txt"), "keep");
                Directory.Move(original, target);
                if (anotherInstall) new ApplicationInstaller(original).Install(source);

                Require(new ApplicationInstaller(target).Uninstall(out var previousRoot).Complete);
                Require(string.Equals(previousRoot, anotherInstall ? null : Path.GetFullPath(original), StringComparison.OrdinalIgnoreCase));
                Require(File.ReadAllText(Path.Combine(target, "notes.txt")) == "keep" && !File.Exists(Path.Combine(target, "app.bin")));
                Require(File.Exists(Path.Combine(original, "app.bin")) == anotherInstall, "another installation at the former path stays intact");
            }
        });
        Test("A moved installer baseline with changed payload still refuses to remove files", () =>
        {
            var initial = ReleaseFixture("moved-edited-v1", "1", "first");
            var original = Path.Combine(root, "app-install/moved-edited-original");
            var target = Path.Combine(root, "app-install/moved-edited-target");
            new ApplicationInstaller(original).Install(initial);
            Directory.Move(original, target);
            AtomicFile.WriteText(Path.Combine(target, "app.bin"), "changed");
            var installer = new ApplicationInstaller(target);
            Throws<InvalidDataException>(() => installer.Install(initial));
            Throws<InvalidDataException>(() => installer.Uninstall());
            Require(File.ReadAllText(Path.Combine(target, "app.bin")) == "changed");
            Require(File.Exists(Path.Combine(target, "readme.txt")) && !Directory.Exists(original));
        });
        Test("An interrupted update that cannot be rolled back says what to do (not \"reinstall\", which takes the same path)", () =>
        {
            var source = ReleaseFixture("stuck-v1", "1", "first"); var next = ReleaseFixture("stuck-v2", "2", "second"); var target = Path.Combine(root, "app-install/stuck");
            var installer = new ApplicationInstaller(target); var journal = installer.Install(source);
            // Cut short as far as the journal knows, and its file changed since: the rollback keeps the change and stops.
            AtomicFile.WriteText(Path.Combine(installer.Transactions.StateDirectory, journal.Id, "journal.json"), JsonData.Serialize(journal with { Status = "applying" }));
            AtomicFile.WriteText(Path.Combine(target, "app.bin"), "held");
            try { installer.Install(next); throw new Exception("No failure"); }
            catch (InvalidOperationException e) { Require(e.Message.Contains("run the setup again") && e.Message.Contains("report it with the logs") && !e.Message.Contains("reinstall"), e.Message); }
            Require(File.ReadAllText(Path.Combine(target, "app.bin")) == "held", "The changed file is kept");
        });
        Test("Updates keep one journal and no copy of the version before; uninstall still leaves nothing of ours", () =>
        {
            var target = Path.Combine(root, "app-install/consolidate"); var installer = new ApplicationInstaller(target);
            foreach (var (version, content) in new[] { ("1", "first"), ("2", "second"), ("3", "third"), ("4", "fourth") })
            {
                installer.Install(ReleaseFixture("consolidate-v" + version, version, content));
                Require(File.ReadAllText(Path.Combine(target, "app.bin")) == content && Journals(installer) == 1 && Backups(installer) == 0, $"After {version}: {Journals(installer)} journals, {Backups(installer)} backups");
            }
            var journal = installer.Transactions.List().Single();
            Require(journal.Consolidated && journal.Entries.All(e => e.PreviousSha256 is null && e.BackupFile is null) && journal.Entries.Count == 3, "One baseline: app.bin, readme.txt and the ledger, as created");
            AtomicFile.WriteText(Path.Combine(target, "user-notes.txt"), "user");
            Require(installer.Uninstall().Complete && !new[] { "app.bin", "readme.txt", "installation.json" }.Any(f => File.Exists(Path.Combine(target, f))) && File.ReadAllText(Path.Combine(target, "user-notes.txt")) == "user", "Uninstall removes every owned file, keeps the pilot's");
        });
        Test("An update leaves files whose bytes did not change as they are, and still owns them", () =>
        {
            var target = Path.Combine(root, "app-install/unchanged"); var installer = new ApplicationInstaller(target);
            installer.Install(ReleaseFixture("unchanged-v1", "1", "first"));
            var readme = Path.Combine(target, "readme.txt"); var stamp = new DateTime(2020, 1, 1, 0, 0, 0, DateTimeKind.Utc); File.SetLastWriteTimeUtc(readme, stamp);
            installer.Install(ReleaseFixture("unchanged-v2", "2", "second"));
            Require(File.GetLastWriteTimeUtc(readme) == stamp && File.ReadAllText(Path.Combine(target, "app.bin")) == "second", "readme.txt (same bytes) is not rewritten");
            Require(installer.Transactions.List().Single().Entries.Any(e => e.Path.Equals(Path.GetFullPath(readme), StringComparison.OrdinalIgnoreCase)), "but stays owned");
            AtomicFile.WriteText(readme, "edited"); Throws<IOException>(() => installer.Uninstall()); Require(File.ReadAllText(readme) == "edited", "An edit to it is still refused before anything is removed");
        });
        Test("Journals older than the consolidated baseline (pruning cut short, or an install from before consolidation) never count", () =>
        {
            var target = Path.Combine(root, "app-install/superseded"); var installer = new ApplicationInstaller(target);
            var first = installer.Install(ReleaseFixture("superseded-v1", "1", "first"));
            // An install from before consolidation: a plain journal. The next update converts it.
            var store = installer.Transactions; store.Replace(first with { Consolidated = false });
            var second = installer.Install(ReleaseFixture("superseded-v2", "2", "second"));
            Require(Journals(installer) == 1 && second.Consolidated && Backups(installer) == 0, "The plain journal is pruned once the update applied");
            // Pruning cut short: a stale journal from before the baseline, whose backup would put old bytes back.
            var stale = second with { Id = Guid.NewGuid().ToString("N"), CreatedAt = second.CreatedAt.AddDays(-1), Consolidated = false,
                Entries = [.. second.Entries.Select(e => e with { PreviousSha256 = new string('0', 64), BackupFile = "0000.backup" })] };
            Directory.CreateDirectory(Path.Combine(store.StateDirectory, stale.Id)); AtomicFile.WriteText(Path.Combine(store.StateDirectory, stale.Id, "journal.json"), JsonData.Serialize(stale));
            Require(installer.Uninstall().Complete && !File.Exists(Path.Combine(target, "app.bin")) && !File.Exists(Path.Combine(target, "readme.txt")), "Uninstall ignores it and removes every file");
        });
        // Audit 2026-12-26 F-A3: the backups come before the journal, so an update that stopped there left a folder no list
        // names: a copy of the version before stayed in .installer for good.
        Test("The backups of an update that was cut off before its journal go at the next install", () =>
        {
            var target = Path.Combine(root, "app-install/backups-cut"); var installer = new ApplicationInstaller(target); var store = installer.Transactions;
            installer.Install(ReleaseFixture("backups-cut-v1", "1", "first")); var v2 = ReleaseFixture("backups-cut-v2", "2", "second");
            // Only a folder named like a transaction is one, and a journal that cannot be read is still a journal.
            var cut = Path.Combine(store.StateDirectory, Guid.NewGuid().ToString("N")); AtomicFile.WriteText(Path.Combine(cut, "0000.backup"), "first");
            var other = Path.Combine(store.StateDirectory, "notes"); AtomicFile.WriteText(Path.Combine(other, "keep.txt"), "not a transaction");
            var unreadable = Path.Combine(store.StateDirectory, Guid.NewGuid().ToString("N")); AtomicFile.WriteText(Path.Combine(unreadable, "journal.json"), "{\"id\": ");
            installer.Install(v2);
            Require(!Directory.Exists(cut) && File.Exists(Path.Combine(other, "keep.txt")) && Directory.Exists(unreadable) && store.List().Count == 1 && File.ReadAllText(Path.Combine(target, "app.bin")) == "second", "only the folder without a journal is gone");
            Require(installer.Uninstall().Complete && !File.Exists(Path.Combine(target, "app.bin")), "and uninstall works");
        });
        Test("A PC clock that was set back between two installs: the newer install counts, later updates and uninstall work", () =>
        {
            var target = Path.Combine(root, "app-install/clock"); var installer = new ApplicationInstaller(target); var store = installer.Transactions;
            var first = installer.Install(ReleaseFixture("clock-v1", "1", "first"));
            store.Replace(first with { CreatedAt = DateTimeOffset.UtcNow.AddYears(1) }); // installed while the clock was a year ahead
            installer.Install(ReleaseFixture("clock-v2", "2", "second"));
            Require(store.List().Single() is { Consolidated: true } record && record.Id != first.Id, "the record is the second install's");
            installer.Install(ReleaseFixture("clock-v3", "3", "third")); Require(File.ReadAllText(Path.Combine(target, "app.bin")) == "third", "a third version installs");
            // An update cut short is still seen (the app's question at start), and the next one rolls it back first.
            var cut = store.List().Single(); var unfinished = false;
            installer.Install(ReleaseFixture("clock-v4", "4", "fourth"), i => { if (i == 0) unfinished = new ApplicationInstaller(target).Unfinished(); });
            Require(unfinished && cut.CreatedAt > DateTimeOffset.UtcNow.AddDays(300), "an update under way is seen");
            Require(installer.Uninstall().Complete && !File.Exists(Path.Combine(target, "app.bin")), "uninstall removes it");
        });
        Test("An update cut short after a consolidated baseline rolls back to that version", () =>
        {
            var target = Path.Combine(root, "app-install/consolidated-failure"); var installer = new ApplicationInstaller(target);
            installer.Install(ReleaseFixture("consolidated-failure-v1", "1", "first")); installer.Install(ReleaseFixture("consolidated-failure-v2", "2", "second"));
            Throws<IOException>(() => installer.Install(ReleaseFixture("consolidated-failure-v3", "3", "third"), i => { if (i == 0) throw new IOException("Injected failure"); }));
            Require(File.ReadAllText(Path.Combine(target, "app.bin")) == "second" && installer.Uninstall().Complete && !File.Exists(Path.Combine(target, "app.bin")), "Back to 2, then a clean uninstall");
        });
        Test("An update ended while it wrote files is seen at the next start, until a setup runs again", () =>
        {
            var target = Path.Combine(root, "app-install/unfinished"); var installer = new ApplicationInstaller(target);
            Require(!installer.Unfinished(), "nothing installed");
            installer.Install(ReleaseFixture("unfinished-v1", "1", "first")); Require(!installer.Unfinished(), "a finished installation");
            // What the disk says while the files are written: a setup ended here leaves exactly this.
            var during = false;
            var journal = installer.Install(ReleaseFixture("unfinished-v2", "2", "second"), i => { if (i == 0) during = new ApplicationInstaller(target).Unfinished(); });
            Require(during && !installer.Unfinished(), "seen while it writes, not once it is done");
            AtomicFile.WriteText(Path.Combine(installer.Transactions.StateDirectory, journal.Id, "journal.json"), JsonData.Serialize(journal with { Status = "applying" }));
            Require(installer.Unfinished() && ApplicationInstaller.UnfinishedMessage.Contains("Run the setup again"), "cut short: the app says so at start");
            installer.Install(ReleaseFixture("unfinished-v3", "3", "third"));
            Require(!installer.Unfinished() && File.ReadAllText(Path.Combine(target, "app.bin")) == "third", "the setup run again clears it");
            AtomicFile.WriteText(Path.Combine(Directory.CreateDirectory(Path.Combine(installer.Transactions.StateDirectory, "broken")).FullName, "journal.json"), "{ not json");
            Require(!installer.Unfinished(), "an unreadable journal is not an unfinished update");
        });
        Test("The app's question at start: an unfinished installation above its files folder, never an unzipped copy", () =>
        {
            var target = Path.Combine(root, "app-install/start-question"); var installer = new ApplicationInstaller(target); var files = Path.Combine(target, "files") + Path.DirectorySeparatorChar;
            Directory.CreateDirectory(files);
            Require(!ApplicationInstaller.UnfinishedAbove(files), "an unzipped copy has no installer folder");
            var journal = installer.Install(ReleaseFixture("start-question-v1", "1", "first"));
            Require(!ApplicationInstaller.UnfinishedAbove(files), "a finished installation starts without a question");
            foreach (var status in new[] { "prepared", "applying", "restore-conflicts" })
            {
                AtomicFile.WriteText(Path.Combine(installer.Transactions.StateDirectory, journal.Id, "journal.json"), JsonData.Serialize(journal with { Status = status }));
                Require(ApplicationInstaller.UnfinishedAbove(files) && ApplicationInstaller.UnfinishedAbove(files.TrimEnd(Path.DirectorySeparatorChar)), status);
            }
            Require(!ApplicationInstaller.UnfinishedAbove(Path.GetPathRoot(root)!) && !ApplicationInstaller.UnfinishedAbove(Path.Combine(root, "app-install/start-question-missing/files")), "a drive root and a missing folder are no installation");
        });
        Test("Uninstall after a rollback that met a changed file: it is rolled back again first, like before an update", () =>
        {
            var target = Path.Combine(root, "app-install/uninstall-conflicts"); var installer = new ApplicationInstaller(target);
            installer.Install(ReleaseFixture("uninstall-conflicts-v1", "1", "first"));
            // An install left open as far as its journal knows, and a file changed since: the rollback before the next update stops.
            var journal = installer.Install(ReleaseFixture("uninstall-conflicts-v2", "2", "second"));
            var store = installer.Transactions; store.Replace(journal with { Consolidated = false, Status = "applying" });
            AtomicFile.WriteText(Path.Combine(target, "app.bin"), "held");
            Throws<InvalidOperationException>(() => installer.Install(ReleaseFixture("uninstall-conflicts-v3", "3", "third")));
            Require(store.List().Single().Status == "restore-conflicts" && installer.Unfinished());
            var refused = installer.Uninstall();
            Require(!refused.Complete && refused.Conflicts.Single().EndsWith("app.bin", StringComparison.Ordinal) && File.ReadAllText(Path.Combine(target, "app.bin")) == "held", "the changed file is named and kept");
            // The file is as installed again (what held it let go): uninstall finishes the rollback and removes everything.
            AtomicFile.WriteText(Path.Combine(target, "app.bin"), "second");
            Require(installer.Uninstall().Complete && !File.Exists(Path.Combine(target, "app.bin")) && !File.Exists(Path.Combine(target, "readme.txt")) && !File.Exists(Path.Combine(target, "installation.json")), "nothing of the app is left");
        });
        Test("Application installer rejects reserved destination roots", () => Throws<InvalidDataException>(() => new ApplicationInstaller(Path.GetPathRoot(root)!)));
        Test("Application installation refuses unknown existing files", () =>
        {
            var source = ReleaseFixture("existing", "1", "first"); var target = Path.Combine(root, "app-install/existing"); Directory.CreateDirectory(target); AtomicFile.WriteText(Path.Combine(target, "app.bin"), "mine");
            Throws<IOException>(() => new ApplicationInstaller(target).Install(source)); Require(File.ReadAllText(Path.Combine(target, "app.bin")) == "mine");
        });
        Test("Application update and uninstall tolerate an owned file removed by antivirus", () =>
        {
            var destination = Path.Combine(root, "av-install");
            var first = ReleaseFixture("av-first", "1.0.0", "first");
            File.WriteAllText(Path.Combine(first, "extra.dll"), "quarantined later");
            var manifest = JsonData.Deserialize<ReleaseManifest>(File.ReadAllText(Path.Combine(first, "release-manifest.json")));
            var files = manifest.Files.Append(new ReleaseFile("extra.dll", Hashing.FileSha256(Path.Combine(first, "extra.dll")), new FileInfo(Path.Combine(first, "extra.dll")).Length)).ToList();
            AtomicFile.WriteText(Path.Combine(first, "release-manifest.json"), JsonData.Serialize(manifest with { Files = files }));
            var installer = new ApplicationInstaller(destination);
            installer.Install(first);
            File.Delete(Path.Combine(destination, "extra.dll")); // what Defender does with a quarantined file
            File.Delete(Path.Combine(destination, "app.bin"));    // a missing file that the next version ships again
            installer.Install(ReleaseFixture("av-second", "1.0.1", "second"));
            Require(File.ReadAllText(Path.Combine(destination, "app.bin")) == "second" && !File.Exists(Path.Combine(destination, "extra.dll")));
            Require(installer.Uninstall().Complete && !File.Exists(Path.Combine(destination, "app.bin")));
        });

        // --- Updates: versions, release selection, the 6-hour throttle, signatures, release notes, app settings (no network) ---
        Test("Release versions read tags with or without v and order pre-releases before their release", () =>
        {
            Require(ReleaseVersion.Parse("v0.5.6-preview") is { Major: 0, Minor: 5, Patch: 6, Suffix: "preview" } && ReleaseVersion.Parse("0.5.6") is { Suffix: "" });
            Require(ReleaseVersion.IsNewer("v0.5.6-preview", "0.5.5-preview") && ReleaseVersion.IsNewer("0.5.6", "0.5.6-preview") && !ReleaseVersion.IsNewer("0.5.6-preview", "0.5.6"));
            Require(ReleaseVersion.IsNewer("v1.0.0-preview", "0.99.99") && ReleaseVersion.IsNewer("0.10.0", "0.9.9") && !ReleaseVersion.IsNewer("v0.5.5-preview", "0.5.5-preview"));
            Require(ReleaseVersion.IsNewer("0.5.6-preview.10", "0.5.6-preview.9") && ReleaseVersion.IsNewer("0.5.6-rc", "0.5.6-preview") && ReleaseVersion.IsNewer("0.5.6-preview.1", "0.5.6-preview"));
            Require(ReleaseVersion.Parse(ProductInfo.Version) is not null, "the product version is a release version");
            foreach (var bad in new[] { "", "latest", "v1.2", "v1.2.3.4", "1.2.3-", "1.2.3-pre view", "vv1.2.3", "1.2.3+build", "v1.2.3-preview..1", "x1.2.3", "1234567.0.0", "v٠.5.11", "0.٥.1" })
                Require(ReleaseVersion.Parse(bad) is null && !ReleaseVersion.IsNewer(bad, "0.0.1"), "malformed tag accepted: " + bad);
        });
        Test("Release selection ignores drafts and malformed tags, takes the highest newer release and finds its setup and signature", () =>
        {
            var json = ReleaseList(GitHubRelease("v9.0.0", draft: true), GitHubRelease("nightly"), GitHubRelease("v0.5.7-preview"), GitHubRelease("v0.5.8-preview", body: "**New** things"), GitHubRelease("v0.5.4-preview"));
            var update = Updates.Select(json, "0.5.6-preview")!;
            Require(update.Version == "0.5.8-preview" && update.Tag == "v0.5.8-preview" && update.Short == "0.5.8" && update.Notes == "**New** things" && update.PageUrl == Updates.ReleasesPage + "/tag/v0.5.8-preview");
            Require(update.CanInstall && update.SetupName == "DcsControl-0.5.8-preview-Setup.exe" && update.SetupUrl == ReleaseDownload + "v0.5.8-preview/DcsControl-0.5.8-preview-Setup.exe"
                && update.SignatureUrl == update.SetupUrl + ".sig" && update.SetupBytes == 1000 && update.Published == new DateTimeOffset(2026, 10, 11, 10, 0, 0, TimeSpan.Zero));
            Require(Updates.Select(json, "0.5.8-preview") is null && Updates.Select(json, "0.5.8") is null && Updates.Select("[]", "0.5.6-preview") is null, "nothing newer, nothing offered");
            Require(Updates.Select(ReleaseList(GitHubRelease("v0.5.7")), "0.5.7-preview")?.Version == "0.5.7", "the release after its pre-release");
            // A release without a setup (or with assets off this repository's download path) can only be opened on GitHub.
            Require(Updates.Select(ReleaseList(GitHubRelease("v0.5.7-preview", assets: false)), "0.5.6-preview") is { CanInstall: false, SetupUrl: null });
            Require(Updates.Select(ReleaseList(GitHubRelease("v0.5.7-preview", assetRoot: "https://example.com/NIGos/dcs-control/releases/download/v0.5.7-preview/")), "0.5.6-preview") is { CanInstall: false });
            Require(Updates.Select(ReleaseList(new { tag_name = "v0.5.7", draft = false, html_url = "https://evil.example/", body = (string?)null }), "0.5.6") is { PageUrl: Updates.ReleasesPage, Notes: "" });
            Throws<System.Text.Json.JsonException>(() => Updates.Select("<html>", "0.5.6"));
        });
        Test("Update downloads only from this repository's release assets", () =>
        {
            Require(Updates.AllowedAssetUrl(ReleaseDownload + "v0.5.7-preview/DcsControl-0.5.7-preview-Setup.exe"));
            foreach (var url in new[] { "http://github.com/NIGos/dcs-control/releases/download/v1/x.exe", "https://github.com.evil.example/NIGos/dcs-control/releases/download/v1/x.exe",
                "https://github.com/Other/dcs-control/releases/download/v1/x.exe", "https://github.com:8443/NIGos/dcs-control/releases/download/v1/x.exe", "https://github.com/NIGos/dcs-control/releases/download/../../x.exe", "not a url" })
                Require(!Updates.AllowedAssetUrl(url), "allowed: " + url);
        });
        Test("The update check asks GitHub at most every 6 hours unless forced, and offline keeps what it knew", () =>
        {
            var state = Path.Combine(root, "updates/throttle"); var now = new DateTimeOffset(2026, 10, 11, 8, 0, 0, TimeSpan.Zero);
            var handler = new UrlFixtureHandler(new() { [Updates.ReleasesUrl] = Encoding.UTF8.GetBytes(ReleaseList(GitHubRelease("v0.5.7-preview"))) });
            var updates = new Updates(state, handler, () => now, "0.5.6-preview");
            Require(updates.Check().Result is { Error: null, Update.Version: "0.5.7-preview" } && handler.Requests.Count == 1);
            now = now.AddHours(5.9); Require(updates.Check().Result.Update?.Version == "0.5.7-preview" && handler.Requests.Count == 1, "within 6 hours the cached check answers");
            Require(updates.Check(force: true).Result.Update is not null && handler.Requests.Count == 2, "Check now always asks");
            now = now.AddHours(6.1); Require(updates.Check().Result.Update is not null && handler.Requests.Count == 3, "after 6 hours it asks again");
            Require(handler.Requests.All(r => r == Updates.ReleasesUrl) && handler.UserAgents.All(a => a.StartsWith("DcsControl/", StringComparison.Ordinal)), "only the release list, with a User-Agent");
            // Offline: an error, not an exception, and the update found before is kept.
            handler.Offline = true; now = now.AddHours(7);
            var offline = updates.Check().Result;
            Require(offline.Error is { Length: > 0 } && offline.Update?.Version == "0.5.7-preview" && offline.CheckedAt == now, "offline keeps the known update");
            // A failed check is tried again after 30 minutes, not 6 hours.
            handler.Offline = false; var asked = handler.Requests.Count;
            now = now.AddMinutes(20); Require(updates.Check().Result.Error is not null && handler.Requests.Count == asked, "a failed check is kept for a while");
            now = now.AddMinutes(15); Require(updates.Check().Result.Error is null && handler.Requests.Count == asked + 1, "a failed check is retried after 30 minutes");
            handler.Offline = true;
            Require(new Updates(Path.Combine(root, "updates/offline-first"), handler, () => now, "0.5.6-preview").Check().Result is { Update: null, Error: not null });
            // A new installed version starts over: the cache was for another version, and an update that is no longer newer is dropped.
            Require(new Updates(state, handler, () => now, "0.5.7-preview").Cached() is null);
            AtomicFile.WriteText(updates.CachePath, "{ not json"); Require(updates.Cached() is null && updates.Check().Result.Error is not null, "a damaged cache is ignored");
        });
        Test("Release signatures: ECDSA P-256 over SHA-256 in IEEE P1363 form, a changed file or signature is refused", () =>
        {
            using var key = System.Security.Cryptography.ECDsa.Create(System.Security.Cryptography.ECCurve.NamedCurves.nistP256);
            var publicPem = key.ExportSubjectPublicKeyInfoPem(); var data = Encoding.UTF8.GetBytes("setup bytes");
            var signature = key.SignData(data, System.Security.Cryptography.HashAlgorithmName.SHA256, System.Security.Cryptography.DSASignatureFormat.IeeeP1363FixedFieldConcatenation);
            Require(signature.Length == 64 && Updates.Verify(new MemoryStream(data), signature, publicPem));
            var changed = (byte[])data.Clone(); changed[0] ^= 1; Require(!Updates.Verify(new MemoryStream(changed), signature, publicPem), "changed file");
            var forged = (byte[])signature.Clone(); forged[10] ^= 1; Require(!Updates.Verify(new MemoryStream(data), forged, publicPem), "changed signature");
            Require(!Updates.Verify(new MemoryStream(data), signature, Updates.PublicKeyPem), "another key");
            using var p384 = System.Security.Cryptography.ECDsa.Create(System.Security.Cryptography.ECCurve.NamedCurves.nistP384);
            Require(!Updates.Verify(new MemoryStream(data), new byte[96], p384.ExportSubjectPublicKeyInfoPem()), "only P-256");
            Require(Updates.ParseSignature(Encoding.ASCII.GetBytes(Convert.ToBase64String(signature) + "\r\n")).SequenceEqual(signature));
            Throws<InvalidDataException>(() => Updates.ParseSignature(Encoding.ASCII.GetBytes("not base64!")));
            Throws<InvalidDataException>(() => Updates.ParseSignature(Encoding.ASCII.GetBytes(Convert.ToBase64String(new byte[70]))));
        });
        Test("An update blocked on this PC (GitHub #83): what may have blocked it, where to get it, and the installed version stays", () =>
        {
            using var key = System.Security.Cryptography.ECDsa.Create(System.Security.Cryptography.ECCurve.NamedCurves.nistP256);
            byte[] Sign(byte[] data) => Encoding.ASCII.GetBytes(Convert.ToBase64String(key.SignData(data, System.Security.Cryptography.HashAlgorithmName.SHA256, System.Security.Cryptography.DSASignatureFormat.IeeeP1363FixedFieldConcatenation)));
            var setup = Encoding.UTF8.GetBytes("MZ setup fixture"); var update = Updates.Select(ReleaseList(GitHubRelease("v0.5.7-preview")), "0.5.6-preview")! with { SetupBytes = setup.Length };
            var handler = new UrlFixtureHandler(new() { [update.SetupUrl!] = setup, [update.SignatureUrl!] = Sign(setup) }); var downloads = Path.Combine(root, "updates/blocked");
            var updates = new Updates(Path.Combine(root, "updates/blocked-state"), handler, currentVersion: "0.5.6-preview", publicKeyPem: key.ExportSubjectPublicKeyInfoPem(), downloadRoot: downloads);
            void Says(Exception e, string what) => Require(e is IOException && e.Message.Contains("antivirus") && e.Message.Contains("GitHub") && e.Message.Contains("installed version stays")
                && !System.Text.RegularExpressions.Regex.IsMatch(e.Message, "turn off|disable|exclu", System.Text.RegularExpressions.RegexOptions.IgnoreCase), what + ": " + e.GetType().Name + ": " + e.Message);
            Exception Error(Action action) { try { action(); } catch (Exception e) { return e is AggregateException { InnerException: { } inner } ? inner : e; } throw new Exception("no error"); }
            // Downloaded, then the file cannot be put in place.
            var target = Path.Combine(downloads, "0.5.7-preview", update.SetupName!); Directory.CreateDirectory(target);
            Says(Error(() => updates.Download(update).Wait()), "after the download"); Directory.Delete(target);
            var path = updates.Download(update).Result;
            using (updates.HoldVerified(path, "changed")) { }
            // Held by a scan: not a wrong signature. Gone: blocked too. Really changed: said as such.
            using (new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.None)) Says(Error(() => updates.HoldVerified(path, "changed").Dispose()), "unreadable");
            File.WriteAllBytes(path, [.. setup, 0]); Require(Error(() => updates.HoldVerified(path, "changed").Dispose()) is InvalidDataException { Message: "changed" }, "changed");
            File.Delete(path); Says(Error(() => updates.HoldVerified(path, "changed").Dispose()), "removed");
            // The setup does not start, or ends at once instead of waiting for the app.
            System.Diagnostics.Process? Run(string file, params string[] arguments) { var start = new System.Diagnostics.ProcessStartInfo(file) { UseShellExecute = false, CreateNoWindow = true, RedirectStandardInput = true }; foreach (var a in arguments) start.ArgumentList.Add(a); return System.Diagnostics.Process.Start(start); }
            var cmd = Path.Combine(Environment.SystemDirectory, "cmd.exe");
            Says(Error(() => Updates.StartSetup(() => Run(path), TimeSpan.FromSeconds(1)).Wait()), "not started");
            Says(Error(() => Updates.StartSetup(() => Run(cmd, "/c", "exit 5"), TimeSpan.FromSeconds(20)).Wait()), "ended at once");
            System.Diagnostics.Process? waiting = null;
            try { Updates.StartSetup(() => { waiting = Run(cmd, "/k"); return System.Diagnostics.Process.GetProcessById(waiting!.Id); }, TimeSpan.FromMilliseconds(300)).Wait(); Require(!waiting!.HasExited, "a setup that waits goes on"); }
            finally { waiting?.Kill(); waiting?.Dispose(); }
        });
        Test("Installer script: a WebView2 key without its version value means not installed, and never stops the setup", () =>
        {
            var script = File.ReadAllText(Path.Combine(workspace, "scripts", "installer.ps1")).Replace("\r\n", "\n");
            var from = script.IndexOf("function Get-WebViewVersion {", StringComparison.Ordinal); var function = script[from..(script.IndexOf("\n}\n", from, StringComparison.Ordinal) + 3)];
            // Never the PC's own WebView2 keys: folders stand in for them (an item without a "pv" value, and no item at all).
            var empty = Path.Combine(root, "webview-key"); Directory.CreateDirectory(empty);
            var keys = System.Text.RegularExpressions.Regex.Matches(function, "'HK(LM|CU):[^']+'"); Require(keys.Count == 2, "two keys");
            var scratch = function.Replace(keys[0].Value, "'" + empty + "'").Replace(keys[1].Value, "'" + Path.Combine(root, "no-webview-key") + "'"); Require(!scratch.Contains("HKLM:") && !scratch.Contains("HKCU:"), "no registry key");
            string Run(string before)
            {
                var file = Path.Combine(root, "webview.ps1"); File.WriteAllText(file, "$ErrorActionPreference = 'Stop'\n" + before + scratch + "$found = Get-WebViewVersion\nWrite-Output \"found:$found.\"\n");
                var start = new ProcessStartInfo(Path.Combine(Environment.SystemDirectory, "WindowsPowerShell", "v1.0", "powershell.exe")) { UseShellExecute = false, CreateNoWindow = true, RedirectStandardOutput = true, RedirectStandardError = true };
                foreach (var argument in new[] { "-NoProfile", "-NonInteractive", "-ExecutionPolicy", "Bypass", "-File", file }) start.ArgumentList.Add(argument);
                using var process = Process.Start(start)!; var error = process.StandardError.ReadToEndAsync(); var output = process.StandardOutput.ReadToEnd(); process.WaitForExit();
                return (output + error.Result).Trim();
            }
            Require(Run("") == "found:.", Run(""));
            // A version is still found.
            Require(Run("function Get-ItemProperty { param($LiteralPath, $ErrorAction) [pscustomobject]@{ pv = '120.0.2210.91' } }\n") == "found:120.0.2210.91.", "the version");
        });
        Test("The embedded release key is an ECDSA P-256 public key (and no private key)", () =>
        {
            using var key = System.Security.Cryptography.ECDsa.Create(); key.ImportFromPem(Updates.PublicKeyPem);
            Require(key.KeySize == 256 && (key.ExportParameters(false).Curve.Oid is { } curve && (curve.Value == "1.2.840.10045.3.1.7" || curve.FriendlyName is "nistP256" or "ECDSA_P256")) && !Updates.PublicKeyPem.Contains("PRIVATE", StringComparison.Ordinal));
            Throws<System.Security.Cryptography.CryptographicException>(() => key.ExportParameters(true));
        });
        Test("A downloaded setup is kept only when its signature verifies; otherwise it is deleted", () =>
        {
            using var key = System.Security.Cryptography.ECDsa.Create(System.Security.Cryptography.ECCurve.NamedCurves.nistP256);
            var setup = Encoding.UTF8.GetBytes("MZ setup fixture"); var update = Updates.Select(ReleaseList(GitHubRelease("v0.5.7-preview")), "0.5.6-preview")! with { SetupBytes = setup.Length };
            var signature = Encoding.ASCII.GetBytes(Convert.ToBase64String(key.SignData(setup, System.Security.Cryptography.HashAlgorithmName.SHA256, System.Security.Cryptography.DSASignatureFormat.IeeeP1363FixedFieldConcatenation)));
            var handler = new UrlFixtureHandler(new() { [update.SetupUrl!] = setup, [update.SignatureUrl!] = signature });
            var downloads = Path.Combine(root, "updates/downloads");
            var updates = new Updates(Path.Combine(root, "updates/download-state"), handler, currentVersion: "0.5.6-preview", publicKeyPem: key.ExportSubjectPublicKeyInfoPem(), downloadRoot: downloads);
            var path = updates.Download(update).Result;
            Require(path == Path.GetFullPath(Path.Combine(downloads, "0.5.7-preview", "DcsControl-0.5.7-preview-Setup.exe")) && File.ReadAllBytes(path).SequenceEqual(setup) && updates.VerifyFile(path));
            File.WriteAllBytes(path, [.. setup, 0]); Require(!updates.VerifyFile(path), "a setup changed after the download is refused");
            // Signed with another key (or altered on the way): refused and nothing is left behind.
            var tampered = (byte[])setup.Clone(); tampered[3] ^= 1; handler.Answers[update.SetupUrl!] = tampered;
            var refused = false; try { updates.Download(update).Wait(); } catch (AggregateException e) when (e.InnerException is InvalidDataException) { refused = true; }
            Require(refused && Directory.GetFiles(downloads, "*", SearchOption.AllDirectories).Length == 0, "the refused setup and its signature are deleted");
            Require(Failure(new Updates(Path.Combine(root, "updates/download-state"), handler, downloadRoot: downloads).Download(update)) is InvalidDataException, "the embedded key refuses a setup signed with another key");
            // A release without a setup, or a size that does not match, never reaches the signature check.
            Require(Failure(updates.Download(update with { SetupUrl = null })) is InvalidOperationException);
            handler.Answers[update.SetupUrl!] = setup; Require(Failure(updates.Download(update with { SetupBytes = 5 })) is IOException);
            updates.CleanDownloads(); Require(!Directory.EnumerateFileSystemEntries(downloads).Any());
        });
        Test("The installer script ends a failure with its cause as the last line, which the setup's failure page shows", () =>
        {
            var cli = System.Reflection.Assembly.GetExecutingAssembly().GetCustomAttributes(typeof(System.Reflection.AssemblyMetadataAttribute), false)
                .Cast<System.Reflection.AssemblyMetadataAttribute>().FirstOrDefault(a => a.Key == "DcsVrCliPath")?.Value;
            var powershell = Path.Combine(Environment.SystemDirectory, "WindowsPowerShell", "v1.0", "powershell.exe");
            if (cli is null || !File.Exists(cli)) { Skip("the CLI built with the tests was not found (" + (cli ?? "no DcsVrCliPath") + ")"); return; }
            if (!File.Exists(powershell)) { Skip("Windows PowerShell was not found"); return; }
            // A release folder as the setup unpacks it, without its manifest: the program refuses it.
            var release = Path.Combine(root, "installer-script", "release"); var files = Directory.CreateDirectory(Path.Combine(release, "files")).FullName;
            foreach (var file in Directory.EnumerateFiles(Path.GetDirectoryName(cli)!)) File.Copy(file, Path.Combine(files, Path.GetFileName(file)));
            var script = Path.Combine(Directory.CreateDirectory(Path.Combine(files, "scripts")).FullName, "installer.ps1");
            File.Copy(Path.Combine(workspace, "scripts", "installer.ps1"), script);
            // As the setup runs it: no window, output and errors appended to one log, whose last line is shown.
            (int Code, string[] Lines) Run(string name, string destination)
            {
                var log = Path.Combine(root, "installer-script", name + ".log");
                var start = new ProcessStartInfo(Path.Combine(Environment.SystemDirectory, "cmd.exe")) { UseShellExecute = false, CreateNoWindow = true,
                    Arguments = $"/d /s /c \"\"{powershell}\" -NoProfile -NonInteractive -ExecutionPolicy Bypass -File \"{script}\" -Action Verify -Destination \"{destination}\" -NoShortcut > \"{log}\" 2>&1\"" };
                using var process = Process.Start(start)!;
                if (!process.WaitForExit(120000)) { process.Kill(true); throw new Exception("the installer script timed out"); }
                return (process.ExitCode, [.. File.ReadAllLines(log).Select(l => l.TrimEnd()).Where(l => l.Length > 0)]);
            }
            bool Plain(string[] lines) => lines.Length > 0 && !lines.Any(l => l.Contains("FullyQualifiedErrorId") || l.Contains("CategoryInfo") || l.TrimStart().StartsWith("+ ") || l.StartsWith("At "));
            // The program fails: its own message stays last.
            var direct = new ProcessStartInfo(Path.Combine(files, Path.GetFileName(cli))) { UseShellExecute = false, RedirectStandardError = true, RedirectStandardOutput = true, CreateNoWindow = true };
            foreach (var argument in new[] { "app-verify", "--source", release, "--destination", Path.Combine(root, "installer-script", "installed") }) direct.ArgumentList.Add(argument);
            string cause;
            using (var process = Process.Start(direct)!) { var error = process.StandardError.ReadToEndAsync(); process.StandardOutput.ReadToEnd(); Require(process.WaitForExit(120000) && process.ExitCode != 0); cause = error.Result.Trim(); }
            var refused = Run("refused", Path.Combine(root, "installer-script", "installed"));
            Require(cause.Length > 0 && !cause.Contains('\n') && refused.Code == 1 && Plain(refused.Lines) && refused.Lines[^1] == cause, cause + " / " + string.Join(" | ", refused.Lines));
            // The script itself fails (here a folder name Windows refuses): the cause, not PowerShell's error report.
            var thrown = Run("thrown", @"C:\dcs<control");
            Require(thrown.Code == 1 && Plain(thrown.Lines) && thrown.Lines[^1].Contains("path", StringComparison.OrdinalIgnoreCase), string.Join(" | ", thrown.Lines));
            Require(!Directory.Exists(Path.Combine(root, "installer-script", "installed")), "nothing was installed");
        });
        Test("The setup's failure page says this version is installed only after the program's own line", () =>
        {
            var cli = System.Reflection.Assembly.GetExecutingAssembly().GetCustomAttributes(typeof(System.Reflection.AssemblyMetadataAttribute), false)
                .Cast<System.Reflection.AssemblyMetadataAttribute>().FirstOrDefault(a => a.Key == "DcsVrCliPath")?.Value;
            if (cli is null || !File.Exists(cli)) { Skip("the CLI built with the tests was not found (" + (cli ?? "no DcsVrCliPath") + ")"); return; }
            // What the setup looks for in its log before it says "installed, but its shortcuts ... may be missing".
            var setup = File.ReadAllText(Path.Combine(workspace, "native", "setup", "setup.cpp"));
            var declared = System.Text.RegularExpressions.Regex.Match(setup, "constexpr char kPlacedLine\\[\\] = \"([^\"]+)\";");
            Require(declared.Success && setup.Contains("ReadBytes(g_log, 1 << 16).find(kPlacedLine)"), "the setup decides by the program's line in this run's log");
            var line = declared.Groups[1].Value;
            (int Code, string Output, string Error) Install(string release, string destination)
            {
                var start = new ProcessStartInfo(cli) { UseShellExecute = false, RedirectStandardError = true, RedirectStandardOutput = true, CreateNoWindow = true };
                foreach (var argument in new[] { "app-install", "--source", release, "--destination", destination }) start.ArgumentList.Add(argument);
                using var process = Process.Start(start)!;
                var error = process.StandardError.ReadToEndAsync(); var output = process.StandardOutput.ReadToEnd();
                if (!process.WaitForExit(120000)) { process.Kill(true); throw new Exception("app-install timed out"); }
                return (process.ExitCode, output, error.Result);
            }
            var release = ReleaseFixture("placed-line", "9.9.9", "one"); var destination = Path.Combine(root, "placed-line-installed");
            var first = Install(release, destination);
            Require(first.Code == 0 && first.Output.Contains(line), "the program says when the files are in place: " + first.Output + first.Error);
            // The same version again over a file changed since: refused before anything is written. The ledger already names
            // this version, and the line is not there.
            File.AppendAllText(Path.Combine(destination, "readme.txt"), "edited");
            var refused = Install(release, destination);
            Require(refused.Code == 1 && !refused.Output.Contains(line) && !refused.Error.Contains(line) && refused.Error.Contains("Modified or missing application file retained")
                && File.ReadAllText(Path.Combine(destination, "installation.json")).Contains("9.9.9"), refused.Output + refused.Error);
        });
        Test("A setup that was ended leaves its unpacked package in the temporary folder: old ones are removed, nothing else", () =>
        {
            var temp = Path.Combine(root, "updates/setup-leftovers"); var now = new DateTimeOffset(2026, 11, 16, 12, 0, 0, TimeSpan.Zero);
            string Folder(string name, TimeSpan age)
            {
                var folder = Directory.CreateDirectory(Path.Combine(temp, name)).FullName;
                File.WriteAllText(Path.Combine(Directory.CreateDirectory(Path.Combine(folder, "package", "files")).FullName, "DcsVr.Cli.exe"), "payload");
                File.SetAttributes(Path.Combine(folder, "package", "files", "DcsVr.Cli.exe"), FileAttributes.ReadOnly);
                var at = (now - age).UtcDateTime; Directory.SetCreationTimeUtc(folder, at); Directory.SetLastWriteTimeUtc(folder, at);
                return folder;
            }
            var stale = Folder("DcsControl-Setup-4242-987654321", TimeSpan.FromDays(3));
            var running = Folder("DcsControl-Setup-4243-987654999", TimeSpan.FromMinutes(5));
            var almost = Folder("DcsControl-Setup-4244-1", Updates.SetupLeftoverAge - TimeSpan.FromMinutes(1));
            var other = new[] { Folder("DcsControl-Setup-notes", TimeSpan.FromDays(30)), Folder("DcsControl-Setup-1-2-copy", TimeSpan.FromDays(30)), Folder("DcsControl-update", TimeSpan.FromDays(30)), Folder("DcsControl-Uninstall-1-2", TimeSpan.FromDays(30)) };
            var log = Path.Combine(temp, "DcsControl-Setup.log"); File.WriteAllText(log, "log"); File.SetLastWriteTimeUtc(log, (now - TimeSpan.FromDays(30)).UtcDateTime);
            var updates = new Updates(Path.Combine(root, "updates/setup-leftovers-state"), clock: () => now, downloadRoot: Path.Combine(temp, "DcsControl-update"));
            Require(updates.CleanSetupLeftovers(temp) == 1 && !Directory.Exists(stale), "the old working folder goes, read-only files included");
            Require(Directory.Exists(running) && Directory.Exists(almost), "a setup that may still be running is left alone");
            Require(other.All(Directory.Exists) && File.Exists(log), "only folders with a setup's own name");
            Require(updates.CleanSetupLeftovers(temp) == 0 && updates.CleanSetupLeftovers(Path.Combine(temp, "missing")) == 0);
        });
        Test("An installation records the version it replaced and copies that version's settings; a reinstall, a first install and a scratch install do not", () =>
        {
            var six = ReleaseFixture("rollback-record-6", "0.6.6-preview", "six"); var seven = ReleaseFixture("rollback-record-7", "0.6.7-preview", "seven");
            var target = Path.Combine(root, "rollback/record/app"); var installer = new ApplicationInstaller(target);
            var state = RollbackState("record", "draft-6", ("Day.json", "day-6"), ("active.txt", "Day"));
            installer.Install(six, stateRoot: state);
            Require(new Rollback(state, target, "0.6.6-preview").Recorded is null && !Directory.Exists(Path.Combine(state, "versions")) && installer.InstalledVersion() == "0.6.6-preview", "a first install replaced nothing");
            Require(new Rollback(state, target, "0.6.6-preview").Target() is { Version: null, Reason: null }, "nothing on record: the previous release is looked up when asked");
            installer.Install(seven, stateRoot: state);
            var record = new Rollback(state, target, "0.6.7-preview").Recorded;
            Require(record is { Version: "0.6.6-preview", ReplacedBy: "0.6.7-preview" } && File.Exists(Path.Combine(target, ".installer", "previous.json")), "the update records what it replaced");
            Require(StateText(state, "versions/0.6.6-preview/draft.json") == "draft-6" && StateText(state, "versions/0.6.6-preview/presets/Day.json") == "day-6" && StateText(state, "versions/0.6.6-preview/presets/active.txt") == "Day", "the settings as 0.6.6 left them");
            Require(StateText(state, "draft.json") == "draft-6" && new Rollback(state, target, "0.6.7-preview").HasSnapshot("0.6.6-preview") && new Rollback(state, target, "0.6.7-preview").SetAside() is null, "the state itself is untouched; nothing is set aside");
            File.WriteAllText(Path.Combine(state, "draft.json"), "draft-7");
            installer.Install(seven, stateRoot: state);
            Require(new Rollback(state, target, "0.6.7-preview").Recorded == record && StateText(state, "versions/0.6.6-preview/draft.json") == "draft-6", "a reinstall of the same version changes neither");
            // A test installation (no state folder given) records the version, never copies settings.
            var scratch = Path.Combine(root, "rollback/record/scratch"); var other = RollbackState("record-scratch", "mine");
            new ApplicationInstaller(scratch).Install(six); new ApplicationInstaller(scratch).Install(seven);
            Require(new Rollback(other, scratch, "0.6.7-preview").Target().Version == "0.6.6-preview" && !Directory.Exists(Path.Combine(other, "versions")) && !new ApplicationInstaller(scratch).IsRegistered(), "a scratch folder is not the pilot's installation");
            Require(installer.Uninstall().Complete && !File.Exists(Rollback.RecordPath(target)), "uninstall removes the record");
        });
        Test("One step back: the earlier files and the settings copy return, newer settings are kept aside and presets come back with the next update", () =>
        {
            var six = ReleaseFixture("rollback-back-6", "0.6.6-preview", "six"); var seven = ReleaseFixture("rollback-back-7", "0.6.7-preview", "seven");
            var target = Path.Combine(root, "rollback/back/app"); var installer = new ApplicationInstaller(target);
            var state = RollbackState("back", "draft-6", ("Day.json", "day-6"), ("active.txt", "Day"));
            var settings = new AppSettingsStore(state); var now = new DateTimeOffset(2026, 11, 15, 12, 0, 0, TimeSpan.Zero);
            installer.Install(six, stateRoot: state); installer.Install(seven, stateRoot: state);
            // 0.6.7 in use: a draft with a setting 0.6.6 refuses, a changed preset, a new one, another active preset.
            File.WriteAllText(Path.Combine(state, "draft.json"), "draft-7 headsetPanelPosition"); File.WriteAllText(Path.Combine(state, "presets", "Day.json"), "day-7");
            File.WriteAllText(Path.Combine(state, "presets", "Night.json"), "night-7"); File.WriteAllText(Path.Combine(state, "presets", "active.txt"), "Night");
            settings.Save(new(true, "0.6.7-preview"));
            var rollback = new Rollback(state, target, "0.6.7-preview", () => now.AddDays(400));
            Require(rollback.Target() is { Version: "0.6.6-preview", Reason: null }, "one step back is the recorded version");
            var pending = rollback.Prepare("0.6.6-preview", settings);
            Require(StateText(state, "draft.json") == "draft-6" && StateText(state, "presets/Day.json") == "day-6" && StateText(state, "presets/active.txt") == "Day" && StateText(state, "presets/Night.json") is null, "0.6.6 gets the state it can read");
            var aside = Path.Combine(state, "versions", "0.6.7-preview");
            Require(pending.SetAside == "0.6.7-preview" && StateText(aside, "draft.json") == "draft-7 headsetPanelPosition" && StateText(aside, "presets/Day.json") == "day-7" && StateText(aside, "presets/Night.json") == "night-7" && StateText(aside, "presets/active.txt") == "Night", "the newer settings are kept aside, whole");
            Require(settings.Load() is { SkippedVersion: "0.6.7-preview", LastSeenVersion: "0.6.6-preview", CheckForUpdates: true }, "the version left is remembered; What's new of the earlier one stays closed");
            Require(new Updates(state, currentVersion: "0.6.6-preview", clock: () => now.AddDays(400).AddHours(1)).Cached() is { Update: null, Error: null }, "the earlier build finds a fresh check: quiet for its 6 hours");
            // The earlier version's setup runs its installer over this installation (the installer is unchanged since 0.6.3).
            installer.Install(six);
            Require(File.ReadAllText(Path.Combine(target, "app.bin")) == "six" && installer.InstalledVersion() == "0.6.6-preview" && Journals(installer) == 1 && Backups(installer) == 0, "the previous files are back");
            var earlier = new Rollback(state, target, "0.6.6-preview", () => now.AddDays(401));
            Require(earlier.Reconcile(settings) is { Undone: false, ReturnedPresets.Count: 0 } && StateText(state, "draft.json") == "draft-6" && StateText(state, "presets/Night.json") is null && settings.Load().SkippedVersion == "0.6.7-preview", "the earlier version keeps its state; newer presets stay aside");
            Require(earlier.Target() is { Version: null, Reason: { } why } && why.Contains("already went back") && earlier.SetAside()?.Version == "0.6.7-preview" && earlier.SetAside()?.Folder == Path.GetFullPath(aside), "one step only, and the kept settings are findable");
            // Flying on 0.6.6, then the update again: what was changed meanwhile wins, presets saved in 0.6.7 return.
            File.WriteAllText(Path.Combine(state, "presets", "Day.json"), "day-6b");
            installer.Install(seven, stateRoot: state);
            var again = new Rollback(state, target, "0.6.7-preview", () => now.AddDays(402));
            var reconciled = again.Reconcile(settings);
            Require(!reconciled.Undone && reconciled.ReturnedPresets.SequenceEqual(["Night"]) && StateText(state, "presets/Night.json") == "night-7" && StateText(state, "presets/Day.json") == "day-6b" && StateText(state, "draft.json") == "draft-6", "presets saved since return; nothing is overwritten");
            Require(settings.Load().SkippedVersion is null && again.Reconcile(settings).ReturnedPresets.Count == 0 && again.SetAside() is null && StateText(aside, "draft.json") == "draft-7 headsetPanelPosition", "returned once; the set-aside copy stays");
            Require(StateText(state, "versions/0.6.6-preview/presets/Day.json") == "day-6b" && again.Target().Version == "0.6.6-preview", "the copy of 0.6.6's settings is the newest one");
            // A later update copies 0.6.7's settings again: the copy set aside is renamed, never deleted.
            Rollback.Snapshot(state, "0.6.7-preview", setAside: false, now.AddDays(403));
            var keptFolders = Directory.GetDirectories(Path.Combine(state, "versions"), "0.6.7-preview kept *");
            Require(keptFolders.Length == 1 && StateText(keptFolders[0], "draft.json") == "draft-7 headsetPanelPosition" && StateText(aside, "draft.json") == "draft-6", "set-aside settings survive later copies");
        });
        Test("A going back that did not happen is undone at the next start; without a settings copy the earlier version starts from its defaults", () =>
        {
            var six = ReleaseFixture("rollback-undo-6", "0.6.6-preview", "six"); var seven = ReleaseFixture("rollback-undo-7", "0.6.7-preview", "seven");
            var target = Path.Combine(root, "rollback/undo/app"); var installer = new ApplicationInstaller(target);
            var state = RollbackState("undo", "draft-6", ("Day.json", "day-6"));
            var settings = new AppSettingsStore(state);
            installer.Install(six, stateRoot: state); installer.Install(seven, stateRoot: state);
            File.WriteAllText(Path.Combine(state, "draft.json"), "draft-7"); File.WriteAllText(Path.Combine(state, "presets", "Night.json"), "night-7");
            settings.Save(new(false, "0.6.7-preview")); File.WriteAllText(Path.Combine(state, "updates.json"), "{}");
            // A settings file that cannot be read now (held by another program): nothing moves. A damaged one is set aside
            // and the going back goes on from the defaults (StateAuditTests).
            using (new FileStream(settings.Path, FileMode.Open, FileAccess.Read, FileShare.None))
                Throws<IOException>(() => new Rollback(state, target, "0.6.7-preview").Prepare("0.6.6-preview", settings));
            Require(StateText(state, "draft.json") == "draft-7" && !Directory.Exists(Path.Combine(state, "versions", "0.6.7-preview")), "refused before anything moved");
            var rollback = new Rollback(state, target, "0.6.7-preview");
            rollback.Prepare("0.6.6-preview", settings);
            Require(StateText(state, "draft.json") == "draft-6" && StateText(state, "presets/Night.json") is null);
            // An unzipped copy of 0.6.7 started meanwhile is not the installation that is going back: it leaves everything.
            Require(new Rollback(state, null, "0.6.7-preview").Reconcile(settings) is { Undone: false } && StateText(state, "draft.json") == "draft-6" && File.Exists(Path.Combine(state, "versions", "going-back.json"))
                && settings.Load().SkippedVersion == "0.6.7-preview" && StateText(state, "versions/0.6.7-preview/presets/Night.json") == "night-7", "an unzipped copy does not undo the installation's going back");
            // The setup failed or was closed: 0.6.7 starts again, nothing was installed since.
            Require(new Rollback(state, target, "0.6.7-preview").Reconcile(settings) is { Undone: true } && StateText(state, "draft.json") == "draft-7" && StateText(state, "presets/Night.json") == "night-7" && StateText(state, "presets/Day.json") == "day-6", "the settings are back as they were");
            Require(settings.Load() == new AppSettings(false, "0.6.7-preview") && !Directory.Exists(Path.Combine(state, "versions", "0.6.7-preview")) && !File.Exists(Path.Combine(state, "versions", "going-back.json")) && !File.Exists(Path.Combine(state, "updates.json")), "no skipped version, nothing left aside");
            Require(new Rollback(state, target, "0.6.7-preview").Reconcile(settings) is { Undone: false, ReturnedPresets.Count: 0 } && StateText(state, "versions/0.6.6-preview/draft.json") == "draft-6", "the next start changes nothing; the copy for going back is still there");
            // No copy of the earlier version's settings (installed before this feature, or outside the pilot's installation).
            Directory.Delete(Path.Combine(state, "versions", "0.6.6-preview"), true);
            Require(!rollback.HasSnapshot("0.6.6-preview"));
            var fresh = rollback.Prepare("0.6.6-preview", settings);
            Require(StateText(state, "draft.json") is null && Directory.GetFiles(Path.Combine(state, "presets")).Length == 0 && StateText(state, "versions/0.6.7-preview/presets/Night.json") == "night-7", "defaults for the earlier version, everything kept aside");
            rollback.Undo(fresh, settings);
            Require(StateText(state, "draft.json") == "draft-7" && StateText(state, "presets/Night.json") == "night-7" && settings.Load().SkippedVersion is null, "undone right away when the setup cannot start");
        });
        Test("Going back, then uninstalling and installing the newer version afresh: what the earlier version saved is kept, its presets return", () =>
        {
            var six = ReleaseFixture("rollback-fresh-6", "0.6.6-preview", "six"); var seven = ReleaseFixture("rollback-fresh-7", "0.6.7-preview", "seven");
            var target = Path.Combine(root, "rollback/fresh/app"); var installer = new ApplicationInstaller(target);
            var state = RollbackState("fresh", "draft-6", ("Day.json", "day-6")); var settings = new AppSettingsStore(state);
            installer.Install(six, stateRoot: state); installer.Install(seven, stateRoot: state);
            File.WriteAllText(Path.Combine(state, "draft.json"), "draft-7"); File.WriteAllText(Path.Combine(state, "presets", "Night.json"), "night-7"); settings.Save(new(false, "0.6.7-preview"));
            var went = new DateTimeOffset(2026, 11, 20, 10, 0, 0, TimeSpan.Zero);
            new Rollback(state, target, "0.6.7-preview", () => went).Prepare("0.6.6-preview", settings);
            // 0.6.6 runs for a while, then is uninstalled and 0.6.7 installed afresh: nothing says an installation replaced it
            // (0.6.6's setup knows nothing about going back, so it leaves the note of it where it is).
            installer.Install(six);
            File.WriteAllText(Path.Combine(state, "draft.json"), "draft-6b"); File.WriteAllText(Path.Combine(state, "presets", "Dusk.json"), "dusk-6");
            Require(installer.Uninstall().Complete); installer.Install(seven, stateRoot: state);
            Require(new Rollback(state, target, "0.6.7-preview").Recorded is null, "a first installation has no note");
            var back = new Rollback(state, target, "0.6.7-preview", () => went.AddDays(3));
            Require(back.Reconcile(settings) is { Undone: true } && StateText(state, "draft.json") == "draft-7" && StateText(state, "presets/Night.json") == "night-7", "0.6.7's own settings are back");
            var kept = Directory.GetDirectories(Path.Combine(state, "versions"), "0.6.6-preview kept *").Single();
            Require(File.ReadAllText(Path.Combine(kept, "draft.json")) == "draft-6b" && File.ReadAllText(Path.Combine(kept, "presets", "Dusk.json")) == "dusk-6" && !File.Exists(Path.Combine(kept, "presets", "Day.json")), "what 0.6.6 saved since is kept, and only that");
            Require(back.Reconcile(settings) is { Undone: false } again && again.ReturnedPresets.SequenceEqual(["Dusk"]) && StateText(state, "presets/Dusk.json") == "dusk-6" && StateText(state, "draft.json") == "draft-7", "its new preset returns at the next start; nothing is overwritten");
        });
        Test("Updating again after going back never undoes it, even when the installer's note could not be written", () =>
        {
            var six = ReleaseFixture("rollback-again-6", "0.6.6-preview", "six"); var seven = ReleaseFixture("rollback-again-7", "0.6.7-preview", "seven");
            var target = Path.Combine(root, "rollback/again/app"); var installer = new ApplicationInstaller(target);
            var state = RollbackState("again", "draft-6", ("Day.json", "day-6")); var settings = new AppSettingsStore(state);
            installer.Install(six, stateRoot: state); installer.Install(seven, stateRoot: state);
            File.WriteAllText(Path.Combine(state, "draft.json"), "draft-7"); settings.Save(new(false, "0.6.7-preview"));
            new Rollback(state, target, "0.6.7-preview").Prepare("0.6.6-preview", settings);
            // 0.6.6's own setup (it leaves the note of the going back), a flight's worth of edits, then the update again.
            installer.Install(six);
            File.WriteAllText(Path.Combine(state, "draft.json"), "draft-6b"); File.WriteAllText(Path.Combine(state, "presets", "Dusk.json"), "dusk-6");
            Require(File.Exists(Path.Combine(state, "versions", "going-back.json")));
            installer.Install(seven, stateRoot: state);
            Require(!File.Exists(Path.Combine(state, "versions", "going-back.json")), "the install that changed the version ends the going back");
            // The note of what was replaced was not written (a full disk, a scanner holding the folder).
            File.Delete(Rollback.RecordPath(target));
            Require(new Rollback(state, target, "0.6.7-preview").Reconcile(settings) is { Undone: false } && StateText(state, "draft.json") == "draft-6b" && StateText(state, "presets/Dusk.json") == "dusk-6", "the draft and the preset saved since stay");
            // A reinstall of the same version changes nothing about a going back that is pending.
            new Rollback(state, target, "0.6.7-preview").Prepare("0.6.6-preview", settings);
            installer.Install(seven, stateRoot: state);
            Require(File.Exists(Path.Combine(state, "versions", "going-back.json")), "same version: the going back is still to be decided at the next start");
        });
        Test("A going back is not decided while the installation is unfinished (the setup was ended while it wrote files)", () =>
        {
            var six = ReleaseFixture("rollback-unfinished-6", "0.6.6-preview", "six"); var seven = ReleaseFixture("rollback-unfinished-7", "0.6.7-preview", "seven");
            var target = Path.Combine(root, "rollback/unfinished/app"); var installer = new ApplicationInstaller(target);
            var state = RollbackState("unfinished", "draft-6", ("Day.json", "day-6")); var settings = new AppSettingsStore(state);
            installer.Install(six, stateRoot: state); var journal = installer.Install(seven, stateRoot: state);
            File.WriteAllText(Path.Combine(state, "draft.json"), "draft-7"); File.WriteAllText(Path.Combine(state, "presets", "Night.json"), "night-7"); settings.Save(new(false, "0.6.7-preview"));
            new Rollback(state, target, "0.6.7-preview").Prepare("0.6.6-preview", settings);
            // The earlier setup was ended while writing: the managed code that starts is still 0.6.7, on a journal left open.
            AtomicFile.WriteText(Path.Combine(installer.Transactions.StateDirectory, journal.Id, "journal.json"), JsonData.Serialize(journal with { Status = "applying" }));
            Require(new Rollback(state, target, "0.6.7-preview").Reconcile(settings) is { Undone: false, ReturnedPresets.Count: 0 }, "Start anyway decides nothing");
            Require(StateText(state, "draft.json") == "draft-6" && StateText(state, "versions/0.6.7-preview/presets/Night.json") == "night-7" && File.Exists(Path.Combine(state, "versions", "going-back.json")) && settings.Load().SkippedVersion == "0.6.7-preview", "the earlier version's settings stay in place, the copy set aside is kept");
            // A setup ran again and finished (here: the journal is whole again): the next start decides as always.
            AtomicFile.WriteText(Path.Combine(installer.Transactions.StateDirectory, journal.Id, "journal.json"), JsonData.Serialize(journal));
            Require(new Rollback(state, target, "0.6.7-preview").Reconcile(settings) is { Undone: true } && StateText(state, "draft.json") == "draft-7" && StateText(state, "presets/Night.json") == "night-7", "still 0.6.7 and nothing installed since: undone");
        });
        Test("Go back is refused with the reason when there is nothing to go back to", () =>
        {
            var state = RollbackState("nothing", "draft"); var install = Path.Combine(root, "rollback/nothing/app");
            Require(new Rollback(state, null, "0.6.7-preview").Target() is { Version: null, Reason: { } portable } && portable.Contains("not installed"), "an unzipped copy replaced nothing");
            Require(new Rollback(state, install, "0.6.7-preview").Target() is { Version: null, Reason: null }, "nothing on record");
            Rollback.Record(install, "0.6.2-preview", "0.6.7-preview", DateTimeOffset.UtcNow);
            Require(new Rollback(state, install, "0.6.7-preview").Target() is { Version: null, Reason: { } old } && old.Contains("too old") && old.Contains("0.6.2"), "an installer that cannot read this installation's journal");
            Rollback.Record(install, "0.6.3-preview", "0.6.7-preview", DateTimeOffset.UtcNow);
            Require(new Rollback(state, install, "0.6.7-preview").Target().Version == "0.6.3-preview", "0.6.3 is the oldest");
            Rollback.Record(install, "0.6.8-preview", "0.6.7-preview", DateTimeOffset.UtcNow);
            Require(new Rollback(state, install, "0.6.7-preview").Target() is { Version: null, Reason: { } newer } && newer.Contains("already went back"), "what was replaced is newer: this is the step back");
            var recorded = File.ReadAllText(Rollback.RecordPath(install));
            Rollback.Record(install, "0.6.7-preview", "0.6.7-preview", DateTimeOffset.UtcNow); Rollback.Record(install, "garbage", "0.6.7-preview", DateTimeOffset.UtcNow);
            Require(File.ReadAllText(Rollback.RecordPath(install)) == recorded, "the same version and a malformed one are not recorded");
            File.WriteAllText(Rollback.RecordPath(install), "{ damaged"); Require(new Rollback(state, install, "0.6.7-preview").Target() is { Version: null, Reason: null }, "a damaged record is no record");
        });
        Test("The earlier version's setup: kept from its update and verified again, or found on GitHub; a corrupt or unsigned one is refused", () =>
        {
            using var key = System.Security.Cryptography.ECDsa.Create(System.Security.Cryptography.ECCurve.NamedCurves.nistP256);
            byte[] Sign(byte[] data) => Encoding.ASCII.GetBytes(Convert.ToBase64String(key.SignData(data, System.Security.Cryptography.HashAlgorithmName.SHA256, System.Security.Cryptography.DSASignatureFormat.IeeeP1363FixedFieldConcatenation)));
            var state = Path.Combine(root, "rollback/setups/state"); var downloads = Path.Combine(root, "rollback/setups/downloads"); var pem = key.ExportSubjectPublicKeyInfoPem();
            void Downloaded(string version, byte[] setup, byte[] signature)
            {
                var folder = Path.Combine(downloads, version); Directory.CreateDirectory(folder);
                File.WriteAllBytes(Path.Combine(folder, $"DcsControl-{version}-Setup.exe"), setup); File.WriteAllBytes(Path.Combine(folder, $"DcsControl-{version}-Setup.exe.sig"), signature);
            }
            var seven = Encoding.UTF8.GetBytes("MZ setup 0.6.7"); var eight = Encoding.UTF8.GetBytes("MZ setup 0.6.8");
            // 0.6.7's first start: the setup it was installed from is kept; a download that does not verify is not.
            Downloaded("0.6.7-preview", seven, Sign(seven));
            var onSeven = new Updates(state, currentVersion: "0.6.7-preview", publicKeyPem: pem, downloadRoot: downloads);
            Require(onSeven.KeptSetup("0.6.7-preview") is null && !onSeven.HasKeptSetup("0.6.7-preview"));
            onSeven.KeepSetups(null, false); onSeven.CleanDownloads();
            var kept = onSeven.KeptSetup("0.6.7-preview");
            Require(kept == Path.Combine(onSeven.SetupsRoot, "0.6.7-preview", "DcsControl-0.6.7-preview-Setup.exe") && File.ReadAllBytes(kept!).SequenceEqual(seven) && !Directory.Exists(Path.Combine(downloads, "0.6.7-preview")), "kept in the state folder, the download folder is cleaned as before");
            Downloaded("0.6.8-preview", eight, Sign(seven));
            var onEight = new Updates(state, currentVersion: "0.6.8-preview", publicKeyPem: pem, downloadRoot: downloads);
            onEight.KeepSetups("0.6.7-preview", keepPrevious: true);
            Require(!onEight.HasKeptSetup("0.6.8-preview") && onEight.KeptSetup("0.6.7-preview") == kept, "an unverified setup is never kept; the previous version's stays");
            // The embedded release key refuses a setup signed with another key.
            Require(new Updates(state, currentVersion: "0.6.8-preview", downloadRoot: downloads).KeptSetup("0.6.7-preview") is null && !Directory.Exists(Path.Combine(onEight.SetupsRoot, "0.6.7-preview")), "a kept setup that does not verify is deleted, not started");
            Downloaded("0.6.7-preview", seven, Sign(seven)); onSeven.KeepSetups(null, false);
            File.WriteAllBytes(kept!, [.. seven, 0]);
            Require(onEight.KeptSetup("0.6.7-preview") is null && !onEight.HasKeptSetup("0.6.7-preview"), "a kept setup changed on disk is refused and removed");
            Downloaded("0.6.7-preview", seven, Sign(seven)); onSeven.KeepSetups(null, false); Require(onEight.HasKeptSetup("0.6.7-preview"));
            // Overnight review 2026-12-01: a kept setup that cannot be read right now (an antivirus scan holding it) is not deleted.
            using (File.Open(kept!, FileMode.Open, FileAccess.Read, FileShare.None))
                Require(onEight.KeptSetup("0.6.7-preview") is null && onEight.HasKeptSetup("0.6.7-preview"), "a kept setup held open elsewhere is kept for later");
            Require(onEight.KeptSetup("0.6.7-preview") == kept, "and verifies again once it is free");
            onEight.KeepSetups("0.6.7-preview", keepPrevious: false); Require(!onEight.HasKeptSetup("0.6.7-preview"), "after a month the previous setup goes; going back downloads it");
            onEight.CleanDownloads();
            // GitHub: the exact version on record, else the highest older release this version can go back to.
            var list = ReleaseList(GitHubRelease("v0.6.9-preview"), GitHubRelease("v0.6.8-preview"), GitHubRelease("v0.6.7-preview"), GitHubRelease("v0.6.6-preview", draft: true), GitHubRelease("v0.6.5-preview"),
                GitHubRelease("v0.6.4-preview", assets: false), GitHubRelease("v0.6.2-preview"), GitHubRelease("nightly"));
            Require(Updates.SelectOlder(list, "0.6.8-preview")?.Version == "0.6.7-preview" && Updates.SelectOlder(list, "0.6.7-preview")?.Version == "0.6.5-preview", "the highest older release; never a draft, the same or a newer one");
            Require(Updates.SelectOlder(list, "0.6.8-preview", "0.6.5-preview") is { Version: "0.6.5-preview", CanInstall: true } && Updates.SelectOlder(list, "0.6.8-preview", "0.6.6-preview") is null && Updates.SelectOlder(list, "0.6.8-preview", "0.6.9-preview") is null, "the exact version on record or nothing");
            Require(Updates.SelectOlder(list, "0.6.8-preview", "0.6.2-preview") is null && Updates.SelectOlder(list, "0.6.3-preview") is null && Updates.SelectOlder(list, "0.6.8-preview", "garbage") is null, "nothing older than 0.6.3");
            var release = Updates.SelectOlder(list, "0.6.8-preview")! with { SetupBytes = seven.Length };
            var handler = new UrlFixtureHandler(new() { [Updates.ReleasesUrl] = Encoding.UTF8.GetBytes(list), [release.SetupUrl!] = seven, [release.SignatureUrl!] = Sign(seven) });
            var online = new Updates(state, handler, currentVersion: "0.6.8-preview", publicKeyPem: pem, downloadRoot: downloads);
            Require(online.Earlier("0.6.7-preview").Result.Version == "0.6.7-preview" && online.Earlier(null).Result.Version == "0.6.7-preview");
            var path = online.Download(release).Result; Require(online.VerifyFile(path) && path.Contains("0.6.7-preview"), "the earlier setup comes through the same signed download");
            var tampered = (byte[])seven.Clone(); tampered[3] ^= 1; handler.Answers[release.SetupUrl!] = tampered;
            Require(Failure(online.Download(release)) is InvalidDataException && Directory.GetFiles(downloads, "*", SearchOption.AllDirectories).Length == 0, "a corrupt package is refused and deleted");
            handler.Answers[release.SetupUrl!] = seven; handler.Answers[release.SignatureUrl!] = Sign(eight);
            Require(Failure(online.Download(release)) is InvalidDataException, "a package with another file's signature is refused");
            Require(Failure(online.Earlier("0.6.4-preview")) is InvalidOperationException { Message: var unsigned } && unsigned.Contains("no signed setup"), "a release without a signed setup cannot be put back");
            Require(Failure(online.Earlier("0.6.6-preview")) is InvalidOperationException { Message: var missing } && missing.Contains("not among the latest releases"));
            handler.Offline = true; Require(Failure(online.Earlier("0.6.7-preview")) is InvalidOperationException { Message: var unreachable } && unreachable.Contains("GitHub could not be reached"));
        });
        Test("After going back, the check at start does not offer the version just left; newer ones and Check now do", () =>
        {
            var now = new DateTimeOffset(2026, 11, 15, 12, 0, 0, TimeSpan.Zero);
            UpdateCheck Found(string tag) => new(now, "0.6.6-preview", Updates.Select(ReleaseList(GitHubRelease(tag)), "0.6.6-preview"), null);
            Require(Updates.Announced(Found("v0.6.7-preview"), "0.6.7-preview", asked: false) is { Update: null, Error: null }, "no nag for the version just left");
            Require(Updates.Announced(Found("v0.6.7-preview"), "0.6.7-preview", asked: true).Update?.Version == "0.6.7-preview", "Check now shows it");
            Require(Updates.Announced(Found("v0.6.8-preview"), "0.6.7-preview", asked: false).Update?.Version == "0.6.8-preview" && Updates.Announced(Found("v0.6.7"), "0.6.7-preview", asked: false).Update?.Version == "0.6.7", "anything newer is offered");
            Require(Updates.Announced(Found("v0.6.7-preview"), null, asked: false).Update is not null && Updates.Announced(Found("v0.6.7-preview"), "garbage", asked: false).Update is not null && Updates.Announced(new(now, "0.6.6-preview", null, "offline"), "0.6.7-preview", false).Error == "offline");
            var store = new AppSettingsStore(Path.Combine(root, "rollback/skipped"));
            store.Save(new(true, "0.6.6-preview", SkippedVersion: "0.6.7-preview")); Require(store.Load().SkippedVersion == "0.6.7-preview" && !store.TakeSupport(now) && store.Load().SkippedVersion == "0.6.7-preview", "saved and kept by the other settings");
            AtomicFile.WriteText(store.Path, "{\"checkForUpdates\":true,\"skippedVersion\":7}"); Require(store.Load().SkippedVersion is null);
        });
        Test("The installer's journal keeps the format 0.6.3 reads: going back runs an earlier setup over this installation", () =>
        {
            // An earlier build reads journals strictly (an unknown property is an error). A property added here breaks Go back
            // for every version before the change: raise Rollback.Oldest with it.
            var installer = new ApplicationInstaller(Path.Combine(root, "rollback/journal/app")); installer.Install(ReleaseFixture("rollback-journal", "0.6.7-preview", "seven"));
            using var journal = System.Text.Json.JsonDocument.Parse(File.ReadAllText(Directory.GetFiles(installer.Transactions.StateDirectory, "journal.json", SearchOption.AllDirectories).Single()));
            string[] known = ["schemaVersion", "id", "profileId", "createdAt", "appVersion", "status", "consolidated", "entries"];
            string[] knownEntry = ["path", "installedSha256", "pendingSha256", "previousSha256", "backupFile", "luaChanges", "iniValues", "runtimeLogs", "root", "applied", "reverted", "deleted"];
            Require(journal.RootElement.EnumerateObject().All(p => known.Contains(p.Name)) && journal.RootElement.GetProperty("entries").EnumerateArray().All(e => e.EnumerateObject().All(p => knownEntry.Contains(p.Name))), "a new journal property: " + journal.RootElement.GetRawText()[..200]);
            Require(Rollback.Oldest == (0, 6, 3));
        });
        Test("App settings: update checks on by default, saved, unknown keys tolerated; What's new once per version", () =>
        {
            var state = Path.Combine(root, "app-settings"); var store = new AppSettingsStore(state);
            // A settings file that is not JSON is kept as settings.json.damaged-<time> and the settings start from the defaults
            // (a locked file is never saved over: CoreStateTests).
            Directory.CreateDirectory(state); File.WriteAllText(store.Path, "{ damaged");
            Require(store.Read() == new AppSettings() && !File.Exists(store.Path) && Directory.GetFiles(state, "settings.json.damaged-*").Select(File.ReadAllText).Contains("{ damaged"), "a damaged file is set aside");
            Require(store.Load() == new AppSettings(true, null));
            store.Save(new(false, "0.5.5-preview")); Require(new AppSettingsStore(state).Load() == new AppSettings(false, "0.5.5-preview"));
            AtomicFile.WriteText(store.Path, "{\"checkForUpdates\":false,\"aLaterSetting\":3}"); Require(store.Load() == new AppSettings(false, null));
            AtomicFile.WriteText(store.Path, "not json"); Require(store.Load() == new AppSettings(true, null));
            // A new installation records the version without showing; an update from a version that did not record it shows once.
            var fresh = new AppSettingsStore(Path.Combine(root, "app-settings-fresh"));
            Require(!fresh.TakeWhatsNew("0.5.6-preview", usedBefore: false) && fresh.Load().LastSeenVersion == "0.5.6-preview" && !fresh.TakeWhatsNew("0.5.6-preview", usedBefore: true));
            var updated = new AppSettingsStore(Path.Combine(root, "app-settings-updated"));
            Require(updated.TakeWhatsNew("0.5.6-preview", usedBefore: true) && !updated.TakeWhatsNew("0.5.6-preview", usedBefore: true));
            Require(updated.TakeWhatsNew("0.5.7-preview", usedBefore: false) && updated.Load() is { LastSeenVersion: "0.5.7-preview", CheckForUpdates: true }, "a later version shows again; the check setting is kept");
            // The new feature of a version: once, with the first notes shown after an update; not on a new installation; the next feature again.
            var feature = new AppSettingsStore(Path.Combine(root, "app-settings-feature"));
            Require(feature.TakeWhatsNew("0.8.2-preview", usedBefore: true, "lights", out var introduce) && introduce && feature.Load().IntroducedFeature == "lights", "presented after the update");
            Require(!feature.TakeWhatsNew("0.8.2-preview", usedBefore: true, "lights", out introduce) && !introduce, "once");
            Require(feature.TakeWhatsNew("0.8.3-preview", usedBefore: true, "lights", out introduce) && !introduce, "the next version shows its notes, not the same feature");
            Require(feature.TakeWhatsNew("0.8.4-preview", usedBefore: true, null, out introduce) && !introduce && feature.Load().IntroducedFeature == "lights", "a version without one");
            Require(feature.TakeWhatsNew("0.8.5-preview", usedBefore: true, "hangar", out introduce) && introduce, "a new feature again");
            var first = new AppSettingsStore(Path.Combine(root, "app-settings-feature-first"));
            Require(!first.TakeWhatsNew("0.8.2-preview", usedBefore: false, "lights", out introduce) && !introduce && first.TakeWhatsNew("0.8.3-preview", usedBefore: true, "lights", out introduce) && !introduce, "a new installation counts it as seen");

            // The Ko-fi note: not at the first start, then after a week, then at most once a month; turned off, never again.
            var support = new AppSettingsStore(Path.Combine(root, "app-settings-support")); var start = new DateTimeOffset(2026, 11, 1, 10, 0, 0, TimeSpan.Zero);
            Require(!support.TakeSupport(start) && support.Load().SupportDue == start.AddDays(AppSettingsStore.SupportFirstDays), "the first start only records the date");
            Require(!support.TakeSupport(start.AddDays(6)) && support.TakeSupport(start.AddDays(7)) && !support.TakeSupport(start.AddDays(7)), "after a week, once");
            Require(!support.TakeSupport(start.AddDays(36)) && support.TakeSupport(start.AddDays(37)), "then once a month");
            support.Save(support.Load() with { SupportOff = true });
            Require(!support.TakeSupport(start.AddDays(400)) && new AppSettingsStore(Path.Combine(root, "app-settings-support")).Load() is { SupportOff: true, LastSeenVersion: null }, "turned off stays off");
            Require(!store.TakeSupport(start), "a damaged file shows nothing and is left alone");
        });
    }
}
