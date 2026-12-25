using DcsVr.Core;

namespace DcsVr.Tests;

/// <summary>What the update after 0.8.1 must leave as it was: the kept copy of a preset as opened, the applied profile
/// until it is applied again, the way back after a setup that was ended, and names in the diagnostic package.</summary>
static class NextUpdateTests
{
    public static void Register(Action<string, Action> test, Action<bool, string> require, Func<string, string, string, string> release, string root, string workspace)
    {
        string Fresh(string name) { var path = Path.Combine(root, "next-update", name); if (Directory.Exists(path)) Directory.Delete(path, true); return Directory.CreateDirectory(path).FullName; }
        var own = new VrProfile { QuadViews = QuadProvider.QuadViewsFoveated, FoveaSource = FoveaSource.Profile, Gaze = GazeMode.Fixed, QuadHorizontalOffset = -.1 };
        static double Offset(string path) => JsonData.Deserialize<VrProfile>(File.ReadAllText(path)).QuadHorizontalOffset;

        test("Profile updates: the copy of a preset as opened gets them too, so nothing reads as changed and Put back keeps the focus area", () =>
        {
            var state = Fresh("opened"); var presets = new PresetStore(state); Directory.CreateDirectory(presets.Root);
            // As 0.8.1 leaves it: Day chosen, nothing edited since.
            File.WriteAllText(presets.PathOf("Day"), JsonData.Serialize(own)); presets.SetActive("Day"); presets.KeepOpened("Day");
            ProfileMigrations.Run(state);
            require(Offset(presets.PathOf("Day")) == -.04, "the preset: " + Offset(presets.PathOf("Day")));
            require(Offset(presets.OpenedPath("Day")) == -.04, "its copy as opened: " + Offset(presets.OpenedPath("Day")));
            require(presets.List().SequenceEqual(["Day"]) && presets.Active == "Day", "still one preset");
        });

        test("Going back and updating again: the copies of the presets as opened go with the presets, and are updated once", () =>
        {
            var state = Fresh("opened-back"); var presets = new PresetStore(state); Directory.CreateDirectory(presets.Root);
            var target = Path.Combine(Fresh("opened-back-app"), "app"); var installer = new ApplicationInstaller(target); var settings = new AppSettingsStore(state);
            string old = release("next-opened-6", "0.6.6-preview", "six"), next = release("next-opened-7", "0.6.7-preview", "seven");
            File.WriteAllText(presets.PathOf("Day"), JsonData.Serialize(own)); presets.SetActive("Day"); presets.KeepOpened("Day");
            var now = new DateTimeOffset(2027, 1, 10, 12, 0, 0, TimeSpan.Zero);
            installer.Install(old, stateRoot: state); installer.Install(next, stateRoot: state);
            new Rollback(state, target, "0.6.7-preview", () => now).Reconcile(settings); ProfileMigrations.Run(state);
            File.WriteAllText(presets.PathOf("Night"), JsonData.Serialize(own)); presets.KeepOpened("Night");
            require(Offset(presets.OpenedPath("Day")) == -.04, "updated");
            // The earlier version reads its own number again, in the preset and in the copy.
            new Rollback(state, target, "0.6.7-preview", () => now.AddDays(1)).Prepare("0.6.6-preview", settings);
            require(Offset(presets.PathOf("Day")) == -.1 && Offset(presets.OpenedPath("Day")) == -.1, "back: " + Offset(presets.PathOf("Day")) + " " + Offset(presets.OpenedPath("Day")));
            require(!File.Exists(presets.OpenedPath("Night")) && File.Exists(Path.Combine(state, "versions", "0.6.7-preview", "presets", "opened", "Night.json")), "a newer preset's copy is set aside with it");
            installer.Install(old);
            new Rollback(state, target, "0.6.6-preview", () => now.AddDays(2)).Reconcile(settings);
            // And the update once more: from the old number, never from the converted one.
            installer.Install(next, stateRoot: state);
            var found = new Rollback(state, target, "0.6.7-preview", () => now.AddDays(3)).Reconcile(settings); ProfileMigrations.Run(state, returned: found.ReturnedDone);
            require(Offset(presets.PathOf("Day")) == -.04 && Offset(presets.OpenedPath("Day")) == -.04, "again: " + Offset(presets.PathOf("Day")) + " " + Offset(presets.OpenedPath("Day")));
            require(found.ReturnedPresets.SequenceEqual(["Night"]) && Offset(presets.PathOf("Night")) == -.1 && File.Exists(presets.OpenedPath("Night")) && Offset(presets.OpenedPath("Night")) == -.1, "a preset this version saved comes back as it was, with its copy");
        });

        test("The applied profile of an earlier version is read from the corrected centre at every start, until it is applied again", () =>
        {
            var state = Fresh("applied"); var applied = Path.Combine(state, "profile.json"); File.WriteAllText(applied, JsonData.Serialize(own));
            new DraftStore(state).Save(own, null, null);
            foreach (var by in new[] { "0.8.0-preview", "0.8.2-beta2" })
            {
                File.Delete(ProfileMigrations.MarkerPath(state)); new DraftStore(state).Save(own, null, null);
                var first = ProfileMigrations.AtStart(state, applied, null, null, by); var second = ProfileMigrations.AtStart(state, applied, null, null, by);
                require(first.MigratedApplied?.QuadHorizontalOffset == -.04, by + ", first start: " + first.MigratedApplied?.QuadHorizontalOffset);
                require(second.Ran.Count == 0 && second.MigratedApplied?.QuadHorizontalOffset == -.04, by + ", second start: " + second.MigratedApplied?.QuadHorizontalOffset);
                // The app's second start: the same line as the first, not "differs from the applied profile".
                var draft = new DraftStore(state).Load()!;
                require(StartProfile.Choose(own, null, null, draft, second.MigratedApplied)!.Status.StartsWith("Horizontal position now counts from straight ahead", StringComparison.Ordinal), "what the editor says");
                // Undo changes brings back the settings in effect: the same place, not the same number.
                AppliedProfile Record(string? version) => new(new() { Id = "j", ProfileId = "p", AppVersion = version }, own, applied, null, null, null);
                require(ProfileMigrations.Shown(Record(by)).QuadHorizontalOffset == -.04, "Undo changes");
                require(ProfileMigrations.Shown(Record(ProductInfo.Version)).QuadHorizontalOffset == -.1 && ProfileMigrations.Shown(Record("0.9.0")).QuadHorizontalOffset == -.1 && ProfileMigrations.Shown(Record("0.8.2-beta3")).QuadHorizontalOffset == -.1,
                    "applied by a version that counts from straight ahead: its own number");
            }
            require(ProfileMigrations.AtStart(state, applied, null, null, ProductInfo.Version).MigratedApplied is null, "applied by this version: nothing to change");
            File.WriteAllText(applied, JsonData.Serialize(own with { QuadHorizontalOffset = 0 }));
            require(ProfileMigrations.AtStart(state, applied, null, null, "0.8.0-preview").MigratedApplied is null, "0 was never placed");
        });

        test("Going back and updating again: the applied profile this version wrote is not moved a second time", () =>
        {
            // The earlier version's files are back without this version's updates on record; the applied profile is this version's.
            var state = Fresh("applied-back"); var applied = Path.Combine(state, "profile.json"); File.WriteAllText(applied, JsonData.Serialize(own));
            var again = ProfileMigrations.AtStart(state, applied, null, null, ProductInfo.Version);
            require(again.Ran.Contains(ProfileMigrations.HorizontalFromAhead) && again.MigratedApplied is null, "moved to " + again.MigratedApplied?.QuadHorizontalOffset);
        });

        test("A setup ended after its last file, run again: Go back still knows the version it replaced and has its settings", () =>
        {
            var state = Fresh("ended"); File.WriteAllText(Path.Combine(state, "draft.json"), "draft-6");
            var target = Path.Combine(Fresh("ended-app"), "app"); var installer = new ApplicationInstaller(target);
            string old = release("next-ended-6", "0.6.6-preview", "six"), next = release("next-ended-7", "0.6.7-preview", "seven");
            installer.Install(old, stateRoot: state);
            // Every file of the new version is in place, installation.json (the last one) included, and the setup is gone
            // before its journal says so.
            var folder = installer.Transactions.StateDirectory; var kept = Path.Combine(Fresh("ended-journal"), "installer");
            void Copy(string from, string to) { foreach (var file in Directory.EnumerateFiles(from, "*", SearchOption.AllDirectories).Where(f => Path.GetFileName(f) != "transaction.lock")) { var path = Path.Combine(to, Path.GetRelativePath(from, file)); Directory.CreateDirectory(Path.GetDirectoryName(path)!); File.Copy(file, path, true); } }
            var files = 0; installer.Install(next, i => { files = i + 1; Copy(folder, kept); });
            var applying = Directory.EnumerateFiles(kept, "journal.json", SearchOption.AllDirectories).Select(f => (Path: f, Journal: JsonData.Deserialize<TransactionJournal>(File.ReadAllText(f)))).Single(j => j.Journal.Status == "applying");
            require(applying.Journal.Entries.Count == files && Path.GetFileName(applying.Journal.Entries[^1].Path) == "installation.json", "the last file is the version's note");
            applying.Journal.Entries[^1].Applied = true;
            AtomicFile.WriteText(applying.Path, JsonData.Serialize(applying.Journal));
            Directory.Delete(folder, true); Copy(kept, folder); File.Delete(Rollback.RecordPath(target));
            require(installer.Unfinished() && installer.InstalledVersion() == "0.6.7-preview" && new Rollback(state, target, "0.6.7-preview").Recorded is null, "cut short after the last file");
            installer.Install(next, stateRoot: state);
            var rollback = new Rollback(state, target, "0.6.7-preview");
            require(!installer.Unfinished() && installer.InstalledVersion() == "0.6.7-preview" && File.ReadAllText(Path.Combine(target, "app.bin")) == "seven", "the setup run again completes it");
            require(rollback.Recorded is { Version: "0.6.6-preview", ReplacedBy: "0.6.7-preview" }, "the version it replaced: " + rollback.Recorded?.Version);
            require(rollback.HasSnapshot("0.6.6-preview"), "and its settings");
        });

        test("Diagnostic package: a PC name longer than Windows' short form (15 characters) is removed whole", () =>
        {
            // Environment.MachineName is the NetBIOS name, cut to 15 characters; other programs log the full one.
            var redact = Diagnostics.Redactor("flyer", @"C:\Users\flyer", "MARTINA-GAMING-");
            var text = redact("host martina-gaming-tower connected; MARTINA-GAMING- ; \\\\MARTINA-GAMING-TOWER\\share; martina-gaming-tower.lan");
            require(!text.Contains("martina", StringComparison.OrdinalIgnoreCase) && !text.Contains("tower", StringComparison.OrdinalIgnoreCase), text);
            require(text == @"host <pc> connected; <pc> ; \\<pc>\share; <pc>.lan", text);
            // A shorter name is the whole name: another PC's that begins with it stays.
            require(Diagnostics.Redactor("flyer", @"C:\Users\flyer", "RIG-01")("RIG-01 RIG-01-B RIG-012") == "<pc> RIG-01-B RIG-012", "a short name as before");
        });

        test("distribution-policy.json links the Sboys release the app gets", () =>
        {
            using var policy = System.Text.Json.JsonDocument.Parse(File.ReadAllText(Path.Combine(workspace, "distribution-policy.json")));
            var url = policy.RootElement.GetProperty("components").EnumerateArray().Single(c => c.GetProperty("id").GetString() == "sboys").GetProperty("url").GetString()!;
            require(url.EndsWith("/releases/tag/" + PackageCatalog.Get("sboys").Version, StringComparison.Ordinal), url);
        });
    }
}
