using DcsVr.Core;

namespace DcsVr.Tests;

/// <summary>Profiles and state folders of earlier versions: what loads, what is updated once, what stays.</summary>
static class ProfileMigrationTests
{
    public static void Register()
    {
        Test("Profiles for 0.7.0: a profile that changed no setting new since 0.7.0 has none of their keys, and 0.7.0's strict reader opens it", () =>
        {
            // Every profile setting new since 0.7.0 (3D audio, the Fine-tune options, emulated lists made automatic, the
            // horizontal focus offset #58, the engine switches of the 2026-12-03 levers, the #64 helmet layer's A/B switch,
            // REVIEW_R3 #9, when the canopy and trail fix runs, REVIEW_R4 #4, Keep VectorXR head rotation). 0.7.0 refuses keys it does not know: simulated by
            // these options' strict reader with exactly these members taken out.
            string[] newSince070 = ["binauralAudio", "binauralHrtf", "headCircumferenceCm", "binauralLateHeadTracking", "binauralNearField", "binauralMaxObjects",
                "binauralLevelTrimDb", "binauralCpuBudgetPercent", "binauralExcludeContexts", "binauralLogVoices", "audioToggleKey",
                "frameGenHudFix", "quadHorizontalOffset", "engineBillboardSpread", "engineBillboardPack", "engineAsubGpuGrid",
                "frameGenSkyOcclusion", "frameGenEdgeChoice", "frameGenMaskBand", "frameGenHudGuard", "frameGenCover", "frameGenHelmetSymbologyOff", "frameGenHelmetSymbols", "neuralModel", "headTurnCompensation",
                "engineTreeCull", "engineEmptyItemSkip", "engineComputeCull", "frameGenTripleDepthKeep", // new in 0.8: 0.7.8 refuses them too
                "dlssImprovements", "dlssAutoExposure", "dlssEdgeRepair", "dlssLightMotion", "dlssEdgeRepairEffects", "dlssEdgeRepairGlass", "dlssEdgeRepairLight", "keepVectorXrHeadRotation",
                "colorGradingOff", "frameGenModeKey", "layersOffForDcs"]; // 0.7.7 (#68): every saved profile carried it until the 2026-12-13 review, and 0.7.6 refused them all
            var strict070 = new System.Text.Json.JsonSerializerOptions
            {
                PropertyNamingPolicy = System.Text.Json.JsonNamingPolicy.CamelCase,
                UnmappedMemberHandling = System.Text.Json.Serialization.JsonUnmappedMemberHandling.Disallow,
                Converters = { new System.Text.Json.Serialization.JsonStringEnumConverter(allowIntegerValues: false) },
                TypeInfoResolver = new System.Text.Json.Serialization.Metadata.DefaultJsonTypeInfoResolver { Modifiers = { info =>
                {
                    if (info.Type != typeof(VrProfile)) return;
                    foreach (var gone in info.Properties.Where(p => newSince070.Contains(p.Name)).ToArray()) info.Properties.Remove(gone);
                } } }
            };
            foreach (var profile in new VrProfile[] { new(), new() { EngineOptimizations = true, FrameGen = FrameGeneration.Nvidia, QuadViews = QuadProvider.QuadViewsFoveated } })
            {
                var saved = JsonData.Serialize(profile);
                var keys = System.Text.Json.Nodes.JsonNode.Parse(saved)!.AsObject().Select(k => k.Key).ToArray();
                Require(!keys.Intersect(newSince070).Any() && !keys.Contains("engineRecordersEmulatedLists"), "keys new since 0.7.0 in a default profile: " + string.Join(", ", keys.Intersect(newSince070)));
                Require(System.Text.Json.JsonSerializer.Deserialize<VrProfile>(saved, strict070) is not null, "0.7.0's reader opens it");
            }
            // Each one changed is written, and round-trips; at its default again it is gone.
            var changed = new VrProfile { BinauralAudio = true, BinauralHrtf = "My ears", HeadCircumferenceCm = 60, BinauralLateHeadTracking = false, BinauralNearField = false,
                BinauralMaxObjects = 16, BinauralLevelTrimDb = -3, BinauralCpuBudgetPercent = 40, BinauralExcludeContexts = "3", BinauralLogVoices = true, AudioToggleKey = "Off", EngineRecordersEmulatedLists = false,
                ColorGradingOff = true, DlssImprovements = true, DlssAutoExposure = true, DlssEdgeRepair = false, DlssLightMotion = false, DlssEdgeRepairEffects = false, DlssEdgeRepairGlass = false,
                QuadHorizontalOffset = 0.1, EngineBillboardSpread = false, EngineBillboardPack = false, EngineAsubGpuGrid = false, FrameGenHelmetSymbologyOff = true,
                DlssEdgeRepairLight = DlssRepairLight.Always, KeepVectorXrHeadRotation = true, FrameGenModeKey = "120:0", FrameGenHudFix = true, LayersOffForDcs = ["XR_APILAYER_MBUCCHIA_toolkit"] };
            var written = JsonData.Serialize(changed);
            var writtenKeys = System.Text.Json.Nodes.JsonNode.Parse(written)!.AsObject().Select(k => k.Key).ToHashSet();
            Require(newSince070.Take(15).All(writtenKeys.Contains) && newSince070.TakeLast(9).All(writtenKeys.Contains) && writtenKeys.Contains("engineRecordersEmulatedLists")
                && writtenKeys.Contains("frameGenHelmetSymbologyOff") && writtenKeys.Contains("frameGenHudFix"), "changed: written");
            Require(JsonData.Serialize(JsonData.Deserialize<VrProfile>(written)) == written, "changed: round-trips");
            Require(JsonData.Serialize(new VrProfile { HeadCircumferenceCm = Binaural.HeadCircumferenceDefault, BinauralNearField = true, BinauralHrtf = "DEFAULT" }) == JsonData.Serialize(new VrProfile()), "57 cm, on by default and any case of default: unchanged, not written");
            Require(throws(() => System.Text.Json.JsonSerializer.Deserialize<VrProfile>(written, strict070)), "a profile that changed one does not open in 0.7.0 (the reader is strict)");
            // dlssEdgeRepairLight (REVIEW_R4 #4): written only when changed (Always), also beside a written DLSS block; LowLight
            // never, so the default profile opens in 0.7.0-0.7.4 and one with the DLSS block written (0.7.4's keys) in 0.7.4.
            var strict074 = new System.Text.Json.JsonSerializerOptions(strict070)
            {
                TypeInfoResolver = new System.Text.Json.Serialization.Metadata.DefaultJsonTypeInfoResolver { Modifiers = { info =>
                {
                    if (info.Type != typeof(VrProfile)) return;
                    foreach (var gone in info.Properties.Where(p => p.Name == "dlssEdgeRepairLight").ToArray()) info.Properties.Remove(gone);
                } } }
            };
            var dlssBlock = new VrProfile { DlssImprovements = true, DlssEdgeRepairGlass = false };
            var blockKeys = System.Text.Json.Nodes.JsonNode.Parse(JsonData.Serialize(dlssBlock))!.AsObject().Select(k => k.Key).ToArray();
            Require(blockKeys.Contains("dlssImprovements") && blockKeys.Contains("dlssEdgeRepair") && !blockKeys.Contains("dlssEdgeRepairLight")
                && System.Text.Json.JsonSerializer.Deserialize<VrProfile>(JsonData.Serialize(dlssBlock), strict074) is not null,
                "Low light only (the default) beside the written DLSS block: not written, 0.7.4's strict reader opens it");
            var always = JsonData.Serialize(new VrProfile { DlssEdgeRepairLight = DlssRepairLight.Always });
            Require(always.Contains("\"dlssEdgeRepairLight\": \"Always\"") && JsonData.Deserialize<VrProfile>(always)!.DlssEdgeRepairLight == DlssRepairLight.Always
                && throws(() => System.Text.Json.JsonSerializer.Deserialize<VrProfile>(always, strict070))
                && throws(() => System.Text.Json.JsonSerializer.Deserialize<VrProfile>(always, strict074)),
                "Always: written as the string, read back, refused by 0.7.0-0.7.4's strict reader:\n" + always);
            // keepVectorXrHeadRotation (after 0.7.4, off by default): written only when on, so 0.7.0-0.7.4 refuse only a profile that keeps it.
            var strict074Vx = new System.Text.Json.JsonSerializerOptions(strict070)
            {
                TypeInfoResolver = new System.Text.Json.Serialization.Metadata.DefaultJsonTypeInfoResolver { Modifiers = { info =>
                {
                    if (info.Type != typeof(VrProfile)) return;
                    foreach (var gone in info.Properties.Where(p => p.Name == "keepVectorXrHeadRotation").ToArray()) info.Properties.Remove(gone);
                } } }
            };
            var vxOff = JsonData.Serialize(new VrProfile { KeepVectorXrHeadRotation = false }); var vxOn = JsonData.Serialize(new VrProfile { KeepVectorXrHeadRotation = true });
            Require(!vxOff.Contains("keepVectorXrHeadRotation") && System.Text.Json.JsonSerializer.Deserialize<VrProfile>(vxOff, strict074Vx) is not null
                && vxOn.Contains("\"keepVectorXrHeadRotation\": true") && throws(() => System.Text.Json.JsonSerializer.Deserialize<VrProfile>(vxOn, strict074Vx)),
                "Keep VectorXR head rotation: off not written (0.7.4 opens it), on written and refused by 0.7.0-0.7.4");
            static bool throws(Action a) { try { a(); return false; } catch (System.Text.Json.JsonException) { return true; } }
        });
        Test("Profile migration: Multi-threading without driver support made automatic once in the draft and presets of 0.7.0, a later choice kept", () =>
        {
            var state = Path.GetFullPath(Path.Combine(root, "migration-emulated-lists")); if (Directory.Exists(state)) Directory.Delete(state, true);
            Directory.CreateDirectory(Path.Combine(state, "presets"));
            // As 0.7.0 saved them: every value written, this one false.
            var old = new VrProfile { EngineOptimizations = true, EngineRecordersEmulatedLists = false };
            var oldJson = JsonData.Serialize(old);
            var drafts = new DraftStore(state); drafts.Save(old, @"C:\DCS\bin\DCS.exe", null);
            var presets = new PresetStore(state);
            File.WriteAllText(presets.PathOf("Airfield"), oldJson);
            File.WriteAllText(presets.PathOf("Already on"), JsonData.Serialize(old with { EngineRecordersEmulatedLists = true }));
            File.WriteAllText(presets.PathOf("Broken"), "{ not json");
            var keysBefore = System.Text.Json.Nodes.JsonNode.Parse(oldJson)!.AsObject().Select(p => p.Key).ToList();
            var ran = ProfileMigrations.Run(state);
            Require(ran.SequenceEqual(ProfileMigrations.All), "runs once on a state folder without the record");
            var draft = drafts.Load()!;
            Require(draft.Profile.EngineRecordersEmulatedLists is null && draft.Dcs == @"C:\DCS\bin\DCS.exe" && draft.Profile with { EngineRecordersEmulatedLists = false } == ProfileValidation.ResolveFeatures(old), "the draft: automatic, everything else as it was");
            var preset = File.ReadAllText(presets.PathOf("Airfield"));
            Require(JsonData.Deserialize<VrProfile>(preset).EngineRecordersEmulatedLists is null && JsonData.Deserialize<VrProfile>(File.ReadAllText(presets.PathOf("Already on"))).EngineRecordersEmulatedLists == true,
                "a preset: automatic; one already on keeps it");
            Require(System.Text.Json.Nodes.JsonNode.Parse(preset)!.AsObject().Select(p => p.Key).SequenceEqual(keysBefore.Where(k => k != "engineRecordersEmulatedLists")), "only that key taken out (0.7.0 reads a missing key as false): 0.7.0 still reads the file");
            Require(File.ReadAllText(presets.PathOf("Broken")) == "{ not json", "a file that is not JSON is left alone");
            // A choice made after the update is kept: the record says it ran.
            drafts.Save(draft.Profile with { EngineRecordersEmulatedLists = false }, null, null);
            File.WriteAllText(presets.PathOf("Airfield"), oldJson);
            Require(ProfileMigrations.Run(state).Count == 0 && drafts.Load()!.Profile.EngineRecordersEmulatedLists == false && File.ReadAllText(presets.PathOf("Airfield")) == oldJson, "never again: the pilot's off stays off");
            Require(File.Exists(ProfileMigrations.MarkerPath(state)) && !File.Exists(Path.Combine(state, "presets", "migrations.json")), "recorded next to the draft");
            // A damaged record counts as done: an earlier choice is never undone on a guess.
            File.WriteAllText(ProfileMigrations.MarkerPath(state), "{ damaged");
            Require(ProfileMigrations.Run(state).Count == 0 && File.ReadAllText(presets.PathOf("Airfield")) == oldJson, "damaged record: nothing changes");
            // A new installation: nothing to change, recorded at once.
            var fresh = Path.GetFullPath(Path.Combine(root, "migration-fresh")); if (Directory.Exists(fresh)) Directory.Delete(fresh, true);
            Require(ProfileMigrations.Run(fresh).SequenceEqual(ProfileMigrations.All) && File.Exists(ProfileMigrations.MarkerPath(fresh)) && ProfileMigrations.Run(fresh).Count == 0, "a new installation: recorded, nothing else");
            Directory.Delete(state, true); Directory.Delete(fresh, true);
        });
        Test("Profile migration: a hand-edited file with a repeated key, a file that cannot be written now, a record that cannot be written", () =>
        {
            var state = Path.GetFullPath(Path.Combine(root, "migration-edge")); if (Directory.Exists(state)) Directory.Delete(state, true);
            Directory.CreateDirectory(Path.Combine(state, "presets"));
            var old = new VrProfile { EngineOptimizations = true, EngineRecordersEmulatedLists = false };
            var oldJson = JsonData.Serialize(old);
            // "developerOptions" added by hand to a file that has it already, and the key itself twice.
            var repeated = oldJson.Replace("\"engineRecordersEmulatedLists\": false", "\"engineRecordersEmulatedLists\": false,\n  \"developerOptions\": false,\n  \"developerOptions\": false,\n  \"engineRecordersEmulatedLists\": false", StringComparison.Ordinal);
            var presets = new PresetStore(state);
            File.WriteAllText(presets.PathOf("Hand"), repeated);
            File.WriteAllText(Path.Combine(state, "draft.json"), "{\"profile\": " + repeated + ", \"dcs\": null, \"options\": null, \"savedAt\": \"2026-11-20T10:00:00+00:00\"}");
            File.WriteAllText(presets.PathOf("Locked"), oldJson);
            IReadOnlyList<string> ran;
            using (new FileStream(presets.PathOf("Locked"), FileMode.Open, FileAccess.Read, FileShare.None))
                ran = ProfileMigrations.Run(state);
            Require(ran.Count == 0, "a file that cannot be written: not done yet");
            var hand = File.ReadAllText(presets.PathOf("Hand"));
            Require(!hand.Contains("engineRecordersEmulatedLists", StringComparison.Ordinal)
                && System.Text.RegularExpressions.Regex.Matches(hand, "\"developerOptions\": false").Count == 2, "a repeated key: every occurrence taken out, everything else kept");
            Require(new DraftStore(state).Load() is { } draft && draft.Profile.EngineRecordersEmulatedLists is null, "the draft with repeated keys: automatic, and it still loads");
            Require(File.ReadAllText(presets.PathOf("Locked")) == oldJson, "the locked file: unchanged for now");
            // Meanwhile the pilot turns it off in an updated preset: only the file left over is tried again.
            File.WriteAllText(presets.PathOf("Hand"), oldJson);
            Require(ProfileMigrations.Run(state).SequenceEqual(ProfileMigrations.All) && JsonData.Deserialize<VrProfile>(File.ReadAllText(presets.PathOf("Locked"))).EngineRecordersEmulatedLists is null
                && File.ReadAllText(presets.PathOf("Hand")) == oldJson, "the next start: only the file left over, the pilot's off elsewhere stays");
            // A record that cannot be written: nothing changes at all this start.
            var blocked = Path.GetFullPath(Path.Combine(root, "migration-blocked")); if (Directory.Exists(blocked)) Directory.Delete(blocked, true);
            Directory.CreateDirectory(Path.Combine(blocked, "presets")); File.WriteAllText(Path.Combine(blocked, "presets", "Day.json"), oldJson);
            Directory.CreateDirectory(ProfileMigrations.MarkerPath(blocked)); // a folder where the record goes: it cannot be written
            Require(ProfileMigrations.Run(blocked).Count == 0 && File.ReadAllText(Path.Combine(blocked, "presets", "Day.json")) == oldJson, "no record, no change");
            Directory.Delete(ProfileMigrations.MarkerPath(blocked));
            Require(ProfileMigrations.Run(blocked).SequenceEqual(ProfileMigrations.All) && JsonData.Deserialize<VrProfile>(File.ReadAllText(Path.Combine(blocked, "presets", "Day.json"))).EngineRecordersEmulatedLists is null, "next start: done");
            Directory.Delete(state, true); Directory.Delete(blocked, true);
        });
        Test("Start profile: the applied profile, the draft, and the one-time update of Multi-threading without driver support", () =>
        {
            var applied = new VrProfile { EngineOptimizations = true, EngineRecordersEmulatedLists = false };
            var on = applied with { EngineRecordersEmulatedLists = null }; // automatic: on with AMD-only graphics
            SavedDraft Draft(VrProfile p, string? dcs = @"C:\DCS\bin\DCS.exe") => new(p, dcs, @"C:\SG\Config\options.lua", DateTimeOffset.UtcNow);
            const string exe = @"C:\DCS\bin\DCS.exe", lua = @"C:\SG\Config\options.lua";
            // The applied profile's file with the update that ran at this start (the file itself is never rewritten).
            var migrated = ProfileMigrations.Applied(JsonData.Serialize(applied), [ProfileMigrations.EmulatedListsOn])!;
            Require(migrated is not null && ControlService.SameDraft(migrated, on), "the applied profile with the update: automatic");
            Require(ProfileMigrations.Applied(JsonData.Serialize(on), [ProfileMigrations.EmulatedListsOn]) is null && ProfileMigrations.Applied(JsonData.Serialize(applied), []) is null, "nothing to change, or no update this start: null");
            Require(StartProfile.Choose(null, null, null, null, migrated) is null, "nothing saved: the defaults");
            // Without a usable draft (none, damaged or newer): the update ran now, so the applied profile gets it and is kept as the draft.
            Require(StartProfile.Choose(applied, exe, lua, null, migrated) is { SaveDraft: true, Status: StartProfile.AppliedStatus, Dcs: exe } s1 && s1.Profile == migrated, "applied without a draft: automatic, saved as the draft (NVIDIA: nothing changes, the applied line)");
            { var gpus = GpuInfo.Adapters; try { GpuInfo.Adapters = () => [new("AMD Radeon RX 7900 XTX", "AMD", "31.0")];
                Require(StartProfile.Choose(applied, exe, lua, null, migrated) is { SaveDraft: true, Status: StartProfile.EmulatedListsStatus } && StartProfile.Choose(applied, exe, lua, Draft(on), migrated) is { Status: StartProfile.EmulatedListsStatus, SaveDraft: false }, "AMD only: it turns on, said plainly"); }
              finally { GpuInfo.Adapters = gpus; } }
            Require(StartProfile.Choose(applied, exe, lua, null, null) is { SaveDraft: false, Status: StartProfile.AppliedStatus } s2 && s2.Profile == applied, "the update ran earlier: the applied profile as it is");
            Require(StartProfile.Choose(on, exe, lua, null, null) is { SaveDraft: false } s3 && s3.Profile == on, "applied already automatic: nothing to save");
            // The migrated draft equals the applied profile but for this setting: said plainly, not "differs".
            Require(StartProfile.Choose(applied, exe, lua, Draft(on), migrated) is { Status: StartProfile.AppliedStatus, SaveDraft: false } s4 && s4.Profile.EngineRecordersEmulatedLists is null, "only the update differs: not \"differs\"");
            Require(StartProfile.Choose(applied, exe, lua, Draft(on with { FrameGen = FrameGeneration.Nvidia }), migrated)!.Status.Contains("differs", StringComparison.Ordinal), "other changes too: the draft differs");
            Require(StartProfile.Choose(applied, exe, lua, Draft(on), null)!.Status.Contains("differs", StringComparison.Ordinal), "a later start (no update now): the draft differs until Launch DCS applies it");
            Require(StartProfile.Choose(applied, exe, lua, Draft(applied), null) is { Status: StartProfile.AppliedStatus } s5 && s5.Profile == applied, "a draft equal to the applied profile: the applied one");
            Require(StartProfile.Choose(null, null, null, Draft(on, null), null) is { Dcs: null, Status: "Your last draft is back. Launch DCS applies it." }, "no applied profile: the draft");
        });
        Test("A start without a usable draft shows the active preset, and the first edit never writes the applied profile over it", () =>
        {
            var applied = new VrProfile { QuadSharpening = 0.2 }; var night = new VrProfile { QuadSharpening = 0.7, ColorFixSaturation = 1.4 };
            const string exe = @"C:\DCS\bin\DCS.exe", lua = @"C:\SG\Config\options.lua";
            foreach (var (name, broken) in new[] { ("broken", true), ("missing", false) })
            {
                var state = Path.Combine(root, "start-draft", name); var drafts = new DraftStore(state); var presets = new PresetStore(state);
                AtomicFile.WriteText(presets.PathOf("Night"), JsonData.Serialize(night)); presets.SetActive("Night");
                if (broken) File.WriteAllText(drafts.Path, "{ \"profile\": { \"aSettingOfANewerVersion\": 1 } }");
                var log = new List<string>();
                var start = StartProfile.Choose(applied, exe, lua, drafts.AtStart(presets, exe, lua, log.Add, out var from, out var held), null)!;
                // The pilot changes one setting of what is on screen.
                Require(drafts.SaveEdit(presets, held, start.Profile with { QuadSharpening = 0.5 }, start.Dcs, start.Options) == "Night" && from == "Night", name + ": the preset is still the one edits go into");
                var now = JsonData.Deserialize<VrProfile>(File.ReadAllText(presets.PathOf("Night")));
                Require(ControlService.SameDraft(now, ProfileValidation.ResolveFeatures(night) with { QuadSharpening = 0.5 }), name + ": the preset with that one change: " + string.Join(", ", ControlService.ChangedSettings(now, night)));
                Require(start.Dcs == exe && start.Options == lua && log.Any(l => l.Contains("Night")), string.Join(" / ", log));
            }
            // The preset cannot be read either: its file stays as it is, and it is no longer active.
            foreach (var locked in new[] { false, true })
            {
                var state = Path.Combine(root, "start-draft", locked ? "locked" : "unreadable"); var drafts = new DraftStore(state); var presets = new PresetStore(state);
                AtomicFile.WriteText(presets.PathOf("Night"), "{ \"aSettingOfANewerVersion\": 1 }"); presets.SetActive("Night");
                bool held; SavedDraft? draft; string? from;
                // Locked: active.txt cannot be removed now, so the preset stays named there; edits keep out of it in this session.
                using (locked ? new FileStream(Path.Combine(presets.Root, "active.txt"), FileMode.Open, FileAccess.Read, FileShare.Read) : null) draft = drafts.AtStart(presets, exe, lua, null, out from, out held);
                Require(draft is null && from is null && held == locked && (presets.Active is null) == !locked, "the start: " + locked);
                Require(drafts.SaveEdit(presets, held, applied, exe, lua) is null && File.ReadAllText(presets.PathOf("Night")) == "{ \"aSettingOfANewerVersion\": 1 }", "the preset's bytes: " + locked);
                Require(drafts.Load()!.Profile.QuadSharpening == 0.2, "the edit is the draft");
            }
            // A usable draft, or no preset at all: as before.
            var plain = Path.Combine(root, "start-draft", "plain"); var store = new DraftStore(plain); var none = new PresetStore(plain);
            Require(store.AtStart(none, exe, lua, null, out _, out var free) is null && !free && !Directory.Exists(none.Root), "nothing saved");
            store.Save(night, exe, lua); Require(store.AtStart(none, null, null, null, out var no, out _)!.Dcs == exe && no is null, "the draft");
        });
        Test("Profile migrations of 0.7.5: real 0.7.3 and 0.7.4 files (draft, presets, the applied profile) get Skip unused effects on and both eyes in parallel off once; DLSS auto exposure keeps what they wrote", () =>
        {
            // DLSS auto exposure: on by default again (pilot, 2026-12-06); the trial's dlss-auto-exposure-off update is retired, so
            // a 0.7.4 true stays true and a false (turned off by hand) stays false.
            // tests/DcsVr.Tests/fixtures/profiles-0.7.x: written by the v0.7.3-preview and v0.7.4-preview tags' own DcsVr.Core
            // (JsonData.Serialize of a SavedDraft and of presets): an everyday Pimax + NVIDIA frame generation profile with Engine
            // Optimizations (and in 0.7.4 DLSS improvements on, so every part is written, auto exposure true), the defaults, Skip
            // unused effects turned on by hand, and in 0.7.4 the switch off with one part changed and auto exposure turned off by
            // hand. applied-profile.json is what Launch DCS left in managed\profiles\<id>\profile.json. migrations.json as 0.7.4
            // left it: the 0.7.1 update done.
            System.Text.Json.Nodes.JsonObject Node(string path, bool inDraft) { var n = System.Text.Json.Nodes.JsonNode.Parse(File.ReadAllText(path))!.AsObject(); return inDraft ? n["profile"]!.AsObject() : n; }
            VrProfile Load(string path, bool inDraft) => JsonData.Deserialize<VrProfile>(Node(path, inDraft).ToJsonString());
            foreach (var version in new[] { "0.7.3", "0.7.4" })
            {
                var is074 = version == "0.7.4";
                var fixture = Path.Combine(workspace, "tests/DcsVr.Tests/fixtures/profiles-" + version);
                var state = Path.GetFullPath(Path.Combine(root, "migration-075-" + version)); if (Directory.Exists(state)) Directory.Delete(state, true);
                Directory.CreateDirectory(Path.Combine(state, "presets"));
                File.Copy(Path.Combine(fixture, "draft.json"), Path.Combine(state, "draft.json"));
                foreach (var file in Directory.GetFiles(Path.Combine(fixture, "presets"))) File.Copy(file, Path.Combine(state, "presets", Path.GetFileName(file)));
                var appliedPath = Path.Combine(state, "managed", "profiles", "pimax-framegen", "profile.json");
                Directory.CreateDirectory(Path.GetDirectoryName(appliedPath)!); File.Copy(Path.Combine(fixture, "applied-profile.json"), appliedPath);
                File.WriteAllText(ProfileMigrations.MarkerPath(state), "{\"done\": [\"recorders-emulated-lists-on\"], \"pending\": {}}");
                // A preset of the first 0.7.4 preview builds (separate DLSS switches, no "dlssImprovements"): auto exposure was switched on by hand there.
                var previewSwitches = "{\"id\": \"pimax-framegen\", \"name\": \"Preview\", \"frameGen\": \"Nvidia\", \"engineOptimizations\": true, \"engineIdleEffectSkip\": true, \"dlssAutoExposure\": true}";
                if (is074) File.WriteAllText(Path.Combine(state, "presets", "Preview switches.json"), previewSwitches);
                // Generate both eyes in parallel switched on by hand (0.7.0-0.7.4 wrote the key always): the parallel-eyes-off update turns it off.
                var daily0 = Path.Combine(state, "presets", "Daily.json");
                File.WriteAllText(Path.Combine(state, "presets", "Both eyes.json"), File.ReadAllText(daily0).Replace("\"frameGenParallelEyes\": false", "\"frameGenParallelEyes\": true"));
                var files = new[] { "draft.json" }.Concat(Directory.GetFiles(Path.Combine(state, "presets")).Select(f => Path.Combine("presets", Path.GetFileName(f)))).ToArray();
                var before = files.ToDictionary(f => f, f => (Text: File.ReadAllText(Path.Combine(state, f)), Profile: Load(Path.Combine(state, f), f == "draft.json")));
                var appliedText = File.ReadAllText(appliedPath);
                var log = new List<string>();

                var ran = ProfileMigrations.Run(state, log.Add);
                Require(ran.SequenceEqual([ProfileMigrations.IdleEffectSkipOn, ProfileMigrations.ParallelEyesOff, ProfileMigrations.FoveatedSrPeriphery, ProfileMigrations.PimaxFineKept, ProfileMigrations.HorizontalFromAhead]), version + ": the new updates run (the Foveated SR one changes none of these Quad Views profiles), the 0.7.1 one stays done: " + string.Join(",", ran));
                Require(File.ReadAllText(appliedPath) == appliedText, version + ": the applied profile's own file is never rewritten (part of the install record)");
                foreach (var file in files)
                {
                    var path = Path.Combine(state, file); var inDraft = file == "draft.json";
                    var old = before[file]; var now = Load(path, inDraft);
                    var oldNode = System.Text.Json.Nodes.JsonNode.Parse(old.Text)!.AsObject(); var oldProfile = inDraft ? oldNode["profile"]!.AsObject() : oldNode;
                    // What the pilot decided: Skip unused effects off goes on, both eyes in parallel goes off; auto exposure as written.
                    var expected = old.Profile with { EngineIdleEffectSkip = true, FrameGenParallelEyes = false };
                    Require(ControlService.SameDraft(now, expected) && now.DlssAutoExposure == old.Profile.DlssAutoExposure, $"{version} {file}: only the two settings changed");
                    // The earlier version still reads it: the same keys in the same order, every other value as written.
                    var nowNode = Node(path, inDraft);
                    Require(nowNode.Select(p => p.Key).SequenceEqual(oldProfile.Select(p => p.Key)), $"{version} {file}: the same keys as {version} wrote");
                    foreach (var (key, value) in oldProfile)
                        if (key is not ("engineIdleEffectSkip" or "frameGenParallelEyes"))
                            Require(System.Text.Json.Nodes.JsonNode.DeepEquals(value, nowNode[key]), $"{version} {file}: {key} unchanged");
                    if (inDraft)
                    {
                        var draft = new DraftStore(state).Load()!;
                        Require(draft.Dcs == JsonData.Deserialize<SavedDraft>(old.Text).Dcs && draft.Options == JsonData.Deserialize<SavedDraft>(old.Text).Options, version + ": the draft keeps its DCS files");
                    }
                }
                var daily = Load(Path.Combine(state, "presets", "Daily.json"), false);
                Require(daily.EngineIdleEffectSkip && daily.UsesIdleEffectSkip && daily.UsesDlssAutoExposure == is074 && daily.DlssImprovements == is074, version + ": the everyday preset: Skip unused effects runs, DLSS improvements and its auto exposure as they were");
                Require(Load(Path.Combine(state, "presets", "Defaults.json"), false).EngineIdleEffectSkip, version + ": the defaults preset: Skip unused effects on");
                Require(ControlService.SameDraft(Load(Path.Combine(state, "presets", "Skip on.json"), false), before[Path.Combine("presets", "Skip on.json")].Profile), version + ": Skip unused effects turned on by hand: nothing to change");
                if (is074)
                {
                    var switchOff = Load(Path.Combine(state, "presets", "Switch off.json"), false);
                    Require(!switchOff.DlssImprovements && switchOff.DlssAutoExposure && !switchOff.DlssEdgeRepairGlass && switchOff.DlssEdgeRepair, "0.7.4: switch off with a part changed: auto exposure on as written, the rest as it was");
                    Require(!Load(Path.Combine(state, "presets", "Exposure off.json"), false).DlssAutoExposure, "0.7.4: auto exposure turned off by hand stays off");
                    var preview = Load(Path.Combine(state, "presets", "Preview switches.json"), false);
                    Require(File.ReadAllText(Path.Combine(state, "presets", "Preview switches.json")) == previewSwitches && preview.DlssImprovements && preview.DlssAutoExposure, "a first preview build's separate switch: left alone (a choice, and false would turn DLSS improvements off)");
                }
                Require(log.Any(l => l.Contains(ProfileMigrations.IdleEffectSkipOn) && l.Contains("Skip unused effects is now on") && l.Contains("draft.json") && l.Contains("Daily.json"))
                    && !log.Any(l => l.Contains(ProfileMigrations.DlssAutoExposureOff))
                    && log.Any(l => l.Contains(ProfileMigrations.ParallelEyesOff) && l.Contains("Both eyes.json") && !l.Contains("Daily.json")), version + ": app.log names each update and its files: " + string.Join(" | ", log));
                var record = System.Text.Json.JsonDocument.Parse(File.ReadAllText(ProfileMigrations.MarkerPath(state))).RootElement;
                Require(record.GetProperty("done").EnumerateArray().Select(e => e.GetString()).SequenceEqual(ProfileMigrations.All) && !record.GetProperty("pending").EnumerateObject().Any(), version + ": recorded done");

                // The applied profile as the editor shows it: with this start's updates; the migrated draft differs only by them.
                var applied = JsonData.Deserialize<VrProfile>(appliedText);
                var migratedApplied = ProfileMigrations.Applied(appliedText, ran)!;
                Require(migratedApplied is not null && ControlService.SameDraft(migratedApplied, applied with { EngineIdleEffectSkip = true }) && migratedApplied.DlssAutoExposure == applied.DlssAutoExposure, version + ": the applied profile with the updates");
                const string status = "Skip unused effects is now on; Launch DCS applies it.";
                var savedDraft = new DraftStore(state).Load();
                Require(StartProfile.Choose(applied, savedDraft!.Dcs, savedDraft.Options, savedDraft, migratedApplied) is { SaveDraft: false } withDraft && withDraft.Status == status, version + ": the migrated draft: what changed, not \"differs\": " + StartProfile.Choose(applied, savedDraft.Dcs, savedDraft.Options, savedDraft, migratedApplied)!.Status);
                Require(StartProfile.Choose(applied, savedDraft.Dcs, savedDraft.Options, null, migratedApplied) is { SaveDraft: true } noDraft && noDraft.Profile == migratedApplied && noDraft.Status == status, version + ": without a draft: the updated applied profile, kept as the draft");

                // Never again: the pilot turns Skip unused effects off (and auto exposure off) after the update; a later start keeps it.
                var chosen = JsonData.Serialize(daily with { EngineIdleEffectSkip = false, DlssAutoExposure = false });
                File.WriteAllText(Path.Combine(state, "presets", "Daily.json"), chosen);
                Require(ProfileMigrations.Run(state, log.Add).Count == 0 && File.ReadAllText(Path.Combine(state, "presets", "Daily.json")) == chosen, version + ": never again: the pilot's choice stays");
                Directory.Delete(state, true);
            }
            // Profiles this version saves are not touched even on a state folder without the record (a new installation that
            // imported them): Skip unused effects and auto exposure are written true, their defaults.
            var fresh = Path.GetFullPath(Path.Combine(root, "migration-075-fresh")); if (Directory.Exists(fresh)) Directory.Delete(fresh, true);
            Directory.CreateDirectory(Path.Combine(fresh, "presets"));
            var mine = JsonData.Serialize(new VrProfile { EngineOptimizations = true, DlssImprovements = true });
            File.WriteAllText(Path.Combine(fresh, "presets", "Mine.json"), mine);
            Require(ProfileMigrations.Run(fresh).SequenceEqual(ProfileMigrations.All) && File.ReadAllText(Path.Combine(fresh, "presets", "Mine.json")) == mine, "this version's defaults: nothing to change");
            Directory.Delete(fresh, true);
        });
        Test("Profile migration: a state folder of the 0.7.5 trial that ran dlss-auto-exposure-off (retired) starts without error, nothing runs again, auto exposure stays as the pilot set it", () =>
        {
            Require(!ProfileMigrations.All.Contains(ProfileMigrations.DlssAutoExposureOff) && ProfileMigrations.All.SequenceEqual([ProfileMigrations.EmulatedListsOn, ProfileMigrations.IdleEffectSkipOn, ProfileMigrations.ParallelEyesOff, ProfileMigrations.FoveatedSrPeriphery, ProfileMigrations.PimaxFineKept, ProfileMigrations.HorizontalFromAhead]),
                "retired: no longer in the list");
            var state = Path.GetFullPath(Path.Combine(root, "migration-trial-075")); if (Directory.Exists(state)) Directory.Delete(state, true);
            Directory.CreateDirectory(Path.Combine(state, "presets"));
            // The pilot's folder after the trial and this version's start: every update done (the retired one included), auto
            // exposure turned on again by hand in the draft, left off (as the trial set it) in a preset.
            var mineOn = JsonData.Serialize(new VrProfile { EngineOptimizations = true, DlssImprovements = true, DlssAutoExposure = true });
            var leftOff = JsonData.Serialize(new VrProfile { EngineOptimizations = true, DlssImprovements = true, DlssAutoExposure = false });
            new DraftStore(state).Save(JsonData.Deserialize<VrProfile>(mineOn), @"C:\DCS\bin\DCS.exe", null);
            File.WriteAllText(Path.Combine(state, "presets", "Night.json"), leftOff);
            var draftText = File.ReadAllText(Path.Combine(state, "draft.json"));
            var trialRecord = "{\"done\": [\"recorders-emulated-lists-on\", \"dlss-auto-exposure-off\", \"idle-effect-skip-on\", \"parallel-eyes-off\", \"foveated-sr-periphery\", \"pimax-fine-size-kept\", \"horizontal-position-from-ahead\", \"water-skip-on\"], \"pending\": {}, \"seen\": {}}";
            File.WriteAllText(ProfileMigrations.MarkerPath(state), trialRecord);
            var log = new List<string>();
            Require(ProfileMigrations.Run(state, log.Add).Count == 0 && log.Count == 0, "nothing runs, nothing logged: " + string.Join(" | ", log));
            Require(File.ReadAllText(Path.Combine(state, "draft.json")) == draftText && File.ReadAllText(Path.Combine(state, "presets", "Night.json")) == leftOff
                && new DraftStore(state).Load()!.Profile.UsesDlssAutoExposure && !JsonData.Deserialize<VrProfile>(leftOff).DlssAutoExposure, "the pilot's on stays on, a preset's off stays off");
            Require(File.ReadAllText(ProfileMigrations.MarkerPath(state)) == trialRecord && ProfileMigrations.DoneIn(state).Contains(ProfileMigrations.DlssAutoExposureOff)
                && ProfileMigrations.All.All(ProfileMigrations.DoneIn(state).Contains), "the record kept as it is (the retired id stays done)");
            var started = ProfileMigrations.AtStart(state, null, log.Add);
            Require(started is { Ran.Count: 0, MigratedApplied: null }, "the app's and the CLI's start: nothing");
            // The trial left it pending (a locked file then): no error, and the retired update never runs on that file.
            File.WriteAllText(ProfileMigrations.MarkerPath(state), "{\"done\": [\"recorders-emulated-lists-on\", \"idle-effect-skip-on\", \"parallel-eyes-off\", \"foveated-sr-periphery\", \"pimax-fine-size-kept\", \"horizontal-position-from-ahead\", \"water-skip-on\"], \"pending\": {\"dlss-auto-exposure-off\": [\"presets\\\\Day.json\"]}, \"seen\": {}}");
            var day = JsonData.Serialize(new VrProfile { EngineOptimizations = true, DlssImprovements = true, DlssAutoExposure = true });
            File.WriteAllText(Path.Combine(state, "presets", "Day.json"), day);
            Require(ProfileMigrations.Run(state, log.Add).Count == 0 && File.ReadAllText(Path.Combine(state, "presets", "Day.json")) == day, "a retired update left pending: never run");
            // A 0.7.4 profile imported now keeps its auto exposure (no update of an import turns it off).
            var from074 = "{\"engineOptimizations\": true, \"dlssImprovements\": true, \"dlssAutoExposure\": true, \"dlssEdgeRepair\": true, \"dlssLightMotion\": true, \"dlssEdgeRepairEffects\": true, \"dlssEdgeRepairGlass\": true}";
            Require(JsonData.Deserialize<VrProfile>(ProfileMigrations.ForImport(from074, new DateTime(2026, 12, 1, 0, 0, 0, DateTimeKind.Utc))).UsesDlssAutoExposure, "an imported 0.7.4 profile: auto exposure stays on");
            Directory.Delete(state, true);
        });
        Test("Go back and update again: the files the earlier version left get the profile update, presets saved by this version keep their value", () =>
        {
            var six = ReleaseFixture("migration-back-6", "0.6.6-preview", "six"); var seven = ReleaseFixture("migration-back-7", "0.6.7-preview", "seven");
            var target = Path.Combine(root, "rollback/migration/app"); var installer = new ApplicationInstaller(target);
            var old = JsonData.Serialize(new VrProfile { EngineOptimizations = true, EngineRecordersEmulatedLists = false });
            var state = RollbackState("migration", "{\"profile\": " + old + ", \"dcs\": null, \"options\": null, \"savedAt\": \"2026-11-20T10:00:00+00:00\"}", ("Day.json", old));
            var settings = new AppSettingsStore(state); var now = new DateTimeOffset(2026, 11, 25, 12, 0, 0, TimeSpan.Zero);
            installer.Install(six, stateRoot: state); installer.Install(seven, stateRoot: state);
            bool On(string relative) => JsonData.Deserialize<VrProfile>(relative == "draft.json" ? System.Text.Json.JsonDocument.Parse(File.ReadAllText(Path.Combine(state, relative))).RootElement.GetProperty("profile").GetRawText() : File.ReadAllText(Path.Combine(state, relative))).EngineRecordersEmulatedLists is null;
            // The new version: the update runs; the pilot then saves a preset with it off.
            Require(new Rollback(state, target, "0.6.7-preview", () => now).Reconcile(settings).ReturnedPresets.Count == 0 && ProfileMigrations.Run(state).SequenceEqual(ProfileMigrations.All) && On("draft.json") && On("presets/Day.json"), "updated");
            File.WriteAllText(Path.Combine(state, "presets", "Night.json"), old);
            // Go back: the earlier version gets its own files (no record), this version's are set aside with the record.
            new Rollback(state, target, "0.6.7-preview", () => now.AddDays(1)).Prepare("0.6.6-preview", settings);
            Require(!File.Exists(ProfileMigrations.MarkerPath(state)) && File.Exists(Path.Combine(state, "versions", "0.6.7-preview", ProfileMigrations.FileName)) && !On("draft.json") && !On("presets/Day.json"), "the earlier version: its files, no record");
            installer.Install(six);
            Require(new Rollback(state, target, "0.6.6-preview", () => now.AddDays(2)).Reconcile(settings).Undone == false, "the earlier version runs");
            // Update again: the earlier version's files are updated; Night (saved by this version, off) comes back as it was.
            installer.Install(seven, stateRoot: state);
            var reconciled = new Rollback(state, target, "0.6.7-preview", () => now.AddDays(3)).Reconcile(settings);
            Require(reconciled.ReturnedPresets.SequenceEqual(["Night"]) && reconciled.ReturnedDone["Night"].SequenceEqual(ProfileMigrations.All)
                && ProfileMigrations.Run(state, returned: reconciled.ReturnedDone).SequenceEqual(ProfileMigrations.All), "the update runs again on return; Night's copy had every update done");
            Require(On("draft.json") && On("presets/Day.json") && !On("presets/Night.json"), "the earlier version's files on; the returned preset keeps the pilot's off");
        });
        Test("Profile migration (REVIEW_R5): presets an earlier version saved come back updated, imports written before a change get it, a file saved after a failed try keeps its value", () =>
        {
            var state = Path.GetFullPath(Path.Combine(root, "migration-r5")); if (Directory.Exists(state)) Directory.Delete(state, true);
            Directory.CreateDirectory(Path.Combine(state, "presets"));
            // As 0.7.0 saved it: Multi-threading without driver support false, Skip unused effects false (both written).
            var old = JsonData.Serialize(new VrProfile { EngineOptimizations = true, EngineRecordersEmulatedLists = false, EngineIdleEffectSkip = false });
            bool Updated(string text) => JsonData.Deserialize<VrProfile>(text) is { EngineRecordersEmulatedLists: null, EngineIdleEffectSkip: true };
            // Every update done here already; two presets come back from set-aside copies: one an earlier version saved (its copy
            // has no record), one this version saved (its copy's record lists every update).
            Require(ProfileMigrations.Run(state).SequenceEqual(ProfileMigrations.All), "recorded");
            File.WriteAllText(Path.Combine(state, "presets", "Kept.json"), old); File.WriteAllText(Path.Combine(state, "presets", "Mine.json"), old);
            var returned = new Dictionary<string, IReadOnlyCollection<string>> { ["Kept"] = [], ["Mine"] = ProfileMigrations.All };
            var log = new List<string>();
            Require(ProfileMigrations.Run(state, log.Add, returned).Count == 0, "nothing new runs for the applied profile");
            Require(Updated(File.ReadAllText(Path.Combine(state, "presets", "Kept.json"))) && File.ReadAllText(Path.Combine(state, "presets", "Mine.json")) == old,
                "the preset an earlier version saved gets every update; the one this version saved keeps its values");
            Require(log.Any(l => l.Contains("Kept.json")) && !log.Any(l => l.Contains("Mine.json")), "app.log names the updated preset: " + string.Join(" | ", log));
            var copy = Path.Combine(root, "migration-r5-copy"); Directory.CreateDirectory(copy);
            Require(ProfileMigrations.DoneIn(copy).Count == 0, "a copy without a record: no update done there");
            File.Copy(ProfileMigrations.MarkerPath(state), ProfileMigrations.MarkerPath(copy));
            Require(ProfileMigrations.DoneIn(copy).SequenceEqual(ProfileMigrations.All), "a copy with this version's record: every update done");
            File.WriteAllText(ProfileMigrations.MarkerPath(copy), "{ damaged");
            Require(ProfileMigrations.DoneIn(copy).SequenceEqual(ProfileMigrations.All), "a damaged record counts as done");
            Directory.Delete(copy, true);

            // Import: a file written before a change gets it; one written after keeps its values (it may be the pilot's choice).
            Require(Updated(ProfileMigrations.ForImport(old, new DateTime(2026, 11, 20, 0, 0, 0, DateTimeKind.Utc))), "written before every change: every update");
            var between = JsonData.Deserialize<VrProfile>(ProfileMigrations.ForImport(old, new DateTime(2026, 12, 1, 0, 0, 0, DateTimeKind.Utc)));
            Require(between is { EngineRecordersEmulatedLists: false, EngineIdleEffectSkip: true }, "written by 0.7.4: only the 0.7.5 updates");
            // "After" is the release of the version with the change (0.7.5: 7 Dec 13:42:59 UTC), not its commit (5 Dec): 0.7.4 was
            // the current version until then (audit 2026-12-12, 02 F2).
            Require(JsonData.Deserialize<VrProfile>(ProfileMigrations.ForImport(old, new DateTime(2026, 12, 6, 0, 0, 0, DateTimeKind.Utc))) is { EngineRecordersEmulatedLists: false, EngineIdleEffectSkip: true },
                "written by 0.7.4 on 6 Dec, after the commits: still the 0.7.5 updates");
            Require(ProfileMigrations.ForImport(old, new DateTime(2026, 12, 7, 13, 43, 0, DateTimeKind.Utc)) == old, "written after the changes: as it is");
            var exported = Path.Combine(root, "migration-r5-export.json"); File.WriteAllText(exported, old);
            File.SetLastWriteTimeUtc(exported, new DateTime(2026, 12, 2, 18, 0, 0, DateTimeKind.Utc));
            var service = new ControlService(root, Path.Combine(root, "migration-r5-service"));
            var importLog = new List<string>();
            Require(service.LoadProfile(exported, imported: true, log: importLog.Add).EngineIdleEffectSkip && !service.LoadProfile(exported).EngineIdleEffectSkip
                && importLog.Any(l => l.Contains(ProfileMigrations.IdleEffectSkipOn)), "Import of a 0.7.4 export gets the update; --profile reads the file as it is");

            // A file locked at the start (readable) and saved by the app in that session: the next start leaves it as it is.
            var fresh = Path.GetFullPath(Path.Combine(root, "migration-r5-locked")); if (Directory.Exists(fresh)) Directory.Delete(fresh, true);
            Directory.CreateDirectory(Path.Combine(fresh, "presets"));
            string P(string name) => Path.Combine(fresh, "presets", name + ".json");
            foreach (var name in new[] { "Saved", "Untouched", "Hidden" }) File.WriteAllText(P(name), old);
            using (new FileStream(P("Saved"), FileMode.Open, FileAccess.Read, FileShare.Read))
            using (new FileStream(P("Untouched"), FileMode.Open, FileAccess.Read, FileShare.Read))
            using (new FileStream(P("Hidden"), FileMode.Open, FileAccess.Read, FileShare.None))
                Require(ProfileMigrations.Run(fresh).Count == 0, "three files locked: not done yet");
            var chosen = JsonData.Serialize(new VrProfile { Name = "Chosen", EngineOptimizations = true, EngineRecordersEmulatedLists = false, EngineIdleEffectSkip = false });
            File.WriteAllText(P("Saved"), chosen);
            File.WriteAllText(P("Hidden"), chosen); File.SetLastWriteTimeUtc(P("Hidden"), DateTime.UtcNow.AddMinutes(1));
            var lockedLog = new List<string>();
            Require(ProfileMigrations.Run(fresh, lockedLog.Add).SequenceEqual(ProfileMigrations.All), "the next start: done");
            Require(File.ReadAllText(P("Saved")) == chosen && File.ReadAllText(P("Hidden")) == chosen && Updated(File.ReadAllText(P("Untouched"))),
                "saved after the failed try (readable or not then): the pilot's values stay; the file nobody saved is updated");
            // Saved (readable while locked) had nothing to change for parallel-eyes-off (both eyes off), so only two of the updates
            // were waiting on it; Hidden (unreadable) waited on all of them.
            Require(lockedLog.Count(l => l.Contains("was saved after the update could not write it")) == ProfileMigrations.All.Count + 2, "app.log says why: " + string.Join(" | ", lockedLog));

            // The start the app and the CLI's launch share: the applied profile with this start's updates.
            var atStart = Path.GetFullPath(Path.Combine(root, "migration-r5-start")); if (Directory.Exists(atStart)) Directory.Delete(atStart, true);
            Directory.CreateDirectory(atStart); var appliedPath = Path.Combine(atStart, "profile.json"); File.WriteAllText(appliedPath, old);
            var started = ProfileMigrations.AtStart(atStart, appliedPath, null);
            Require(started.Ran.SequenceEqual(ProfileMigrations.All) && started.MigratedApplied is { EngineRecordersEmulatedLists: null, EngineIdleEffectSkip: true } && File.ReadAllText(appliedPath) == old,
                "the applied profile with the updates (its file unchanged)");
            Require(ProfileMigrations.AtStart(atStart, appliedPath, null) is { Ran.Count: 0, MigratedApplied: null }, "a later start (the app after a CLI launch): nothing again");
            Directory.Delete(state, true); Directory.Delete(fresh, true); Directory.Delete(atStart, true);
        });
        Test("Legacy launch profiles remain readable", () => Require(JsonData.Deserialize<LaunchConfiguration>("{\"executable\":\"DCS.exe\",\"environment\":{}}").Dependencies is null));
        Test("Profiles saved with settings that no longer exist still load", () =>
        {
            // Earlier versions saved self-reported limiters, an experimental consent and a Sboys folder; scripts may still send them.
            var profile = ProfilePresets.All[1];
            var obsolete = "\"externalLimiter\": \"Active\", \"externalLimiterFps\": 30, \"runtimeReprojection\": \"Off\", \"experimentalAcknowledged\": true, \"sboysDriverDirectory\": \"C:\\\\Sboys\", \"ExperimentalAcknowledged\": false, \"tracking\": \"Slam\", ";
            var json = JsonData.Serialize(profile).Insert(1, obsolete);
            Require(JsonData.Deserialize<VrProfile>(json) == profile, "profile.json");
            // The headset tracking every profile carried up to 0.6.6, whatever it said and however the key was cased.
            foreach (var tracking in new[] { "\"tracking\": \"Unknown\", ", "\"tracking\": \"Lighthouse\", ", "\"Tracking\": \"Slam\", ", "\"tracking\": null, " })
                Require(JsonData.Deserialize<VrProfile>(JsonData.Serialize(profile).Insert(1, tracking)) == profile, "a profile saved with " + tracking);
            var draft = new SavedDraft(profile, null, null, DateTimeOffset.UnixEpoch);
            var draftJson = JsonData.Serialize(draft).Replace("\"profile\": {", "\"profile\": {" + obsolete);
            Require(draftJson.Contains("sboysDriverDirectory") && JsonData.Deserialize<SavedDraft>(draftJson).Profile == profile, "draft.json");
            Throws<System.Text.Json.JsonException>(() => JsonData.Deserialize<VrProfile>(JsonData.Serialize(profile).Insert(1, "\"notASetting\": 1, ")));
        });
        Test("Profiles from 0.7.8 in 0.8: Skip hidden water stays as each one has it, also after a 0.8 trial's update; the new defaults come by themselves", () =>
        {
            // As 0.7.8 wrote it: engineWaterSkip always, none of 0.8's keys.
            static string By078(VrProfile p) { var n = System.Text.Json.Nodes.JsonNode.Parse(JsonData.Serialize(p))!.AsObject(); foreach (var key in new[] { "engineEmptyItemSkip", "engineTreeCull", "engineComputeCull", "frameGenTripleDepthKeep" }) n.Remove(key); return n.ToJsonString(); }
            var state = Path.GetFullPath(Path.Combine(root, "migration-080")); if (Directory.Exists(state)) Directory.Delete(state, true);
            Directory.CreateDirectory(Path.Combine(state, "presets"));
            string P(string name) => Path.Combine(state, "presets", name + ".json");
            VrProfile Load(string name) => JsonData.Deserialize<VrProfile>(File.ReadAllText(P(name)));
            string off = By078(new VrProfile { EngineOptimizations = true }), on = By078(new VrProfile { EngineOptimizations = true, EngineWaterSkip = true });
            File.WriteAllText(P("Off"), off); File.WriteAllText(P("On"), on);
            // "water-skip-on": an update of the 0.8 trials that was taken out again before the release.
            File.WriteAllText(ProfileMigrations.MarkerPath(state), JsonData.Serialize(new { done = ProfileMigrations.All.Append("water-skip-on"), pending = new { } }));
            Require(ProfileMigrations.Run(state).Count == 0 && File.ReadAllText(P("Off")) == off && File.ReadAllText(P("On")) == on, "no update: the files stay as they are");
            Require(Load("Off") is { UsesWaterSkip: false, UsesEmptyItemSkip: true, UsesTreeCull: true, EngineComputeCull: null }, "off stays off; the other new defaults");
            Require(Load("On") is { UsesWaterSkip: true, UsesEmptyItemSkip: true } && ConfigurationWriters.DcsQvCull(Load("On")).Contains("SkipHiddenWater=3"), "the pilot's own on stays on");
            var before = new DateTime(2026, 12, 21, 0, 0, 0, DateTimeKind.Utc);
            Require(ProfileMigrations.ForImport(off, before) == off && ProfileMigrations.ForImport(on, before) == on, "imported: as it is");
            Require(ProfilePresets.All.All(p => p is { EngineWaterSkip: false, EngineEmptyItemSkip: true, EngineComputeCull: null }), "the built-in presets");
            Directory.Delete(state, true);
        });
        Test("Three views is parked in 0.7: a profile saved with engineThreeViews=true loads and writes no ThreeViews key", () =>
        {
            var json = JsonData.Serialize(new VrProfile { EngineOptimizations = true, FrameGen = FrameGeneration.Off, QuadViews = QuadProvider.QuadViewsFoveated });
            Require(json.Contains("\"engineThreeViews\": false"), "The saved key is still there (profiles keep it)");
            var loaded = JsonData.Deserialize<VrProfile>(json.Replace("\"engineThreeViews\": false", "\"engineThreeViews\": true"));
            Require(loaded.EngineThreeViews, "The saved value still loads (the key is kept, not refused)");
            foreach (var p in new[] { loaded, loaded with { FrameGen = FrameGeneration.Nvidia } })
            {
                var ini = ConfigurationWriters.DcsQvCull(p);
                Require(!ini.Contains("ThreeViews"), "No [Views] ThreeViews key from the app");
            }
            // An earlier 0.7 build saved the derived "usesThreeViews" too: such a draft must still load.
            var earlier = JsonData.Deserialize<VrProfile>(json.Replace("\"engineThreeViews\": false", "\"engineThreeViews\": true, \"usesThreeViews\": true"));
            Require(earlier.EngineThreeViews && !ConfigurationWriters.DcsQvCull(earlier).Contains("ThreeViews"), "A draft with usesThreeViews loads and writes no ThreeViews key");
        });
        Test("Profiles from 0.6.7 load in 0.7: without the 0.7 settings (and with 0.6.7's headset tracking key) they take the 0.7 defaults", () =>
        {
            // The settings new in 0.7 (VrProfile on foveated-fg, the 0.6.7 line, has none of them).
            string[] new07 = ["frameGenParallelEyes", "quadEdgeMatch", "quadSaccadeTail", "quadLostGazeEase", "engineFastShaderPaths",
                "engineThreeViews", "engineWaterSkip", "engineIdleEffectSkip"];
            var node = System.Text.Json.Nodes.JsonNode.Parse(JsonData.Serialize(new VrProfile { QuadViews = QuadProvider.QuadViewsFoveated, FrameGen = FrameGeneration.Nvidia, FrameGenFoveated = true }))!.AsObject();
            foreach (var key in new07) Require(node.Remove(key), "0.7 still writes " + key);
            node["tracking"] = "None";
            var loaded = JsonData.Deserialize<VrProfile>(node.ToJsonString());
            var defaults = new VrProfile();
            Require(!loaded.FrameGenParallelEyes && !loaded.QuadEdgeMatch && !loaded.EngineThreeViews
                && loaded.EngineWaterSkip == defaults.EngineWaterSkip, "the off-by-default 0.7 settings are off");
            Require(loaded.QuadSaccadeTail == defaults.QuadSaccadeTail && loaded.QuadLostGazeEase == defaults.QuadLostGazeEase
                && loaded.EngineFastShaderPaths == defaults.EngineFastShaderPaths && loaded.EngineIdleEffectSkip == defaults.EngineIdleEffectSkip,
                "the on-by-default 0.7 settings take the 0.7 defaults (Skip unused effects on since the small exact levers round)");
            Require(loaded.UsesFoveatedFrameGen && ConfigurationWriters.QuadViews(loaded).Contains("\ndcsvr_two_layers=2\ndcsvr_two_layers_alpha=3\n"),
                "foveated frame generation from 0.6.7 is sent as Opaque focus, as every 0.7 profile");
        });
        Test("Profiles from 0.6.6 load in 0.7 (0.6.7 was not released, so 0.6.6 is the version users update from)", () =>
        {
            // VrProfile at v0.6.6-preview: none of the settings new in 0.6.7 builds or 0.7, nor the derived usesFoveatedFrameGen;
            // it still has the headset tracking key and Free unused DLSS memory (setting and derived value), on by default there.
            string[] since066 = ["frameGenFoveated", "quadVerticalOffset", "usesFoveatedFrameGen", "frameGenParallelEyes", "quadEdgeMatch",
                "quadSaccadeTail", "quadLostGazeEase", "engineFastShaderPaths", "engineThreeViews", "engineWaterSkip", "engineIdleEffectSkip", "neuralBrightnessMatch"];
            var node = System.Text.Json.Nodes.JsonNode.Parse(JsonData.Serialize(new VrProfile { QuadViews = QuadProvider.QuadViewsFoveated, FrameGen = FrameGeneration.Nvidia, EngineOptimizations = true }))!.AsObject();
            foreach (var key in since066) Require(node.Remove(key), "0.7 still writes " + key);
            node["tracking"] = "None"; node["engineReleaseIdleDlss"] = true; node["usesReleaseIdleDlss"] = true;
            var loaded = JsonData.Deserialize<VrProfile>(node.ToJsonString());
            var defaults = new VrProfile();
            Require(!loaded.FrameGenFoveated && !loaded.UsesFoveatedFrameGen && loaded.QuadVerticalOffset == defaults.QuadVerticalOffset && !loaded.NeuralBrightnessMatch,
                "a 0.6.6 profile takes the defaults of what came since: foveated frame generation off, no vertical offset");
            Require(loaded.EngineOptimizations && loaded.QuadViews == QuadProvider.QuadViewsFoveated && loaded.FrameGen == FrameGeneration.Nvidia, "its own settings are kept");
            Require(!JsonData.Serialize(loaded).Contains("ReleaseIdleDlss", StringComparison.OrdinalIgnoreCase) && !JsonData.Serialize(loaded).Contains("\"tracking\"", StringComparison.Ordinal),
                "the keys 0.7 dropped are not written back");
        });
        Test("Hide the focus edge: a profile saved without it (0.6.6, earlier 0.7 drafts) gets the flown values; out-of-range parts reach Quad Views clamped", () =>
        {
            string[] edge = ["quadHideFocusEdge", "quadGazeGlideMs", "quadFocusFadeIn", "quadKeepHistoryOnSaccade", "quadBandMatch", "quadBandMatchColor"];
            var node = System.Text.Json.Nodes.JsonNode.Parse(JsonData.Serialize(new VrProfile { QuadViews = QuadProvider.QuadViewsFoveated, Gaze = GazeMode.EyeTracked }))!.AsObject();
            foreach (var key in edge) Require(node.Remove(key), "0.7 writes " + key);
            var loaded = JsonData.Deserialize<VrProfile>(node.ToJsonString());
            Require(loaded is { QuadHideFocusEdge: true, QuadGazeGlideMs: 40, QuadFocusFadeIn: 2, QuadKeepHistoryOnSaccade: true, QuadBandMatch: 1, QuadBandMatchColor: false }, "the defaults the pilot flew");
            var text = ConfigurationWriters.QuadViews(loaded);
            static bool Has(string text, string line) => text.Split('\n').Any(l => l.Trim() == line);
            Require(Has(text, "dcsvr_gaze_glide_ms=40") && Has(text, "dcsvr_focus_fade_in=2") && Has(text, "dcsvr_temporal_saccade_reset=0") && Has(text, "dcsvr_band_match=1"), text);
            Require(ControlService.SameDraft(loaded, new VrProfile { QuadViews = QuadProvider.QuadViewsFoveated, Gaze = GazeMode.EyeTracked }), "the same draft as a fresh 0.7 one: no change to apply");
            // Values a hand-edited profile may hold: Quad Views gets them inside its own ranges, and the checks name them.
            var wild = loaded with { QuadGazeGlideMs = 500, QuadFocusFadeIn = 9, QuadBandMatch = -1, QuadBandMatchColor = true };
            var clamped = ConfigurationWriters.QuadViews(wild);
            Require(Has(clamped, "dcsvr_gaze_glide_ms=100") && Has(clamped, "dcsvr_focus_fade_in=3") && Has(clamped, "dcsvr_band_match=0") && Has(clamped, "dcsvr_band_match_color=0"), clamped);
            Require(new[] { "quad-gaze-glide", "quad-focus-fade-in", "quad-band-match" }.All(code => ProfileValidation.Validate(wild).Any(i => i.Code == code && i.Severity == IssueSeverity.Error)), "out of range");
        });
        Test("Profiles for 0.6.7: no derived value new since 0.6.7 is written (0.6.7 refuses keys it does not know); drafts that have them still load", () =>
        {
            // The derived (get-only) values 0.6.7 itself wrote, and so reads: no other may be written (checked against 0.6.7's
            // loader, branch foveated-fg, with profiles saved by this build). The 0.7 settings (frameGenParallelEyes,
            // quadEdgeMatch, quadSaccadeTail, quadLostGazeEase, engineFastShaderPaths, engineThreeViews,
            // engineWaterSkip, engineIdleEffectSkip) and the Quest 3 VD route are still unknown to 0.6.7 (docs/INTERFACE.md).
            string[] derived067 = ["boostHelperElevated", "depthBoostActiveMax", "neuralEdgeFeather", "quadSaccadeLeadMs", "usesAdaptiveCadence", "usesBoostHelper",
                "usesBundledQuadViews", "usesCentralNeuralArea", "usesCheeky", "usesColorMode", "usesColorModeKey", "usesDepthBoost", "usesEngineModule", "usesEyeTrackedVr",
                "usesFarDepth", "usesFixationDepth", "usesFoveatedDlss", "usesFoveatedFrameGen", "usesGazeDof", "usesGazePublish", "usesGVision", "usesHeadsetPanel",
                "usesHudSymbology", "usesLayerEyeDistance", "usesLowerMonitor", "usesNeuralEdgeFade", "usesPerceptionLayer", "usesPeripheryDlssPreset",
                "usesPeripheryStability", "usesPrefetchFix", "usesPupilShift", "usesQuadFocus", "usesQuadTurbo", "usesRecordersEmulatedLists", "usesReleaseIdleDlss",
                "usesSmallDcsWindow", "usesTobiiPause", "usesVisualRealism"];
            var written = System.Text.Json.Nodes.JsonNode.Parse(JsonData.Serialize(new VrProfile { QuadSaccadeTail = true, EngineWaterSkip = true }))!.AsObject().Select(k => k.Key).ToHashSet();
            var derivedWritten = typeof(VrProfile).GetProperties(System.Reflection.BindingFlags.Instance | System.Reflection.BindingFlags.Public)
                .Where(p => p.SetMethod is null && p.GetIndexParameters().Length == 0)
                .Select(p => System.Text.Json.JsonNamingPolicy.CamelCase.ConvertName(p.Name)).Where(written.Contains).ToArray();
            var extra = derivedWritten.Except(derived067).ToArray();
            Require(extra.Length == 0, "derived values 0.6.7 cannot read are written: " + string.Join(", ", extra));
            // A draft saved by an earlier 0.7 build, with them: still loads (dropped as obsolete keys).
            var json = JsonData.Serialize(new VrProfile { EngineOptimizations = true });
            var earlier = JsonData.Deserialize<VrProfile>(json.TrimEnd().TrimEnd('}') + ", \"usesWaterSkip\": false, \"usesIdleEffectSkip\": false, \"engineModuleRequired\": true, \"usesQuadSaccadeTail\": false, " +
                "\"usesQuadLostGazeEase\": false, \"usesLayerOwnGaze\": true, \"usesLayerGaze\": true, \"quadSaccadeHoldMs\": 40, \"quadSaccadeMaxExtend\": 0.35}");
            Require(earlier.EngineOptimizations && earlier.EngineModuleRequired, "an earlier 0.7 draft with the derived values loads");
            // The waiting list of live mode compares serialized drafts: a derived value is never a setting there.
            Require(!ControlService.ChangedSettings(new VrProfile { EngineOptimizations = true }, new VrProfile()).Contains("engineModuleRequired"), "engineModuleRequired is no changed setting");
        });
    }
}
