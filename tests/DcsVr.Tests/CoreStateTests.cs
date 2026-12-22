using System.Text.Json.Nodes;
using DcsVr.Core;

namespace DcsVr.Tests;

/// <summary>State the app keeps between sessions (audit 2026-12-12): settings.json with several writers at once, and
/// which imported profile files get a one-time profile update.</summary>
static class CoreStateTests
{
    public static void Register(Action<string, Action> test, Action<bool, string> require, string root, string workspace)
    {
        test("settings.json: changes made at the same moment by the update channel, the notices channel and Go back are all kept", () =>
        {
            // A state folder as on a PC with a non-ASCII account name.
            var state = Directory.CreateDirectory(Path.Combine(root, "settings-writers", "Jérôme Müller", "DcsControl")).FullName;
            new AppSettingsStore(state).Save(new(true, "0.7.5-preview", new DateTimeOffset(2026, 12, 9, 21, 4, 17, TimeSpan.FromHours(1)), false, null, true, ["welcome-075", "dcs-2933-engine"]));
            var now = new DateTimeOffset(2026, 12, 12, 19, 40, 3, TimeSpan.FromHours(1));
            const int rounds = 60;
            var errors = new System.Collections.Concurrent.ConcurrentQueue<Exception>();
            using var go = new ManualResetEventSlim();
            // Each writer makes its own store, as the bridge does for every request (WebBridge.Settings).
            Action[] writers =
            [
                () => { for (var i = 0; i < rounds; i++) Notices.Dismiss(new AppSettingsStore(state), "notice-a-" + i); },
                () => { for (var i = 0; i < rounds; i++) Notices.Dismiss(new AppSettingsStore(state), "notice-b-" + i); },
                () => { for (var i = 0; i < rounds; i++) new AppSettingsStore(state).TakeWhatsNew(i % 2 == 0 ? "0.7.6-preview" : "0.7.7-preview", usedBefore: true); new AppSettingsStore(state).TakeWhatsNew("0.7.6-preview", true); },
                () => { for (var i = 0; i < rounds; i++) new AppSettingsStore(state).TakeSupport(now.AddDays(31 * i)); },
                () => { for (var i = 0; i < rounds; i++) new AppSettingsStore(state).Update(s => s with { Notices = i % 2 == 1 }); },
                () => { for (var i = 0; i < rounds; i++) new AppSettingsStore(state).Update(s => s with { CheckForUpdates = i % 2 == 0 }); },
                () => { for (var i = 0; i < rounds; i++) new AppSettingsStore(state).TryUpdate(s => s with { SkippedVersion = i == rounds - 1 ? "0.7.6-preview" : null }); },
                // Readers: a read during a write is never "unreadable" and never a half-written file.
                () => { for (var i = 0; i < rounds * 4; i++) if (new AppSettingsStore(state).Read() is not { DismissedNotices.Count: >= 2 }) throw new IOException("A read saw no settings during a write."); },
            ];
            var threads = writers.Select(w => new Thread(() => { go.Wait(); try { w(); } catch (Exception e) { errors.Enqueue(e); } })).ToList();
            threads.ForEach(t => t.Start()); go.Set(); threads.ForEach(t => t.Join());
            require(errors.IsEmpty, "no writer failed: " + string.Join(" | ", errors.Select(e => e.Message).Distinct()));
            var end = new AppSettingsStore(state).Read()!;
            var dismissed = end.DismissedNotices ?? [];
            var lost = Enumerable.Range(0, rounds).SelectMany(i => new[] { "notice-a-" + i, "notice-b-" + i }).Append("welcome-075").Append("dcs-2933-engine").Where(id => !dismissed.Contains(id)).ToList();
            require(lost.Count == 0 && dismissed.Count == 2 * rounds + 2, $"every closed notice is remembered ({dismissed.Count}); lost: {string.Join(", ", lost.Take(8))}");
            require(end.LastSeenVersion == "0.7.6-preview", "What's new: " + end.LastSeenVersion);
            require(end.SupportDue is { } due && due > now, "the Ko-fi date moved on: " + end.SupportDue);
            require(end is { SupportOff: false, Notices: true, CheckForUpdates: false, SkippedVersion: "0.7.6-preview" }, "each writer's last choice: " + JsonData.Serialize(end));
            // "Don't show again" keeps everything else, and the note then never shows or moves its date.
            new AppSettingsStore(state).Update(s => s with { SupportOff = true });
            var off = new AppSettingsStore(state).TakeSupport(now.AddYears(9)) ? null : new AppSettingsStore(state).Read();
            require(off is { SupportOff: true, Notices: true, CheckForUpdates: false, SkippedVersion: "0.7.6-preview", LastSeenVersion: "0.7.6-preview", DismissedNotices.Count: 2 * rounds + 2 } && off.SupportDue == end.SupportDue, "support off: " + (off is null ? "shown" : JsonData.Serialize(off)));
            require(!Directory.EnumerateFiles(state, ".dcs-vr-*.tmp").Any(), "no temporary file is left");
            // A file that cannot be read now is never written over: TryUpdate says so, Update throws the pilot's message.
            var path = new AppSettingsStore(state).Path; var before = File.ReadAllBytes(path);
            using (new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.None))
            {
                var store = new AppSettingsStore(state);
                var threw = false; try { store.Update(s => s with { Notices = false }); } catch (IOException e) { threw = e.Message == AppSettingsStore.Unreadable; }
                require(threw && !store.TryUpdate(s => s with { Notices = false }) && !store.TakeWhatsNew("0.7.8-preview", true) && !store.TakeSupport(now.AddYears(5)), "a locked file: nothing is saved over it");
            }
            require(File.ReadAllBytes(path).SequenceEqual(before), "the file is as it was");
            // A change that returns null writes nothing.
            var stamp = File.GetLastWriteTimeUtc(path);
            require(new AppSettingsStore(state).TryUpdate(_ => null) && !new AppSettingsStore(state).TakeWhatsNew("0.7.6-preview", true) && File.GetLastWriteTimeUtc(path) == stamp, "nothing to change: no write");
        });

        test("Imported profiles: a file 0.7.5 wrote before 0.7.6 was released gets the Foveated Super Resolution periphery update; one 0.7.6 wrote is left alone", () =>
        {
            // A real 0.7.4 preset (0.7.5 writes the same keys) set to stereo Foveated Super Resolution with the pilot's own
            // Peripheral resolution 0.30, as 0.7.5 ran it.
            var node = JsonNode.Parse(File.ReadAllText(Path.Combine(workspace, "tests/DcsVr.Tests/fixtures/profiles-0.7.4/presets/Daily.json")))!.AsObject();
            node["foveatedDlss"] = true; node["quadViews"] = "None"; node["peripheralScale"] = .3;
            node["engineWaterSkip"] = true; // 0.8's own update (water-skip-on) has nothing to do here
            var by075 = node.ToJsonString();
            double Imported(string json, DateTime writtenUtc) => JsonData.Deserialize<VrProfile>(ProfileMigrations.ForImport(json, writtenUtc)).FoveatedDlssPeripheralScale;
            DateTime Utc(int day, int hour, int minute, int second = 0) => new(2026, 12, day, hour, minute, second, DateTimeKind.Utc);
            // 0.7.5 was released on 7 Dec 13:42:59 UTC, the change was committed at 19:25:12 UTC that evening, 0.7.6 was
            // released on 12 Dec 10:27:25 UTC. Exports made by 0.7.5 on any of those days keep 0.30.
            require(Imported(by075, Utc(7, 14, 5)) == .3, "7 Dec, right after 0.7.5");
            require(Imported(by075, Utc(7, 19, 25, 13)) == .3, "one second after the commit (audit 02 F2: was skipped)");
            require(Imported(by075, Utc(9, 20, 31, 44)) == .3, "9 Dec, the audit's example");
            require(Imported(by075, Utc(12, 10, 27, 24)) == .3, "one second before the 0.7.6 release");
            // The file's time in local time (File.GetLastWriteTime) is the same moment.
            require(Imported(by075, new DateTime(2026, 12, 9, 20, 31, 44, DateTimeKind.Utc).ToLocalTime()) == .3, "a local time is read as its moment");
            // From the release on the file may be 0.7.6's: it holds the pilot's choice (0.75 kept beside a Quad Views
            // value of 0.30) and is left byte for byte.
            require(ProfileMigrations.ForImport(by075, Utc(12, 10, 27, 25)) == by075 && Imported(by075, Utc(12, 21, 15)) == .75, "written after the release: left alone");
            // A file with a key only 0.7.6 writes is 0.7.6's whatever its date (a development build, a copied date).
            foreach (var (key, value) in new (string, JsonNode)[] { ("foveatedDlssCenterPreset", 12), ("foveatedDlssPeripheryPreset", 13), ("neuralTransportWorker", false), ("frameGenSharpComposition", true), ("foveatedDlssPeripheralScale", .5) })
            {
                var by076 = node.DeepClone().AsObject(); by076[key] = value;
                var json = by076.ToJsonString();
                require(ProfileMigrations.ForImport(json, Utc(9, 20, 31, 44)) == json, key + ": a 0.7.6 file is not updated again");
            }
            // A profile 0.7.6 saved itself round-trips: the pilot set the periphery back to 0.75 with Quad Views' 0.30.
            var saved = JsonData.Serialize(JsonData.Deserialize<VrProfile>(by075) with { FoveatedDlssCenterPreset = 12 });
            require(Imported(saved, Utc(12, 9, 0)) == .75, "0.7.6's own file keeps 0.75");
            // The earlier updates use their release too: 0.7.4 was current until 7 Dec 13:42:59 UTC, 0.7.0 until 27 Nov 00:21:39 UTC.
            var by074 = JsonNode.Parse(by075)!.AsObject(); by074["engineIdleEffectSkip"] = false; by074["frameGenParallelEyes"] = true; by074["engineRecordersEmulatedLists"] = false;
            VrProfile Old(DateTime writtenUtc) => JsonData.Deserialize<VrProfile>(ProfileMigrations.ForImport(by074.ToJsonString(), writtenUtc));
            require(Old(Utc(6, 22, 10)) is { EngineIdleEffectSkip: true, FrameGenParallelEyes: false }, "0.7.4 on 6 Dec, after the commits of 5 Dec: updated");
            require(Old(Utc(7, 13, 43)) is { EngineIdleEffectSkip: false, FrameGenParallelEyes: true, FoveatedDlssPeripheralScale: .3 }, "after the 0.7.5 release: the pilot's own choice in 0.7.5");
            var text070 = ProfileMigrations.ForImport(by074.ToJsonString(), new DateTime(2026, 11, 26, 18, 0, 0, DateTimeKind.Utc));
            require(!text070.Contains("engineRecordersEmulatedLists", StringComparison.Ordinal), "0.7.0 on 26 Nov, after the commit of 25 Nov: automatic");
            require(ProfileMigrations.ForImport(by074.ToJsonString(), new DateTime(2026, 11, 27, 0, 21, 39, DateTimeKind.Utc)).Contains("engineRecordersEmulatedLists", StringComparison.Ordinal), "from the 0.7.1 release: kept");
        });
    }
}
