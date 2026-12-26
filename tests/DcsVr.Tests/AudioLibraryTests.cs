using System.Text;
using DcsVr.Core;

namespace DcsVr.Tests;

/// <summary>3D headphone audio: HRTF files, their import and library, the module's log and the Audio page.</summary>
static class AudioLibraryTests
{
    internal static T Throws2<T>(Action action) where T : Exception { try { action(); } catch (T e) { return e; } throw new Exception("Expected " + typeof(T).Name); }

    public static void Register()
    {
        Test("3D audio: Checks refuse values outside the module's ranges, a key in use twice, and say what happens to DCS's speaker layout", () =>
        {
            string[] Errors(VrProfile p, InventorySnapshot? i = null) => [.. ProfileValidation.Validate(p, i).Where(x => x.Severity == IssueSeverity.Error).Select(x => x.Code)];
            var on = AudioOn();
            Require(!Errors(on).Any(c => c.StartsWith("audio", StringComparison.Ordinal)) && !Errors(on).Contains("hotkey-conflict"), "the defaults are valid");
            Require(Errors(on with { HeadCircumferenceCm = 47.9 }).Contains("audio-head-size") && Errors(on with { BinauralMaxObjects = 65 }).Contains("audio-max-sounds") && Errors(on with { BinauralLevelTrimDb = 6.5 }).Contains("audio-level")
                && Errors(on with { BinauralCpuBudgetPercent = 4 }).Contains("audio-cpu") && Errors(on with { BinauralHrtf = "a/b" }).Contains("audio-hrtf") && Errors(on with { BinauralExcludeContexts = "1,x" }).Contains("audio-contexts"), "ranges");
            Require(!Errors(on with { BinauralAudio = false, HeadCircumferenceCm = 10 }).Contains("audio-head-size"), "off: not checked");
            Require(Errors(on with { AudioToggleKey = "122:6", EngineOptimizations = true }).Contains("hotkey-conflict") && Errors(on with { ColorModeKey = "117:6" }).Contains("hotkey-conflict")
                && Errors(on with { AudioToggleKey = "122:3", EngineOptimizations = true }).Contains("audio-hotkey") && !Errors(on with { AudioToggleKey = "Off", ColorModeKey = "117:6" }).Contains("hotkey-conflict"), "keys");
            var inventory = new InventorySnapshot { DcsSettings = new Dictionary<string, string> { ["sound.main_layout"] = "\"suround_7_1\"", ["sound.driver_name"] = "\"spatial\"" } };
            var issues = ProfileValidation.Validate(on, inventory);
            Require(issues.Any(i => i.Code == "audio-layout" && i.Severity == IssueSeverity.Info && i.Message.Contains("7.1") && i.Message.Contains("Stereo")) && issues.Any(i => i.Code == "audio-spatial" && i.Severity == IssueSeverity.Warning), "layout and spatial driver");
            Require(!ProfileValidation.Validate(on, new InventorySnapshot { DcsSettings = new Dictionary<string, string> { ["sound.main_layout"] = "\"stereo\"" } }).Any(i => i.Code.StartsWith("audio-", StringComparison.Ordinal)), "stereo: nothing to say");
            Require(Binaural.LayoutName("\"\"") == "Auto" && Binaural.LayoutName("suround_5_1") == "5.1" && Binaural.NameFrom("..\\My: ears?") == "_My_ ears_" && Binaural.NameFrom("default") == "default-personal" && Binaural.NameFrom("") == "personal"
                && Binaural.IsValidHrtfName(Binaural.NameFrom(new string('x', 90))) && Binaural.ExcludeContextsValue("") is null, "names and layouts");
        });
        Test("3D audio: .dcshrtf validation is hrtf_format.h's, check for check (DcsHrtfFile, the one C# reader the page and the converter share)", () =>
        {
            var good = HrtfFile.Synthetic("Test set");
            var facts = HrtfFile.Validate(good, out var why);
            Require(facts is { Directions: 145, SampleRate: 48000, Taps: 32, Personal: true, Title: "Test set", Above: true, Below: true } && why is null && Math.Abs(facts.HeadRadiusMm - 87.5) < 0.01 && facts.Warnings().Count == 0, "valid: " + why);
            // The header's constants and layout are the format's.
            var format = Path.Combine(workspace, "native/binaural/include/hrtf_format.h");
            if (File.Exists(format))
            {
                var h = File.ReadAllText(format);
                Require(h.Contains("kMagic = 0x54524844u") && h.Contains("kHeaderBytes = 256") && h.Contains("kMinTaps = 16, kMaxTaps = 512") && h.Contains("kMinDirections = 6, kMaxDirections = 16384")
                    && h.Contains("offsetof(Header, payloadFnv1a) == 48 && offsetof(Header, headerFnv1a) == 56 && offsetof(Header, name) == 64") && h.Contains("offsetof(Header, source) == 128"), "hrtf_format.h's constants");
            }
            string? Broken(Action<byte[]> damage, bool fixHeader = true, bool fixPayload = false)
            {
                var bytes = (byte[])good.Clone(); damage(bytes);
                if (fixPayload) System.Buffers.Binary.BinaryPrimitives.WriteUInt64LittleEndian(bytes.AsSpan(48), DcsVr.Core.Hrtf.DcsHrtfFile.Fnv1a(bytes.AsSpan(256)));
                if (fixHeader) System.Buffers.Binary.BinaryPrimitives.WriteUInt64LittleEndian(bytes.AsSpan(56), HeaderChecksum(bytes));
                HrtfFile.Validate(bytes, out var reason); return reason;
            }
            static ulong HeaderChecksum(byte[] b) { var h = b[..256]; h.AsSpan(56, 8).Clear(); return DcsVr.Core.Hrtf.DcsHrtfFile.Fnv1a(h); }
            void U32(byte[] b, int o, uint v) => System.Buffers.Binary.BinaryPrimitives.WriteUInt32LittleEndian(b.AsSpan(o), v);
            void F32(byte[] b, int o, float v) => System.Buffers.Binary.BinaryPrimitives.WriteSingleLittleEndian(b.AsSpan(o), v);
            Require(Broken(b => b[0] = 0) == "not an HRTF file (magic)" && Broken(b => b[4] = 2) == "unsupported version" && Broken(b => b[70] ^= 1, fixHeader: false) == "header checksum"
                && Broken(b => U32(b, 8, 1 | 64)) == "unknown flags" && Broken(b => U32(b, 8, 4)) == "not minimum phase" && Broken(b => U32(b, 12, 8000)) == "sample rate"
                && Broken(b => F32(b, 28, 0.2f)) == "head radius" && Broken(b => F32(b, 36, float.NaN)) == "front gain" && Broken(b => b.AsSpan(64, 64).Fill((byte)'a')) == "strings"
                && Broken(b => b[500] ^= 0x10) == "payload checksum" && Broken(b => F32(b, 256, 2f), fixPayload: true) == "direction not unit"
                && Broken(b => F32(b, 256 + 145 * 16, -1f), fixPayload: true) == "delay" && Broken(b => U32(b, 256 + 145 * 24, 999), fixPayload: true) == "triangle index"
                && Broken(b => F32(b, b.Length - 4, float.PositiveInfinity), fixPayload: true) == "impulse response value", "each check names its problem");
            HrtfFile.Validate(good[..^4], out var truncated); HrtfFile.Validate(new byte[100], out var small);
            Require(truncated == "file size" && small == "too small", "sizes");
        });
        Test("3D audio: SOFA import converts once into the library; a taken name, a refused file or a damaged result keeps nothing", () =>
        {
            var state = Path.Combine(root, "hrtf-library"); var library = new HrtfLibrary(state); var converter = new FixtureHrtfConverter();
            var sofa = Make("hrtf-sofa/Measured/ears.sofa", "warn: fixture"); var refused = Make("hrtf-sofa/bad.sofa", "reject: not a SimpleFreeFieldHRIR file"); var damaged = Make("hrtf-sofa/damaged.sofa", "invalid");
            var set = library.Import(sofa, "ears", converter);
            Require(set is { Name: "ears", Directions: 145, SampleRate: 48000, FromFile: "ears.sofa" } && set.Warnings.Contains("Fixture warning: the measurement distance was assumed.") && set.Coverage == 0.93 && library.List().Single().Name == "ears" && library.Contains("ears"), "imported");
            Require(!File.ReadAllText(Path.Combine(library.Folder, "ears.json")).Contains("Measured", StringComparison.Ordinal), "the SOFA file's folder is never kept");
            var taken = Throws2<HrtfNameTakenException>(() => library.Import(sofa, "EARS", converter));
            Require(taken.Suggested == "EARS 2" && taken.Name == "EARS" && converter.Calls == 1, "a taken name (in any case) is asked again before converting");
            foreach (var (file, why) in new[] { (refused, "not a SimpleFreeFieldHRIR file"), (damaged, "not valid") })
            {
                var e = Throws2<HrtfConversionException>(() => library.Import(file, "other", converter));
                Require(e.Message.Contains(why) && library.List().Count == 1 && Directory.GetFiles(library.Folder).Order().SequenceEqual(new[] { Path.Combine(library.Folder, "ears.dcshrtf"), Path.Combine(library.Folder, "ears.json") }.Order()), "nothing kept: " + e.Message);
            }
            Throws<InvalidDataException>(() => library.Import(sofa, "default", converter)); Throws<InvalidDataException>(() => library.Import(sofa, "a\\b", converter));
            Throws<InvalidDataException>(() => library.Import(Make("hrtf-sofa/ears.txt", "x"), "txt", converter));
            // A set edited or damaged on disk is no longer offered or deployed.
            var second = library.Import(sofa, "ears 2", converter); var bytes = File.ReadAllBytes(Path.Combine(library.Folder, "ears 2.dcshrtf")); bytes[300] ^= 1; File.WriteAllBytes(Path.Combine(library.Folder, "ears 2.dcshrtf"), bytes);
            Require(second.Name == "ears 2" && library.List().Select(s => s.Name).SequenceEqual(["ears"]) && library.ForDeployment().Single().Name == "ears" && !library.Contains("ears 2"), "damaged: left out");
            Require(CliHrtfConverter.MidSentence("This is not a SOFA file.") == "this is not a SOFA file." && CliHrtfConverter.MidSentence("SOFA convention unknown") == "SOFA convention unknown"
                && CliHrtfConverter.MidSentence("Data.Delay is not finite.") == "Data.Delay is not finite." && CliHrtfConverter.MidSentence("only 50 directions") == "only 50 directions", "the converter's reason continues the sentence");
            // A set read once is not read again while its file and sidecar stay the same (the page lists the library with every state reply).
            var cachedSet = library.List();
            Require(ReferenceEquals(cachedSet.Single(), library.List().Single()) && ReferenceEquals(cachedSet.Single(), new HrtfLibrary(Path.GetDirectoryName(library.Folder)!).Read(cachedSet.Single().Name)), "cached by size and time");
            File.SetLastWriteTimeUtc(Path.Combine(library.Folder, cachedSet.Single().Name + ".json"), DateTime.UtcNow.AddMinutes(1));
            Require(!ReferenceEquals(cachedSet.Single(), library.List().Single()), "read again when the sidecar changes");
            library.Delete("ears 2"); library.Delete("ears");
            Require(library.List().Count == 0 && Directory.GetFiles(library.Folder).Length == 0, "deleted");
            Throws<InvalidDataException>(() => library.Delete("default"));
            // This installation's converter through its contract interface (DcsVr.Cli hrtf-convert): a file that is no SOFA is
            // refused with its reason (not a SOFA file) and nothing is kept.
            var cli = System.Reflection.Assembly.GetExecutingAssembly().GetCustomAttributes(typeof(System.Reflection.AssemblyMetadataAttribute), false)
                .Cast<System.Reflection.AssemblyMetadataAttribute>().FirstOrDefault(a => a.Key == "DcsVrCliPath")?.Value;
            var missing = Throws2<HrtfConversionException>(() => new CliHrtfConverter(Path.Combine(root, "no-cli")).Convert(sofa, Path.Combine(root, "x.dcshrtf"), "x"));
            Require(missing.Message == "A file of DCS Control is missing, so the SOFA file cannot be imported. Reinstall DCS Control.", missing.Message);
            if (cli is null || !File.Exists(cli)) { Skip("the CLI built with the tests was not found"); return; }
            var real = Throws2<HrtfConversionException>(() => library.Import(sofa, "real", new CliHrtfConverter(Path.GetDirectoryName(cli))));
            Require(real.Message.StartsWith("The SOFA file was not converted: this is not a SOFA file", StringComparison.Ordinal) && library.List().Count == 0 && Directory.GetFiles(library.Folder).Length == 0, real.Message);
        });
        Test("3D audio: the module's log gives the Audio page's status, Last flight and Checks (running, off with a reason, switched off, CPU back-off)", () =>
        {
            // The module's own lines (native/dcsqvcull/src/main/audio.inc; log_phrases / audio Phrases keep them in the source).
            static string On(string set) => $"audio: on (48000 Hz stereo, HRTF {set}: 2562 directions, head radius 9.1 cm, near field on, at most 48 sounds)";
            static string Stats(int sounds, string p99, string pose) => $"audio: running, {sounds} sounds, p99 {p99} ms per block (budget 25% of a block, about 2.50 ms at 10 ms), limit 48; fades in/out 3/1, fallbacks 0, refused 0, torn 0, pan solves 40 (median 40, mismatch 0), overruns 0; head pose {pose}";
            var running = Binaural.ParseStatus(["10:00:00.000 DcsQvCull loader started", "10:00:00.500 audio: hooks in (ed_sound.dll 0x6acb8057, analysed build)", "10:00:01.000 " + On("My ears"), "10:00:30.000 " + Stats(12, "0.18", "off"),
                "10:01:00.000 audio: CPU budget: at most 40 sounds now (2.5% of the last second's blocks over budget)", "10:02:00.000 " + Stats(31, "0.24", "on")], true, true);
            Require(running is { State: "running", Sounds: 31, Hrtf: "My ears", HeadTracking: true, Backoffs: 1, MaxObjectsNow: 40 } && running.CostMs == 0.24 && running.Summary == "Running · 31 sounds · 0.24 ms", running.Summary);
            var up = Binaural.ParseStatus([On("default"), "audio: CPU budget: at most 40 sounds now (2.5% of the last second's blocks over budget)", "audio: CPU budget: at most 48 sounds now (10 s under half the budget)",
                "audio: HRTF My ears (crossfading)", Stats(2, "0.05", "unused")], true, true);
            Require(up is { Backoffs: 1, MaxObjectsNow: 48, Hrtf: "My ears", HeadTracking: null, Sounds: 2 }, "back up after a back-off, a set picked live, head pose unused");
            var off = Binaural.ParseStatus([On("default"), "x DcsQvCull loader started", "11:00:00.000 audio: off (DCS's audio output is not stereo (8 channels); set Headphones or Stereo in DCS)"], true, false);
            Require(off is { State: "off", Reason: "DCS's audio output is not stereo (8 channels); set Headphones or Stereo in DCS" } && off.Summary == "Off: DCS's audio output is not stereo (8 channels); set Headphones or Stereo in DCS. DCS's own sound plays.", "only the last DCS start counts: " + off.Summary);
            var notFound = Binaural.ParseStatus(["12:00:00.000 audio: off (P4 not found (pattern not found))"], true, false);
            Require(notFound.State == "off" && notFound.Reason!.Contains("not the one it was made for") && notFound.Reason.Contains("P4"), notFound.Summary);
            var key = Binaural.ParseStatus([On("default"), "audio: kill switch ([Hotkeys] AudioToggle): binaural OFF (DCS's own panning)"], true, true);
            Require(key is { State: "switched-off", SwitchedOff: true, Hrtf: "default" } && key.Summary.StartsWith("Switched off in flight", StringComparison.Ordinal), key.Summary);
            Require(Binaural.ParseStatus([On("default"), "audio: kill switch (toggle_audio.flag): binaural OFF (DCS's own panning)", "audio: kill switch (toggle_audio.flag): binaural ON"], true, true).State == "running", "on again");
            Require(Binaural.ParseStatus([], true, false).State == "waiting" && Binaural.ParseStatus(null, false, false).State == "not-installed", "waiting / not installed");
            Require(LastFlight.ParseAudio(["perf: fps=1"]) is null && LastFlight.ParseAudio(["audio: off (pan law mismatch)"]) is { State: "off", Reason: "pan law mismatch" }, "Last flight");
            // Turned off in the settings (live): the module following them, not a failure. Switched off, said how, no reason.
            var settingsOff = Binaural.ParseStatus([On("default"), Stats(5, "0.1", "on"), "audio: off (binaural is off in the settings)"], true, true);
            Require(settingsOff is { State: "switched-off", SwitchedOff: true, SwitchedOffBy: "settings", Reason: null } && settingsOff.Summary.StartsWith("Switched off in the settings", StringComparison.Ordinal), settingsOff.Summary);
            Require(LastFlight.ParseAudio([On("default"), "audio: off (binaural is off in the settings)"]) is { State: "switched-off", SwitchedOffBy: "settings" }, "Last flight: switched off in the settings");
            Require(key.SwitchedOffBy == "key", "switched off with the key");
            // The module installed for other features with 3D audio off in its settings: off in this profile, not "starts with DCS".
            Require(Binaural.ParseStatus([], true, false, enabled: false) is { State: "disabled" } disabled && disabled.Summary.StartsWith("Off in this profile", StringComparison.Ordinal)
                && Binaural.ParseStatus([], true, false, enabled: true).State == "waiting", "disabled / waiting");
            var statusOptions = Make("audio-status/Saved Games/DCS/Config/options.lua", "options = {}");
            var statusModule = EngineOptimizations.ModuleDirectory(statusOptions);
            Make("audio-status/Saved Games/DCS/Scripts/DcsQvCull/DcsQvCull.dll", "MZ");
            Make("audio-status/Saved Games/DCS/Scripts/DcsQvCull/DcsQvCull.ini", "[General]\nPerceptionOnly=1\n");
            Require(Binaural.ReadStatus(statusOptions, false).State == "disabled", "no [Audio]: off in this profile");
            File.WriteAllText(Path.Combine(statusModule, "DcsQvCull.ini"), "[General]\nPerceptionOnly=1\n\n[Audio]\nBinaural=1\nHrtf=default\n");
            Require(Binaural.ReadStatus(statusOptions, false).State == "waiting", "[Audio] Binaural=1: starts with DCS");
            // A kill-switch flag the module never took (DCS closed right after the button) is removed at Launch DCS.
            File.WriteAllBytes(Path.Combine(statusModule, Binaural.KillFlag), []);
            Require(Binaural.RemoveStaleKillFlag(statusModule) && !File.Exists(Path.Combine(statusModule, Binaural.KillFlag)) && !Binaural.RemoveStaleKillFlag(statusModule), "stale flag removed");
            // Off in the settings, then back on in flight: the module's "on (re-enabled ...)" line, or a later "running," line
            // (written only while sounds are rendered in 3D), is running again.
            var back = Binaural.ParseStatus([On("default"), "audio: off (binaural is off in the settings)", "audio: on (re-enabled in the settings, HRTF default: 2562 directions)", Stats(12, "0.2", "on")], true, true);
            Require(back is { State: "running", Sounds: 12, Hrtf: "default", Reason: null }, back.Summary);
            Require(Binaural.ParseStatus([On("default"), "audio: off (binaural is off in the settings)", Stats(14, "0.2", "on")], true, true) is { State: "running", Sounds: 14 }, "running after off");
            // A set of the pilot's that the module refused: said, with the reason, until another set is picked live.
            string[] refusedLines = ["audio: HRTF My ears not usable (payload checksum); the default set is used", On("default"), Stats(3, "0.1", "on")];
            var refusedSet = Binaural.ParseStatus(refusedLines, true, true);
            Require(refusedSet is { State: "running", HrtfFallback: "My ears", HrtfFallbackReason: "payload checksum", Hrtf: "default" }, "refused set");
            Require(Binaural.ParseStatus([.. refusedLines, "audio: HRTF Spare (crossfading)"], true, true) is { HrtfFallback: null, Hrtf: "Spare" }, "another set picked live");
        });
        Test("3D audio: Launch DCS installs [Audio], the HRTF sets, the head pose and Stereo; Back to stock DCS removes all of it", () =>
        {
            var f = E2e("audio"); var lua = E2eLua.Replace("options = {\n", "options = {\n\t[\"sound\"] = {\n\t\t[\"main_layout\"] = \"suround_7_1\",\n\t\t[\"volume\"] = 60,\n\t},\n");
            File.WriteAllText(f.Options, lua); var baseTree = E2eTree(f, "game", "sg"); var luaBytes = File.ReadAllBytes(f.Options);
            var sofa = Make("e2e/audio/My ears.sofa", "fixture"); f.Service.Hrtf.Import(sofa, "My ears", new FixtureHrtfConverter()); f.Service.Hrtf.Import(sofa, "Spare", new FixtureHrtfConverter());
            var profile = ProfileValidation.ResolveFeatures(new VrProfile { Id = "e2e-audio", Name = "Audio", QuadViews = QuadProvider.None, FoveaSource = FoveaSource.Profile, RefreshFromHeadset = false,
                BinauralAudio = true, BinauralHrtf = "My ears", HeadCircumferenceCm = 55 });
            var owned = new HashSet<string>();
            Require(f.Service.SyncApplied(profile, E2eInventory(f)).Kind == LaunchSyncKind.Applied);
            E2eCheckApplied(f, profile, "audio", baseTree, owned);
            var module = Path.Combine(f.Base, "sg", "DCS", "Scripts", "DcsQvCull");
            var ini = IniFile.Parse(IniFile.Decode(File.ReadAllBytes(Path.Combine(module, "DcsQvCull.ini"))));
            Require(ini["Audio.Binaural"] == "1" && ini["Audio.Hrtf"] == "My ears" && ini["Audio.HeadCircumferenceCm"] == "55" && ini["General.PerceptionOnly"] == "1", "[Audio] in the Perception-only module");
            Require(File.ReadAllBytes(Path.Combine(module, "hrtf", "My ears.dcshrtf")).AsSpan().SequenceEqual(File.ReadAllBytes(Path.Combine(f.Service.Hrtf.Folder, "My ears.dcshrtf"))) && File.Exists(Path.Combine(module, "hrtf", "Spare.dcshrtf")),
                "every set of the library next to the module");
            var journal = f.Service.Originals.ReadCurrent()!;
            var pupil = journal.Entries.Single(e => Path.GetFileName(e.Path) == "PupilShift.ini");
            Require(IniFile.Parse(File.ReadAllText(pupil.Path))["HeadPose.Publish"] == "1" && journal.Entries.Any(e => e.Path.EndsWith("XR_APILAYER_DCSVR_pupil_shift.dll", StringComparison.OrdinalIgnoreCase)), "the layer publishes the head pose");
            Require(new LuaOptions(File.ReadAllText(f.Options)).Get("sound", "main_layout") == "\"stereo\"" && new LuaOptions(File.ReadAllText(f.Options)).Get("sound", "volume") == "60", "Stereo while 3D audio is on");
            // A set the profile does not use, deleted and imported again: the profile and DcsQvCull.ini stay the same, yet Launch
            // DCS brings the sets next to the module up to date each time.
            f.Service.Hrtf.Delete("Spare");
            var spareGone = f.Service.SyncApplied(profile, E2eInventory(f));
            Require(spareGone.Kind == LaunchSyncKind.Applied && spareGone.Message.Contains("(your ear profiles changed)") && !File.Exists(Path.Combine(module, "hrtf", "Spare.dcshrtf")), "a deleted set goes: " + spareGone.Message);
            f.Service.Hrtf.Import(sofa, "Spare", new FixtureHrtfConverter());
            var spareBack = f.Service.SyncApplied(profile, E2eInventory(f));
            Require(spareBack.Kind == LaunchSyncKind.Applied && spareBack.Message.Contains("(your ear profiles changed)") && File.Exists(Path.Combine(module, "hrtf", "Spare.dcshrtf")), "an imported set comes: " + spareBack.Message);
            Require(f.Service.SyncApplied(profile, E2eInventory(f)).Kind == LaunchSyncKind.Unchanged, "then nothing changes");
            // The set is gone from the library: the next launch installs the generic one, and the removed set goes from DCS too.
            f.Service.Hrtf.Delete("My ears");
            Require(f.Service.SyncApplied(profile, E2eInventory(f)).Kind == LaunchSyncKind.Applied);
            Require(IniFile.Parse(IniFile.Decode(File.ReadAllBytes(Path.Combine(module, "DcsQvCull.ini"))))["Audio.Hrtf"] == "default" && !File.Exists(Path.Combine(module, "hrtf", "My ears.dcshrtf")) && File.Exists(Path.Combine(module, "hrtf", "Spare.dcshrtf")), "generic when missing");
            var readiness = Readiness.Check(profile, E2eInventory(f), f.Service);
            Require(readiness.Checks.Any(c => c.Id == "audio-hrtf-missing" && c.State == CheckState.Warning), "Checks says the set is missing");
            // Turned off: the module's [Audio], the sets, the head pose and the speaker layout go back.
            var off = profile with { BinauralAudio = false };
            Require(f.Service.SyncApplied(off, E2eInventory(f)).Kind == LaunchSyncKind.Applied);
            Require(!Directory.Exists(Path.Combine(module, "hrtf")) && !File.Exists(Path.Combine(module, "DcsQvCull.ini")) && new LuaOptions(File.ReadAllText(f.Options)).Get("sound", "main_layout") == "\"suround_7_1\"", "off: nothing left");
            Require(f.Service.SyncApplied(profile, E2eInventory(f)).Kind == LaunchSyncKind.Applied);
            Require(f.Service.RestoreOriginals().Complete);
            Require(File.ReadAllBytes(f.Options).AsSpan().SequenceEqual(luaBytes), "options.lua is byte for byte the original");
            var after = E2eTree(f, "game", "sg"); Require(after.SequenceEqual(baseTree), "DCS's folders differ: " + E2eDiff(baseTree, after));
            E2eCheckClean(f, "Back to stock DCS after 3D audio");
            Require(f.Service.Hrtf.List().Select(s => s.Name).SequenceEqual(["Spare"]), "the app's library stays");
        });
        Test("3D audio: without the pupil shift layer in the distribution, 3D audio still installs (no head pose) and Checks says so", () =>
        {
            var f = E2e("audio-nolayer");
            var layer = Path.Combine(f.Service.DistributionRoot, "components/pupilshift/XR_APILAYER_DCSVR_pupil_shift.dll"); File.Delete(layer); File.Delete(layer + ".sha256");
            var profile = ProfileValidation.ResolveFeatures(new VrProfile { Id = "e2e-audio2", Name = "Audio", QuadViews = QuadProvider.None, FoveaSource = FoveaSource.Profile, RefreshFromHeadset = false, BinauralAudio = true });
            var plan = f.Service.Preview(profile, E2eInventory(f));
            Require(plan.Files.Any(p => p.Path.EndsWith("DcsQvCull.ini", StringComparison.Ordinal)) && !plan.Files.Any(p => p.Path.Contains("pupilshift", StringComparison.OrdinalIgnoreCase)), "module without the layer");
            Require(Readiness.Check(profile, E2eInventory(f), f.Service).Checks.Any(c => c.Id == "audio-head-pose" && c.State == CheckState.Manual && c.Detail.StartsWith("Head tracking between frames is not available")), "Checks says Head tracking between frames is not available");
            // Pupil shift still needs it: refused as before.
            Throws<InvalidDataException>(() => f.Service.Preview(profile with { PupilShift = true, QuadViews = QuadProvider.QuadViewsFoveated, Gaze = GazeMode.EyeTracked }, E2eInventory(f)));
        });
        Test("3D audio Live: every setting is written at once to a module with the audio part; on a monitor even on and off; in VR turning it on waits for the layer", () =>
        {
            var f = E2e("audio-live");
            // A payload with the audio part carries its generic HRTF as the resource HRTF_DEFAULT (the E2e fixture's payload).
            var payload = Path.Combine(f.Service.DistributionRoot, "components/dcsqvcull/DcsQvCullPayload.dll");
            Require(Binaural.PayloadHasAudio(payload) && Binaural.PayloadHasDefaultHrtf(payload), "the fixture payload has the audio part and the generic set");
            var monitor = ProfileValidation.ResolveFeatures(new VrProfile { Id = "e2e-audio-live", Name = "Audio live", Desktop = true, EngineOptimizations = true, FoveaSource = FoveaSource.Profile, RefreshFromHeadset = false });
            // DCS's speaker layout already Stereo (with none, Auto, Launch DCS writes Stereo first: checked below).
            var stereoBase = E2eInventory(f);
            var inventory = stereoBase with { DcsSettings = new Dictionary<string, string>(stereoBase.DcsSettings) { ["sound.main_layout"] = "\"stereo\"" } };
            Require(f.Service.SyncApplied(monitor, inventory).Kind == LaunchSyncKind.Applied);
            var journal = f.Service.Originals.ReadCurrent()!;
            var available = LiveSettings.AvailableFields(f.Service.ReadAppliedProfile()!.Profile, journal);
            Require(LiveSettings.AudioInstalled(journal) && new[] { "binauralAudio", "headCircumferenceCm", "binauralHrtf", "audioToggleKey" }.All(available.Contains), "offered live");
            var on = monitor with { BinauralAudio = true, HeadCircumferenceCm = 60 };
            var result = WhileDcsRuns(f, () => f.Service.ApplyLive(on, inventory));
            Require(result.Applied.Order().SequenceEqual(new[] { "binauralAudio", "headCircumferenceCm" }) && result.Waiting.Count == 0 && result.Written.Single().EndsWith("DcsQvCull.ini", StringComparison.Ordinal), result.Message);
            var ini = IniFile.Parse(IniFile.Decode(File.ReadAllBytes(result.Written.Single())));
            Require(ini["Audio.Binaural"] == "1" && ini["Audio.HeadCircumferenceCm"] == "60" && ini["Hotkeys.AudioToggle"] == "117:6", "on, live");
            var trim = WhileDcsRuns(f, () => f.Service.ApplyLive(on with { BinauralLevelTrimDb = -2, AudioToggleKey = "119:6" }, inventory));
            Require(trim.Applied.Contains("binauralLevelTrimDb") && trim.Applied.Contains("audioToggleKey") && trim.Waiting.Count == 0, trim.Message);
            // An imported set is a new file next to the module: picking it waits for the next launch.
            f.Service.Hrtf.Import(Make("e2e/audio-live/new.sofa", "fixture"), "New", new FixtureHrtfConverter());
            var newSet = WhileDcsRuns(f, () => f.Service.ApplyLive(on with { BinauralLevelTrimDb = -2, AudioToggleKey = "119:6", BinauralHrtf = "New" }, inventory));
            Require(newSet.Waiting.Contains("binauralHrtf"), newSet.Message);
            // A module without the audio part (an older payload): nothing about audio is live.
            var old = journal with { Entries = [.. journal.Entries.Select(e => Path.GetFileName(e.Path) == "DcsQvCullPayload.dll" ? e with { Path = Make("e2e/audio-live/old/DcsQvCullPayload.dll", "MZ older payload") } : e)] };
            Require(!LiveSettings.AudioInstalled(old) && !LiveSettings.AvailableFields(monitor, old).Contains("binauralAudio") && !LiveSettings.IsLiveKey(LiveSettings.EngineFile, "Audio.MaxObjects", "8", null, audio: false)
                && LiveSettings.IsLiveKey(LiveSettings.EngineFile, "Audio.MaxObjects", "8", null) && LiveSettings.IsLiveKey(LiveSettings.EngineFile, "Hotkeys.AudioToggle", "0:0", null) && !LiveSettings.IsLiveKey(LiveSettings.PupilFile, "HeadPose.Publish", "1", null), "older module");
            // VR: turning it on also installs the layer's head pose (read when DCS starts VR), so it waits; Launch DCS applies it.
            var g = E2e("audio-live-vr");
            File.WriteAllBytes(Path.Combine(g.Service.DistributionRoot, "components/dcsqvcull/DcsQvCullPayload.dll"), File.ReadAllBytes(payload)); File.WriteAllText(Path.Combine(g.Service.DistributionRoot, "components/dcsqvcull/DcsQvCullPayload.dll.sha256"), Hashing.FileSha256(payload));
            var vr = LiveDraft();
            Require(g.Service.SyncApplied(vr, E2eInventory(g)).Kind == LaunchSyncKind.Applied);
            var vrOn = WhileDcsRuns(g, () => g.Service.ApplyLive(vr with { BinauralAudio = true }, E2eInventory(g)));
            Require(vrOn.Waiting.Contains("binauralAudio") && !vrOn.Written.Any(w => w.EndsWith("DcsQvCull.ini", StringComparison.Ordinal)), "VR: [Audio] Binaural=1 is not written before the head pose can run: " + vrOn.Message);
            // Turned on in flight when DCS started with it off: live only when nothing it needs is read at launch.
            Require(!LiveSettings.IsLiveKey(LiveSettings.EngineFile, "Audio.Binaural", "1", null, audioOnLive: false) && LiveSettings.IsLiveKey(LiveSettings.EngineFile, "Audio.Binaural", "1", "1", audioOnLive: false)
                && LiveSettings.IsLiveKey(LiveSettings.EngineFile, "Audio.Binaural", "0", "1", audioOnLive: false) && LiveSettings.IsLiveKey(LiveSettings.EngineFile, "Audio.Binaural", "1", null), "Binaural on: waits unless it can start in full; back on after a live off is live");
            // A monitor with DCS's speaker layout still 7.1: Stereo is written at launch, so turning it on waits too.
            var h = E2e("audio-live-layout");
            var layoutInventory = E2eInventory(h) with { DcsSettings = new Dictionary<string, string> { ["sound.main_layout"] = "\"suround_7_1\"" } };
            Require(h.Service.SyncApplied(monitor, layoutInventory).Kind == LaunchSyncKind.Applied);
            var layoutOn = WhileDcsRuns(h, () => h.Service.ApplyLive(monitor with { BinauralAudio = true }, layoutInventory));
            Require(layoutOn.Waiting.Contains("binauralAudio") && layoutOn.Written.Count == 0, "7.1: waits: " + layoutOn.Message);
            // No speaker layout in options.lua (Auto): Launch DCS writes Stereo, so turning it on waits as well.
            var autoOn = WhileDcsRuns(h, () => h.Service.ApplyLive(monitor with { BinauralAudio = true }, E2eInventory(h)));
            Require(autoOn.Waiting.Contains("binauralAudio") && autoOn.Written.Count == 0, "Auto: waits: " + autoOn.Message);
        });
        Test("3D audio: without any HRTF set (a -LocalOnly build without the generic one, none of the pilot's own) nothing of it is deployed", () =>
        {
            var f = E2e("audio-noset");
            var payload = Path.Combine(f.Service.DistributionRoot, "components/dcsqvcull/DcsQvCullPayload.dll");
            File.WriteAllBytes(payload, PeWithResource(10, "OTHER", [1, 2, 3])); File.WriteAllText(payload + ".sha256", Hashing.FileSha256(payload));
            Require(!Binaural.PayloadHasDefaultHrtf(payload) && !f.Service.BinauralAudioUsable(), "no set");
            var lua = E2eLua.Replace("options = {\n", "options = {\n\t[\"sound\"] = {\n\t\t[\"main_layout\"] = \"suround_7_1\",\n\t},\n"); File.WriteAllText(f.Options, lua);
            var profile = ProfileValidation.ResolveFeatures(new VrProfile { Id = "e2e-audio-noset", Name = "Audio", QuadViews = QuadProvider.None, FoveaSource = FoveaSource.Profile, RefreshFromHeadset = false, BinauralAudio = true });
            var plan = f.Service.Preview(profile, E2eInventory(f));
            Require(!plan.Files.Any(p => p.Path.EndsWith("DcsQvCull.ini", StringComparison.Ordinal) || p.Path.Contains("pupilshift", StringComparison.OrdinalIgnoreCase) || p.Path.EndsWith("PupilShift.ini", StringComparison.Ordinal))
                && !plan.Files.Any(p => p.LuaChanges?.Any(c => c.Path.Contains("main_layout", StringComparison.Ordinal)) == true), "no [Audio], no head pose, the speaker layout untouched");
            // One set of the pilot's own makes it usable (the module renders with it).
            f.Service.Hrtf.Import(Make("e2e/audio-noset/mine.sofa", "fixture"), "mine", new FixtureHrtfConverter());
            Require(f.Service.BinauralAudioUsable() && f.Service.Preview(profile with { BinauralHrtf = "mine" }, E2eInventory(f)).Files.Any(p => p.Path.EndsWith("DcsQvCull.ini", StringComparison.Ordinal)), "a personal set: deployed");
            // The resource reader: the name is matched as Windows does (any case), a damaged image is no resource.
            var pe = PeWithResource(10, "HRTF_DEFAULT", [9, 8, 7]);
            Require(PeResource.Find(pe, 10, "hrtf_default") is [9, 8, 7] && PeResource.Find(pe, 3, "HRTF_DEFAULT") is null && PeResource.Find(pe[..0x250], 10, "HRTF_DEFAULT") is null && PeResource.Find([0x4d, 0x5a], 10, "X") is null, "PE resources");
        });
        Test("3D audio: a hand-edited HRTF name is read as the module reads it", () =>
        {
            Require(JsonData.Deserialize<VrProfile>("{\"binauralHrtf\": null}").BinauralHrtf == Binaural.DefaultHrtf && JsonData.Deserialize<VrProfile>("{\"binauralHrtf\": \"Default\"}").BinauralHrtf == Binaural.DefaultHrtf
                && JsonData.Deserialize<VrProfile>("{\"binauralHrtf\": \" My ears \"}").BinauralHrtf == "My ears" && (new VrProfile() with { BinauralHrtf = null! }).BinauralHrtf == Binaural.DefaultHrtf, "null, any-case default, spaces");
            Require(IniFile.Parse(ConfigurationWriters.DcsQvCull(AudioOn() with { BinauralHrtf = "DEFAULT" }).ReplaceLineEndings("\n"))["Audio.Hrtf"] == "default", "written as the module compares it");
            Require(!Binaural.IsValidHrtfName("abc ") && !Binaural.IsValidHrtfName(" abc") && Binaural.IsValidHrtfName("a b") && Binaural.IsValidHrtfName(Binaural.NameFrom(" padded name ")), "no space at either end");
            Require(!ProfileValidation.Validate(AudioOn() with { BinauralHrtf = null! }).Any(i => i.Severity == IssueSeverity.Error && i.Code.StartsWith("audio", StringComparison.Ordinal)), "a null name is valid (the generic set)");
        });
        Test("3D audio: the diagnostic package lists the HRTF sets and the module's audio lines, never a SOFA file or its folder", () =>
        {
            var state = Path.Combine(root, "audio-diag", "state"); var sg = Path.Combine(root, "audio-diag", "Saved Games", "DCS");
            new HrtfLibrary(state).Import(Make("audio-diag/Private folder/ears.sofa", "warn"), "ears", new FixtureHrtfConverter());
            // The pilot names the sets (often after a person): the package says "personal set N" instead, everywhere.
            new HrtfLibrary(state).Import(Make("audio-diag/Private folder/jo.sofa", "fixture"), "Jo", new FixtureHrtfConverter());
            Make("audio-diag/Saved Games/DCS/Scripts/DcsQvCull/DcsQvCull.log", "09:00:00.000 DcsQvCull loader started\n09:00:00.500 audio: HRTF Ann Lee not usable (payload checksum); the default set is used\n09:00:01.000 audio: on (48000 Hz stereo, HRTF ears: 145 directions, head radius 8.8 cm, near field on, at most 48 sounds)\n09:00:02.000 perf: fps=80\n09:00:05.000 audio: HRTF Jo (crossfading)\n09:00:10.000 audio: running, 7 sounds, p99 0.12 ms per block\n");
            Make("audio-diag/Saved Games/DCS/Scripts/DcsQvCull/DcsQvCull.ini", "[Audio]\nBinaural=1\nHrtf=ears\n");
            var text = Diagnostics.AudioSummary(state, sg)!;
            Require(text.Contains("2 of the pilot's own") && text.Contains("personal set 2: 145 directions, 48000 Hz") && text.Contains("HRTF personal set 1: 145 directions") && text.Contains("HRTF personal set 2 (crossfading)")
                && text.Contains("HRTF personal set not usable") && text.Contains("audio: running, 7 sounds") && !text.Contains("perf:") && !text.Contains("Private folder") && !text.Contains(".sofa")
                && !text.Contains("ears", StringComparison.OrdinalIgnoreCase) && !text.Contains("Ann Lee") && !text.Contains("Jo", StringComparison.Ordinal), text);
            var redact = Diagnostics.HrtfNameRedactor(state, sg);
            // The message's wording since "HRTF profile" (and "HRTF set" of earlier builds below): the name goes either way.
            Require(redact("{\"x\": \"Your ear profile \\\"Ann-Sophie Müller\\\" is missing, so the generic one is used.\"}") == "{\"x\": \"Your ear profile \\\"personal set\\\" is missing, so the generic one is used.\"}"
                && redact("At the last DCS start your ear profile \"Ann-Sophie Müller\" could not be used") == "At the last DCS start your ear profile \"personal set\" could not be used", redact("Your ear profile \"Ann-Sophie Müller\" is missing"));
            Require(redact("{\"binauralHrtf\": \"ears\", \"x\": \"Your HRTF set \\\"Ann Lee\\\" is missing\"}") == "{\"binauralHrtf\": \"personal set 1\", \"x\": \"Your HRTF set \\\"personal set\\\" is missing\"}"
                && redact("Hrtf=default\r\n") == "Hrtf=default\r\n" && redact("both years") == "both years", redact("{\"binauralHrtf\": \"ears\", \"x\": \"Your HRTF set \\\"Ann Lee\\\" is missing\"}"));
            var options = Make("audio-diag/Saved Games/DCS/Config/options.lua", "options = {}");
            var zip = Path.Combine(root, "audio-diag", "package.zip");
            var entries = Diagnostics.CreatePackage(new DiagnosticSources(state, null, options, null, RuntimeKind.Pimax), "{\"draft\": {\"binauralHrtf\": \"Jo\"}}", zip);
            Require(entries.Any(e => e.Name == "dcs-control/audio.txt") && !entries.Any(e => e.Name.EndsWith(".dcshrtf", StringComparison.Ordinal) || e.Name.EndsWith(".sofa", StringComparison.Ordinal)), string.Join(", ", entries.Select(e => e.Name)));
            using (var package = System.IO.Compression.ZipFile.OpenRead(zip))
                foreach (var entry in package.Entries)
                {
                    using var reader = new StreamReader(entry.Open());
                    var content = reader.ReadToEnd();
                    Require(!content.Contains("Ann Lee") && !System.Text.RegularExpressions.Regex.IsMatch(content, @"\b(ears|Jo)\b"), entry.FullName + " names a set: " + content);
                }
            // 3D audio never on and no set of the pilot's own: no audio.txt, and the set-name patterns do not run.
            var none = Path.Combine(root, "audio-diag-none", "state"); var noneSg = Path.Combine(root, "audio-diag-none", "Saved Games", "DCS");
            Make("audio-diag-none/Saved Games/DCS/Scripts/DcsQvCull/DcsQvCull.log", "09:00:00.000 DcsQvCull loader started\n09:00:02.000 perf: fps=80\n");
            var noneOptions = Make("audio-diag-none/Saved Games/DCS/Config/options.lua", "options = {}");
            Require(Diagnostics.AudioSummary(none, noneSg) is null && !Diagnostics.HasPersonalSets(none, noneSg), "never on, no set: no summary");
            var noneEntries = Diagnostics.CreatePackage(new DiagnosticSources(none, null, noneOptions, null, RuntimeKind.Pimax), "{\"draft\": {\"binauralHrtf\": \"default\"}}", Path.Combine(root, "audio-diag-none", "package.zip"));
            Require(!noneEntries.Any(e => e.Name == "dcs-control/audio.txt"), "no audio.txt: " + string.Join(", ", noneEntries.Select(e => e.Name)));
        });
        Test("3D audio: a set the pilot deleted is not named in the diagnostic package (profiles, the report's message, originals.log)", () =>
        {
            // Audit 2026-12-08 I1: with no set left, the profile still names it; so do the check's message in the report and the
            // record of the files Launch DCS once wrote. The patterns run without a set of the pilot's own; the free-word pass not.
            var state = Path.Combine(root, "audio-diag-deleted", "state"); var sg = Path.Combine(root, "audio-diag-deleted", "Saved Games", "DCS");
            var options = Make("audio-diag-deleted/Saved Games/DCS/Config/options.lua", "options = {}");
            Make("audio-diag-deleted/state/draft.json", "{\"profile\": {\"binauralAudio\": true, \"binauralHrtf\": \"Marta Rossi\"}}");
            Make("audio-diag-deleted/state/originals/originals.log", "2026-12-01 10:00:00 wrote " + Path.Combine(sg, "Scripts", "DcsQvCull", "hrtf", "Marta Rossi.dcshrtf") + "\n2026-12-01 10:00:00 wrote a note about Marta Rossi\n");
            Require(!Diagnostics.HasPersonalSets(state, sg), "no set of the pilot's own");
            var zip = Path.Combine(root, "audio-diag-deleted", "package.zip");
            Diagnostics.CreatePackage(new DiagnosticSources(state, null, options, null, RuntimeKind.Pimax), "{\"issues\": [\"Your HRTF set \\\"Marta Rossi\\\" is missing\"]}", zip);
            var seen = new List<string>();
            using (var package = System.IO.Compression.ZipFile.OpenRead(zip))
                foreach (var entry in package.Entries)
                {
                    using var reader = new StreamReader(entry.Open());
                    var content = reader.ReadToEnd();
                    seen.Add(entry.FullName);
                    // The free word in originals.log stays: without a set of the pilot's own that pass does not run.
                    Require(!content.Replace("a note about Marta Rossi", "").Contains("Marta Rossi"), entry.FullName + " names a deleted set: " + content);
                }
            Require(new[] { "dcs-control/draft.json", "dcs-control/originals/originals.log" }.All(seen.Contains), string.Join(", ", seen));
        });
        Test("3D audio: set names of earlier logs go from the diagnostic package (config line, app.log import, files), generic titles stay words", () =>
        {
            var state = Path.Combine(root, "audio-diag2", "state"); var sg = Path.Combine(root, "audio-diag2", "Saved Games", "DCS");
            new HrtfLibrary(state).Import(Make("audio-diag2/in/mine.sofa", "fixture"), "Kim Ro", new FixtureHrtfConverter());
            new HrtfLibrary(state).Import(Make("audio-diag2/in/sofa.sofa", "fixture"), "SOFA file", new FixtureHrtfConverter());
            var redact = Diagnostics.HrtfNameRedactor(state, sg);
            // The module's config line of earlier builds (not at a line's start), a removed set (not in the library) and a
            // two-letter name: replaced where the line names a set.
            Require(redact("09:00:00.100 audio: config: Binaural=1 Hrtf=Ann Lee HeadCircumferenceCm=57.0 LateHeadTracking=1 NearField=1")
                == "09:00:00.100 audio: config: Binaural=1 Hrtf=personal set HeadCircumferenceCm=57.0 LateHeadTracking=1 NearField=1", redact("audio: config: Binaural=1 Hrtf=Ann Lee HeadCircumferenceCm=57.0"));
            Require(redact("10:00:00 [info] HRTF imported: Zo (2562 directions, 48000 Hz)") == "10:00:00 [info] HRTF imported: personal set (2562 directions, 48000 Hz)", redact("HRTF imported: Zo (2562 directions, 48000 Hz)"));
            Require(redact(@"wrote C:\x\Scripts\DcsQvCull\hrtf\Old One.dcshrtf and {""p"": ""D:\\s\\hrtf\\Kim Ro.dcshrtf""} and hrtf/default.dcshrtf")
                == @"wrote C:\x\Scripts\DcsQvCull\hrtf\personal set.dcshrtf and {""p"": ""D:\\s\\hrtf\\personal set 1.dcshrtf""} and hrtf/default.dcshrtf", redact(@"hrtf\Old One.dcshrtf"));
            // The module's own words stay: "default", and "personal" for any of the pilot's sets.
            Require(redact("audio: config: Binaural=1 Hrtf=personal HeadCircumferenceCm=57.0") == "audio: config: Binaural=1 Hrtf=personal HeadCircumferenceCm=57.0"
                && redact("audio: on (48000 Hz stereo, HRTF personal: 145 directions)") == "audio: on (48000 Hz stereo, HRTF personal: 145 directions)", "personal stays");
            // A generic set name (every word a common term) is replaced only where a set is named, never as a free word: the
            // patterns run first, so "HRTF ..." lines still find their set.
            Require(redact("HRTF SOFA file: 145 directions; the SOFA file was read") == "HRTF personal set 2: 145 directions; the SOFA file was read", redact("HRTF SOFA file: 145 directions; the SOFA file was read"));
            Require(redact("Kim Ro said") == "personal set 1 said", "a library name as a free word");
            // A name found by a pattern in one file goes from every file of the package (learnt in its first pass).
            var learned = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
            Diagnostics.LearnHrtfNames("09:00 audio: config: Binaural=1 Hrtf=Ann Lee HeadCircumferenceCm=57.0", learned);
            Require(learned.SetEquals(["Ann Lee"]) && Diagnostics.HrtfNameRedactor(state, sg, learned)("notes: Ann Lee") == "notes: personal set", string.Join(", ", learned));
            var options = Make("audio-diag2/Saved Games/DCS/Config/options.lua", "options = {}");
            Make("audio-diag2/Saved Games/DCS/Scripts/DcsQvCull/DcsQvCull.log", "09:00:00.000 DcsQvCull loader started\n09:00:00.100 audio: config: Binaural=1 Hrtf=Ann Lee HeadCircumferenceCm=57.0 LateHeadTracking=1\n09:00:01.000 perf: Ann Lee\n");
            var zip = Path.Combine(root, "audio-diag2", "package.zip");
            Diagnostics.CreatePackage(new DiagnosticSources(state, null, options, null, RuntimeKind.Pimax), "{}", zip);
            using var package = System.IO.Compression.ZipFile.OpenRead(zip);
            foreach (var entry in package.Entries)
            {
                using var reader = new StreamReader(entry.Open());
                var content = reader.ReadToEnd();
                Require(!content.Contains("Ann Lee") && !content.Contains("Kim Ro"), entry.FullName + " names a set: " + content);
            }
        });
        Test("3D audio: the module's \"personal\" is the deployed set; off live shows as switched off while DCS runs; a removed set keeps a running session's status", () =>
        {
            static string On(string set) => $"audio: on (48000 Hz stereo, HRTF {set}: 2562 directions, head radius 9.1 cm, near field on, at most 48 sounds)";
            Require(Binaural.ParseStatus([On("personal")], true, true, true, "My ears") is { Hrtf: "My ears", Started: true }
                && Binaural.ParseStatus([On("personal")], true, true, true, "default").Hrtf == "personal"
                && Binaural.ParseStatus([On("personal")], true, false).Hrtf == "personal"
                && Binaural.ParseStatus([On("default")], true, true, true, "My ears").Hrtf == "default", "personal resolved from the deployed ini only");
            Require(Binaural.ParseStatus(["audio: HRTF personal not usable (file not found); the default set is used", On("default")], true, true, true, "My ears") is { HrtfFallback: "My ears", HrtfFallbackReason: "file not found", Hrtf: "default" }, "fallback");
            Require(Binaural.ParseStatus(["audio: HRTF personal not usable (file not found); the default set is used", On("default"), "audio: HRTF personal (crossfading)"], true, true, true, "Spare") is { HrtfFallback: null, Hrtf: "Spare" }, "another set live");
            // Turned off live (the ini now says Binaural=0): while DCS runs and the module said so, switched off in the settings;
            // DCS closed, or the module not there yet: off in this profile.
            string[] offLive = [On("default"), "audio: off (binaural is off in the settings)"];
            Require(Binaural.ParseStatus(offLive, true, true, enabled: false) is { State: "switched-off", SwitchedOffBy: "settings" } live && live.Summary.StartsWith("Switched off in the settings", StringComparison.Ordinal), "live switch-off");
            Require(Binaural.ParseStatus(offLive, true, false, enabled: false).State == "disabled" && Binaural.ParseStatus([On("default")], true, true, enabled: false).State == "disabled"
                && Binaural.ParseStatus([], true, true, enabled: false).State == "disabled", "otherwise off in this profile");
            var options = Make("audio-status2/Saved Games/DCS/Config/options.lua", "options = {}");
            var module = EngineOptimizations.ModuleDirectory(options);
            Make("audio-status2/Saved Games/DCS/Scripts/DcsQvCull/DcsQvCull.dll", "MZ");
            Make("audio-status2/Saved Games/DCS/Scripts/DcsQvCull/DcsQvCull.ini", "[Audio]\nBinaural=0\nHrtf=My ears\n");
            Make("audio-status2/Saved Games/DCS/Scripts/DcsQvCull/DcsQvCull.log", "09:00:00.000 DcsQvCull loader started\n09:00:01.000 " + On("personal") + "\n09:00:05.000 audio: off (binaural is off in the settings)\n");
            Require(Binaural.ReadStatus(options, true) is { State: "switched-off", SwitchedOffBy: "settings", Hrtf: "My ears" } && Binaural.ReadStatus(options, false).State == "disabled", "the Audio page's status, read from the files");
        });
        Test("3D audio status: the module log's audio lines read as the log grows are exactly the ones a full read of its last part gives", () =>
        {
            var log = Path.Combine(root, "audio-follow/DcsQvCull.log"); Directory.CreateDirectory(Path.GetDirectoryName(log)!);
            var rnd = new Random(5); var sb = new StringBuilder();
            for (var i = 0; i < 20000; i++)
            {
                var t = $"{i / 3600 % 24:00}:{i / 60 % 60:00}:{i % 60:00}.{i % 1000:000}";
                sb.Append(rnd.Next(9) switch
                {
                    0 => $"{t} audio: running, {rnd.Next(60)} sounds, p99 0.{rnd.Next(99):00} ms per block (budget 25% of a block), limit 48",
                    1 => $"{t} DcsQvCull loader started from DcsQvCull.dll",
                    2 => $"{t} audio: on (48000 Hz stereo, HRTF default: 2562 directions, head radius 9.1 cm, near field on, at most 48 sounds)",
                    3 => $"{t} audio: CPU budget: at most {rnd.Next(10, 48)} sounds now",
                    4 => $"{t} stats: frame {i} timer=cache boost=on",
                    5 => $"{t} audio: cockpit space: Normal (jet auto, aircraft F-16C_50)\r{t} audio: kill switch (key): binaural OFF",
                    _ => $"{t} features: 18 of 18 configured on; AllocSlabs=on BigPages=on FrameHeap=on",
                });
                sb.Append(rnd.Next(5) == 0 ? "\n" : "\r\n");
            }
            var text = sb.ToString();
            const long window = 64 * 1024; // as the 8 MB window, smaller: the log grows past it many times
            File.WriteAllText(log, ""); var at = 0; var checks = 0;
            while (at < text.Length)
            {
                var piece = Math.Min(text.Length - at, rnd.Next(1, 30000));
                File.AppendAllText(log, text.Substring(at, piece)); at += piece;
                if (rnd.Next(3) != 0 && at < text.Length) continue;
                var expected = LastFlight.ReadLines(log, window, Binaural.IsAudioLogLine);
                var followed = Binaural.AudioLogLines(log, window);
                Require(followed.SequenceEqual(expected), $"after {at} of {text.Length} characters: {followed.Count} lines, {expected.Count} expected");
                checks++;
            }
            Require(checks > 5 && new FileInfo(log).Length > 10 * window, "the log grew past the window");
            Require(Binaural.AudioLogLines(log).SequenceEqual(LastFlight.ReadLines(log, Binaural.AudioLogWindow, Binaural.IsAudioLogLine)), "the 8 MB window, the whole log inside it");
            // DCS started again: the module begins a new log.
            File.WriteAllText(log, "10:00:00.000 DcsQvCull loader started from DcsQvCull.dll\r\n10:00:01.000 audio: on (48000 Hz stereo, HRTF default: 2562 directions)\r\n");
            Require(Binaural.AudioLogLines(log, window).SequenceEqual(LastFlight.ReadLines(log, window, Binaural.IsAudioLogLine)), "a new log");
        });
    }
}
