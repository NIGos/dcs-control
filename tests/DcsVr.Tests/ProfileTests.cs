using System.Diagnostics;
using System.Text;
using DcsVr.Core;

namespace DcsVr.Tests;

/// <summary>The profile: validation, saving and importing, presets, and the keys and ranges it is written with.</summary>
static class ProfileTests
{
    public static void Register()
    {
        Test("Profile compatibility rejects Cheeky plus Pimax native Quad Views", () => Require(ProfileValidation.Validate(new() { NeuralRendering = true }).Any(i => i.Code == "quad-cheeky" && i.Severity == IssueSeverity.Error)));
        Test("Sboys cannot use native Pimax Quad Views", () => Require(ProfileValidation.Validate(new() { Runtime = RuntimeKind.SboysSteamVr }).Any(i => i.Code == "quad-runtime")));
        Test("Unknown profile schema and invalid numbers rejected", () => { var p = new VrProfile { SchemaVersion = 99, FoveaWidth = double.NaN, NeuralIntensity = 2 }; Require(ProfileValidation.Validate(p).Count(i => i.Severity == IssueSeverity.Error) == 3); });
        Test("Profile JSON roundtrip", () => Require(JsonData.Deserialize<VrProfile>(JsonData.Serialize(ProfilePresets.All[1])) == ProfilePresets.All[1]));
        Test("Unknown JSON settings rejected", () => Throws<System.Text.Json.JsonException>(() => JsonData.Deserialize<VrProfile>("{\"fakeSetting\":1}")));
        Test("A profile and a draft saved by 0.5.8, with its derived usesDepthGrid, still load", () =>
        {
            var saved = new VrProfile { QuadViews = QuadProvider.QuadViewsFoveated, FoveaWidth = .41 };
            var profile = System.Text.Json.Nodes.JsonNode.Parse(JsonData.Serialize(saved))!.AsObject(); profile["usesDepthGrid"] = false;
            Require(JsonData.Deserialize<VrProfile>(profile.ToJsonString()) == saved, "the profile");
            var state = Path.Combine(root, "profile-058"); Directory.CreateDirectory(state); var drafts = new DraftStore(state);
            drafts.Save(saved, null, null);
            var draft = System.Text.Json.Nodes.JsonNode.Parse(File.ReadAllText(drafts.Path))!.AsObject(); draft["profile"]!["usesDepthGrid"] = true;
            File.WriteAllText(drafts.Path, draft.ToJsonString());
            Require(drafts.Load()?.Profile.FoveaWidth == .41 && Directory.GetFiles(state, "draft.unreadable-*").Length == 0, "the draft");
        });
        Test("Importing a profile in the interface drops Developer options and the developer paths; the CLI keeps them", () =>
        {
            var dev = new VrProfile { DeveloperOptions = true, EngineOptimizations = true, EngineDevMode = true, EngineDevPayloadPath = @"\\server\share\payload.dll", EngineDevIniPath = @"C:\dev\DcsQvCull.ini" };
            var file = Make("import-dev/profile.json", JsonData.Serialize(dev));
            var service = new ControlService(root, Path.Combine(root, "import-dev/state"));
            var imported = service.LoadProfile(file, keepDeveloper: false);
            Require(imported is { DeveloperOptions: false, EngineDevMode: false, EngineDevPayloadPath: null, EngineDevIniPath: null }, "Imported without them");
            Require(!ConfigurationWriters.DcsQvCull(imported).Contains(@"\\server"), "Nothing for DCS to load");
            // A developer's own profile keeps them, but a payload on a network share is refused.
            Throws<InvalidDataException>(() => service.LoadProfile(file));
            Require(ProfileValidation.Validate(dev).Any(i => i.Code == "engine-dev" && i.Message.Contains("network share")), "UNC payload refused");
            Require(ProfileValidation.Validate(dev with { EngineDevPayloadPath = @"\\?\UNC\server\share\payload.dll" }).Any(i => i.Code == "engine-dev"), "Long UNC form refused");
            var local = dev with { EngineDevPayloadPath = @"C:\dev\DcsQvCullPayload.dll" };
            Require(!ProfileValidation.Validate(local).Any(i => i.Code == "engine-dev"), "A local path is fine");
            var localFile = Make("import-dev/local.json", JsonData.Serialize(local));
            Require(service.LoadProfile(localFile) is { DeveloperOptions: true, EngineDevMode: true, EngineDevPayloadPath: @"C:\dev\DcsQvCullPayload.dll" }, "CLI and rigs (--profile) keep a hand-set profile");
            Require(service.LoadProfile(localFile, keepDeveloper: true).DeveloperOptions, "Kept when the current profile already has them");
        });
        Test("Importing a profile in the interface leaves out the paths DCS loads code from unless the current profile has the same; the CLI keeps them", () =>
        {
            // A shared "settings pack": a runtime manifest and a DLSS 5 runtime on a share, a Quad Views build in a folder the
            // instructions name, in a profile that also asks for Developer options.
            const string manifest = @"\\198.51.100.23\pack\Crystal Súper\rt.json", runtime = @"\\198.51.100.23\pack\nvngx_dlssnr.dll", layer = @"C:\Users\Public\Downloads\Paquete Ñandú\quad-views";
            var shared = new VrProfile { QuadViews = QuadProvider.QuadViewsFoveated, NeuralRendering = true, RuntimeManifestPath = manifest, NeuralRuntimePath = runtime, QuadViewsLayerDirectory = layer,
                DeveloperOptions = true, EngineOptimizations = true, EngineDevMode = true, EngineDevPayloadPath = @"C:\Users\Public\Downloads\Paquete Ñandú\payload.dll" };
            var file = Make("import-paths/Crystal Super settings.json", JsonData.Serialize(shared));
            var service = new ControlService(root, Path.Combine(root, "import-paths/state"));
            // The pilot's profile has none of them: all are left out, named for the status line and the log.
            var left = new List<string>(); var log = new List<string>();
            var imported = service.LoadProfile(file, keepDeveloper: false, imported: true, log: log.Add, current: new VrProfile(), left: left);
            Require(imported is { RuntimeManifestPath: null, NeuralRuntimePath: null, QuadViewsLayerDirectory: null, EngineDevPayloadPath: null, DeveloperOptions: false, NeuralRendering: true }, "left out: " + JsonData.Serialize(imported));
            Require(!JsonData.Serialize(imported).Contains("198.51.100.23") && !JsonData.Serialize(imported).Contains("Paquete"), "nothing of the file's paths is left in the profile");
            Require(left.SequenceEqual(["OpenXR runtime file", "DLSS 5 runtime file", "alternative Quad Views provider", "engine developer payload"]) && log.Any(l => l.Contains("OpenXR runtime file") && !l.Contains("198.51.100.23")), string.Join(" | ", left.Concat(log)));
            Require(service.LoadProfile(file, keepDeveloper: false, imported: true) is { RuntimeManifestPath: null, NeuralRuntimePath: null, QuadViewsLayerDirectory: null }, "without a current profile nothing is kept");
            // A developer's current profile keeps Developer options, but not another PC's paths.
            var developer = service.LoadProfile(file, keepDeveloper: true, imported: true, current: new VrProfile { DeveloperOptions = true });
            Require(developer is { DeveloperOptions: true, RuntimeManifestPath: null, NeuralRuntimePath: null, QuadViewsLayerDirectory: null, EngineDevPayloadPath: null, EngineDevMode: false }, "a developer's import: " + JsonData.Serialize(developer));
            // The pilot's own export, opened again: the paths the current profile already has stay (in any letter case), the others go.
            var mine = new VrProfile { RuntimeManifestPath = manifest.ToUpperInvariant(), NeuralRuntimePath = @"D:\DLSS\nvngx_dlssnr.dll" };
            left.Clear();
            var again = service.LoadProfile(file, keepDeveloper: false, imported: true, current: mine, left: left);
            Require(again.RuntimeManifestPath == manifest && again.NeuralRuntimePath is null && again.QuadViewsLayerDirectory is null && left.SequenceEqual(["DLSS 5 runtime file", "alternative Quad Views provider", "engine developer payload"]), "same path kept: " + string.Join(", ", left));
            // A file without such paths says nothing.
            left.Clear();
            service.LoadProfile(Make("import-paths/plain.json", JsonData.Serialize(new VrProfile { CpuBoost = true })), keepDeveloper: false, imported: true, current: mine, left: left);
            Require(left.Count == 0, "nothing to leave out");
            // The CLI's --profile and the pilot's own presets (no import): the file as it is.
            var local = shared with { NeuralRendering = false, RuntimeManifestPath = @"C:\Program Files\Pimax\Runtime\pimax-openxr.json", NeuralRuntimePath = @"D:\DLSS\nvngx_dlssnr.dll", EngineDevPayloadPath = @"C:\dev\DcsQvCullPayload.dll", EngineDevIniPath = @"C:\dev\DcsQvCull.ini" };
            var localFile = Make("import-paths/rig.json", JsonData.Serialize(local));
            Require(service.LoadProfile(localFile) is { RuntimeManifestPath: @"C:\Program Files\Pimax\Runtime\pimax-openxr.json", NeuralRuntimePath: @"D:\DLSS\nvngx_dlssnr.dll", EngineDevPayloadPath: @"C:\dev\DcsQvCullPayload.dll" } cli && cli.QuadViewsLayerDirectory == layer, "--profile keeps every path");
            Require(service.LoadProfile(localFile, keepDeveloper: false) is { RuntimeManifestPath: @"C:\Program Files\Pimax\Runtime\pimax-openxr.json", NeuralRuntimePath: @"D:\DLSS\nvngx_dlssnr.dll" }, "a preset of the pilot's keeps its runtime paths");
        });
        Test("Presets are named files: clean names, one active, rename and delete follow it", () =>
        {
            var store = new PresetStore(Path.Combine(root, "preset-store"));
            Require(store.List().Count == 0 && store.Active is null, "an empty store has no presets");
            Require(PresetStore.Clean("  Day:  flying? ") == "Day flying" && PresetStore.Clean("Night.") == "Night", "names are trimmed and lose what Windows refuses");
            foreach (var bad in new[] { "", " : ", "CON", "nul.txt", "active", new string('x', PresetStore.MaxNameLength + 1) })
            { var refused = false; try { PresetStore.Clean(bad); } catch (InvalidDataException) { refused = true; } Require(refused, "refused name: " + bad); }
            Directory.CreateDirectory(store.Root);
            File.WriteAllText(store.PathOf("Night"), "{}"); File.WriteAllText(store.PathOf("day flying"), "{}");
            Require(string.Join("|", store.List()) == "day flying|Night", "listed by name, whatever the case");
            store.SetActive("NIGHT"); Require(store.Active == "Night", "the active preset is found whatever its case");
            var clash = false; try { store.Rename("Night", "Day Flying"); } catch (InvalidDataException) { clash = true; }
            Require(clash && store.Exists("Night"), "a name in use is refused");
            store.Rename("Night", "Night ops"); Require(store.Active == "Night ops" && !File.Exists(Path.Combine(store.Root, "Night.json")), "rename keeps it active");
            store.Rename("day flying", "Day flying"); Require(store.List().Contains("Day flying"), "a rename can change only the case");
            store.Delete("Night ops"); Require(store.Active is null && string.Join("|", store.List()) == "Day flying", "deleting the active preset leaves none active");
            store.SetActive("Gone"); Require(store.Active is null, "an active name without a file counts as none");
            File.WriteAllText(store.PathOf("Day flying"), "{\"name\":\"Pimax · Quad Views\"}");
            store.Duplicate("Day flying", "Heavy mission"); Require(string.Join("|", store.List()) == "Day flying|Heavy mission" && store.Active is null, "a copy under a new name, nothing made active");
            var copyClash = false; try { store.Duplicate("Day flying", "heavy mission"); } catch (InvalidDataException) { copyClash = true; } Require(copyClash, "a copy never replaces a preset");
            File.WriteAllText(store.PathOf("Broken"), "not json");
            var details = store.Details();
            Require(details.Count == 3 && details.Single(d => d.Name == "Heavy mission").Summary == "Pimax · Quad Views" && details.Single(d => d.Name == "Broken").Summary is null, "details say what each preset runs; an unreadable file is still listed");
            // Files copied in by hand under names no preset can have: left out, never a failure of the whole list (the page's state).
            File.WriteAllText(Path.Combine(store.Root, new string('x', PresetStore.MaxNameLength + 1) + ".json"), "{}"); File.WriteAllText(Path.Combine(store.Root, "Two  spaces.json"), "{}");
            Require(store.Details().Count == 3 && store.List().Count == 3, "names no preset can have are not listed");
        });
        Test("The draft is kept across restarts and a damaged file is ignored", () =>
        {
            var store = new DraftStore(Path.Combine(root, "draft-store"));
            Require(store.Load() is null);
            var draft = new VrProfile { Id = "pimax-qv-dlss5", NeuralRendering = true, QuadViews = QuadProvider.PimaxNative, QuadSharpening = .456789123456, NeuralToggleKey = "75:7" };
            store.Save(draft, @"D:\DCS\bin\DCS.exe", null);
            var loaded = store.Load()!;
            Require(loaded.Dcs == @"D:\DCS\bin\DCS.exe" && loaded.Options is null && loaded.Profile.QuadSharpening == .456789123456 && loaded.Profile.NeuralToggleKey == "75:7");
            Require(loaded.Profile.QuadViews == QuadProvider.QuadViewsFoveated && loaded.Profile.QuadFocusAdapter, "settled like the checklist");
            // A draft that cannot be used is never lost to the next edit: a copy stays next to it, once, and the log says where.
            var notes = new List<string>(); var folder = Path.GetDirectoryName(store.Path)!;
            File.WriteAllText(store.Path, "{ not json"); Require(store.Load(notes.Add) is null && store.Load(notes.Add) is null);
            var kept = Directory.GetFiles(folder, "draft.unreadable-*.json");
            Require(kept.Length == 1 && File.ReadAllText(kept[0]) == "{ not json" && notes.Count == 1 && notes[0].Contains(kept[0]), "copied aside once: " + string.Join(" | ", notes));
            // A later version's draft (a setting this build does not know), as after going back: kept too.
            store.Save(draft, null, null); var newer = File.ReadAllText(store.Path).Replace("\"profile\": {", "\"profile\": {\"settingFromLater\": 1,");
            File.WriteAllText(store.Path, newer); Require(newer.Contains("settingFromLater") && store.Load(notes.Add) is null && Directory.GetFiles(folder, "draft.unreadable-*.json").Length == 2 && notes.Count == 2);
            store.Save(draft, null, null); Require(store.Load(notes.Add) is not null && notes.Count == 2 && Directory.GetFiles(folder, "draft.unreadable-*.json").Length == 2, "a good draft copies nothing");
            // Saved with a byte order mark (an editor, a script): it loads as before, and is not set aside as unusable.
            File.WriteAllBytes(store.Path, [.. Encoding.UTF8.Preamble, .. File.ReadAllBytes(store.Path)]);
            Require(store.Load(notes.Add) is { Profile.NeuralToggleKey: "75:7" } && notes.Count == 2 && Directory.GetFiles(folder, "draft.unreadable-*.json").Length == 2, "a draft with a byte order mark loads");
            store.Save(draft, null, null);
            // Held by another program for a moment: read again, not treated as missing.
            using (var held = new FileStream(store.Path, FileMode.Open, FileAccess.Read, FileShare.None))
            {
                var met = DcsVr.Tests.Meanwhile.AtFirst(DcsVr.Tests.Meanwhile.Held, held.Dispose, () => Require(store.Load(notes.Add) is not null && notes.Count == 2, "a file held for a moment is read once it is free"));
                Require(met, "it was held at the first try");
            }
        });
        Test("Developer options: without developerOptions the developer-only settings load at their safe values (Turbo is not one); with it they are kept", () =>
        {
            var dev = new VrProfile { QuadViews = QuadProvider.QuadViewsFoveated, EngineOptimizations = true, QuadTurbo = true, QuadViewsLayerDirectory = "C:/qv", NeuralDepth = NeuralDepthMode.Reversed,
                NeuralMotionScaleX = 2, NeuralMotionScaleY = -1, BoostPrefetch = PrefetchFix.Observe, EngineDevMode = true, EngineDiagnosticHooks = true, EngineTimerRefreshUs = 500,
                EngineDevPayloadPath = "C:/dev/p.dll", EngineDevIniPath = "C:/dev/p.ini" };
            // A draft of an earlier build (no developerOptions key) with every one of them set.
            var json = JsonData.Serialize(dev);
            Require(!json.Contains("developerOptions", StringComparison.OrdinalIgnoreCase), "developerOptions is not written while off");
            var pilot = JsonData.Deserialize<VrProfile>(json)!;
            Require(pilot.QuadTurbo && pilot.UsesQuadTurbo, "Turbo is a pilot setting (GitHub #66): kept without developerOptions, written with frame generation off");
            Require(pilot.QuadViewsLayerDirectory is null && pilot.UsesBundledQuadViews && pilot.NeuralDepth == NeuralDepthMode.Game
                && pilot.NeuralMotionScaleX == 1 && pilot.NeuralMotionScaleY == 1 && pilot.BoostPrefetch == PrefetchFix.Off && !pilot.EngineDevMode
                && !pilot.EngineDiagnosticHooks && pilot.EngineTimerRefreshUs == 1000, "every developer-only setting at its safe value");
            Require(pilot.EngineDevPayloadPath == dev.EngineDevPayloadPath && pilot.EngineDevIniPath == dev.EngineDevIniPath, "the developer paths are kept (inert without Developer mode)");
            var ini = ConfigurationWriters.DcsQvCull(pilot).ReplaceLineEndings("\n");
            Require(ConfigurationWriters.QuadViews(pilot).Contains("turbo_mode=1") && ConfigurationWriters.QuadViews(pilot with { FrameGen = FrameGeneration.Nvidia }).Contains("turbo_mode=0") && ini.Contains("\nMode=off\n") && !ini.Contains("PayloadPath=C:") && ini.Contains("\nDiagnostics=0\n"), "and so written: turbo as chosen (0 with frame generation), prefetch off, no developer paths, no hooks");
            Require(JsonData.Deserialize<VrProfile>(json.Replace("\"boostPrefetch\": \"Observe\"", "\"boostPrefetch\": \"Skip\""))!.BoostPrefetch == PrefetchFix.Skip, "Skip stays Skip");
            // With developerOptions (set by hand) everything is kept, and the key is written.
            var withDev = dev with { DeveloperOptions = true };
            var kept = JsonData.Deserialize<VrProfile>(JsonData.Serialize(withDev))!;
            Require(JsonData.Serialize(withDev).Contains("\"developerOptions\": true") && kept == withDev, "with developerOptions the profile round-trips unchanged");
        });
        Test("A preset with a setting that Checks lists under To fix opens again; --profile and import still refuse it", () =>
        {
            var state = Path.Combine(root, "preset-error"); var presets = new PresetStore(state); Directory.CreateDirectory(presets.Root);
            var service = new ControlService(root, Path.Combine(state, "service"));
            var steam = new VrProfile { QuadViews = QuadProvider.QuadViewsFoveated, FreeVram = true, FreeVramApps = ["msedge", "steam"] };
            Require(ProfileValidation.Validate(steam).Any(i => i.Code == "boost-launcher" && i.Severity == IssueSeverity.Error), "Checks lists it");
            File.WriteAllText(presets.PathOf("A"), JsonData.Serialize(new VrProfile())); presets.SetActive("A");
            Require(new DraftStore(state).SaveEdit(presets, false, steam, null, null) == "A", "the edit is saved into the preset");
            Require(service.LoadProfile(presets.PathOf("A"), keepErrors: true).FreeVramApps.SequenceEqual(["msedge", "steam"]), "the preset opens with what it holds");
            Throws<InvalidDataException>(() => service.LoadProfile(presets.PathOf("A")));
            Throws<InvalidDataException>(() => service.LoadProfile(presets.PathOf("A"), imported: true));
            File.WriteAllText(presets.PathOf("Newer"), JsonData.Serialize(new VrProfile { SchemaVersion = 2 }));
            Throws<InvalidDataException>(() => service.LoadProfile(presets.PathOf("Newer"), keepErrors: true));
        });
        Test("Import settles feature combinations exactly like the interface checklist", () =>
        {
            var service = new ControlService(root, Path.Combine(root, "import-settle/state"));
            VrProfile Load(string name, VrProfile p) => service.LoadProfile(Make("import-settle/" + name + ".json", JsonData.Serialize(p)));
            Require(Load("sboys-native", new VrProfile { Runtime = RuntimeKind.SboysSteamVr, QuadViews = QuadProvider.PimaxNative }) is { QuadViews: QuadProvider.QuadViewsFoveated, QuadFocusAdapter: false }, "Sboys + Pimax native");
            Require(Load("cheeky-no-adapter", new VrProfile { QuadViews = QuadProvider.QuadViewsFoveated, NeuralRendering = true, QuadFocusAdapter = false }).UsesQuadFocus, "Bundled QV + Cheeky without the adapter");
            Require(Load("qv-foveated", new VrProfile { QuadViews = QuadProvider.QuadViewsFoveated, FoveatedDlss = true, NeuralRendering = true }) is { FoveatedDlss: false, UsesQuadFocus: true }, "Bundled QV + DLSS 5 + Foveated Super Resolution");
            Require(Load("qv-foveated-only", new VrProfile { QuadViews = QuadProvider.QuadViewsFoveated, FoveatedDlss = true, QuadFocusAdapter = true }) is { FoveatedDlss: false, QuadFocusAdapter: false, UsesCheeky: false }, "Bundled QV + Foveated Super Resolution alone is DLSS off");
            Require(Load("native-foveated", new VrProfile { FoveatedDlss = true }) is { QuadViews: QuadProvider.PimaxNative, FoveatedDlss: false, UsesCheeky: false }, "Pimax native + Foveated Super Resolution keeps Pimax native, DLSS off");
            Require(Load("stereo-foveated", new VrProfile { QuadViews = QuadProvider.None, FoveatedDlss = true }) is { FoveatedDlss: true, UsesCheeky: true }, "Stereo keeps Foveated Super Resolution");
            Require(Load("native-dlss", new VrProfile { QuadViews = QuadProvider.PimaxNative, NeuralRendering = true }) is { QuadViews: QuadProvider.QuadViewsFoveated, UsesQuadFocus: true }, "Pimax native + DLSS 5");
            Require(Load("plain-adapter", new VrProfile { QuadViews = QuadProvider.QuadViewsFoveated, QuadFocusAdapter = true }) is { QuadFocusAdapter: false }, "No adapter without Cheeky");
            Require(Load("native", new VrProfile()) is { QuadViews: QuadProvider.PimaxNative }, "Pimax native stays on the Pimax route without DLSS");
            // Messages name controls that exist: the Quad Views provider and the alternative provider folder.
            var messages = string.Join("\n", new[] { new VrProfile { Runtime = RuntimeKind.SboysSteamVr }, new VrProfile { QuadViews = QuadProvider.QuadViewsFoveated, NeuralRendering = true },
                new VrProfile { QuadViews = QuadProvider.QuadViewsFoveated, NeuralRendering = true, QuadFocusAdapter = true, QuadViewsLayerDirectory = "alt" } }.SelectMany(p => ProfileValidation.Validate(p)).Where(i => i.Code.StartsWith("quad-")).Select(i => i.Message));
            Require(messages.Contains("Choose Bundled under Quad Views") && messages.Contains("Alternative Quad Views folder") && !messages.Contains("enable the focus adapter"), messages);
        });
        Test("Every key the app writes is read by its component (scripts/written-keys.txt, scripts/check-written-keys.ps1)", () =>
        {
            // Every ini key the five writers emit, over profiles that turn on every optional block (all switches on, then
            // each route and gaze), against the committed list the build scripts check the components' sources with.
            static VrProfile AllOn(VrProfile p)
            {
                object o = p with { };
                foreach (var prop in typeof(VrProfile).GetProperties().Where(x => (x.PropertyType == typeof(bool) || x.PropertyType == typeof(bool?)) && x.SetMethod is { IsPublic: true } && x.Name != nameof(VrProfile.Desktop))) prop.SetValue(o, true);
                return (VrProfile)o;
            }
            var vr = AllOn(new VrProfile { FrameGen = FrameGeneration.Nvidia, QuadViews = QuadProvider.QuadViewsFoveated, Gaze = GazeMode.EyeTracked, Runtime = RuntimeKind.Pimax,
                ColorMode = ColorMode.Enhanced, QuadVerticalOffset = -10, QuadHorizontalOffset = -.05, FocusDlssPreset = 11, EngineDevPayloadPath = "C:/dev/p.dll", EngineDevIniPath = "C:/dev/p.ini" });
            var profiles = new[]
            {
                vr with { Runtime = RuntimeKind.VirtualDesktop, QuestPro = false, Gaze = GazeMode.Fixed },
                new VrProfile(), vr, vr with { Gaze = GazeMode.Fixed }, vr with { QuadViews = QuadProvider.None }, vr with { FrameGen = FrameGeneration.FidelityFx },
                vr with { EngineOptimizations = false }, vr with { PupilShift = false, DepthBoost = false, GazeDof = false, GVisionUseGaze = false }, vr with { Runtime = RuntimeKind.SboysSteamVr }, vr with { Runtime = RuntimeKind.SboysSteamVr, PicoConnect = false }, vr with { Runtime = RuntimeKind.SboysSteamVr, SteamVrHeadset = false }, vr with { Runtime = RuntimeKind.VirtualDesktop, MetaLink = false },
                vr with { FrameGen = FrameGeneration.Off },  // Fast head-turn compensation with the soft edge Quad Views draws
                vr with { FrameGenHudSymbology = false, FrameGenHelmetSymbologyOff = false },  // GitHub #64: the helmet's symbology alone (SymbologyHelmetOnly)
                vr with { QuadGazeSideOffset = -.172, QuadRightSideOffset = .058 },  // Pimax Play's Fine sliders, not alike for the two eyes
                // The keys written only for a non-default value that is not a switch (all switches on leaves them out).
                vr with { EngineDevMode = false, PanelGamut = 1, PeripheryDlssPreset = PeripheryDlssPreset.K, EngineShaderCachePrewarm = false, EngineShaderCompileWorkers = 2, EngineFastShaderPaths = false, BinauralExcludeContexts = "1", DepthBoostMinAglM = 150, NeuralModel = NeuralModel.Original },
            };
            var keys = new SortedSet<string>(StringComparer.Ordinal);
            void Add(string writer, string ini)
            {
                var section = "";
                foreach (var raw in ini.Split('\n'))
                {
                    var line = raw.Trim();
                    if (line.Length == 0 || line[0] == ';' || line[0] == '#') continue;
                    if (line[0] == '[' && line[^1] == ']') { section = line[1..^1]; continue; }
                    if (line.IndexOf('=') is var eq and > 0) keys.Add(writer + "\t" + section + "\t" + line[..eq].Trim());
                }
            }
            foreach (var p in profiles)
            {
                Add("Cheeky", ConfigurationWriters.Cheeky(p)); Add("DcsQvCull", ConfigurationWriters.DcsQvCull(p, "C:/cache", emulatedListsMatter: true, dcsPixelDensity: 0.9)); // every key, as on an AMD PC
                Add("Ofxr", ConfigurationWriters.Ofxr(p, "C:/bin")); Add("PupilShift", ConfigurationWriters.PupilShift(p, 64)); Add("QuadViews", ConfigurationWriters.QuadViews(p));
            }
            var listPath = Path.Combine(workspace, "scripts/written-keys.txt");
            var text = "# Every ini key DCS Control writes: writer, section, key. Made by DcsVr.Tests (DCSVR_UPDATE_WRITTEN_KEYS=1 rewrites it);\n# scripts/check-written-keys.ps1 checks that each one is read by its component.\n" + string.Concat(keys.Select(k => k + "\n"));
            if (Environment.GetEnvironmentVariable("DCSVR_UPDATE_WRITTEN_KEYS") == "1") File.WriteAllText(listPath, text);
            var committed = File.Exists(listPath) ? File.ReadAllText(listPath).Replace("\r\n", "\n") : "";
            var listed = committed.Split('\n').Where(l => l.Length > 0 && l[0] != '#').ToHashSet(StringComparer.Ordinal);
            Require(listed.SetEquals(keys), "scripts/written-keys.txt is not what the writers emit (run the tests with DCSVR_UPDATE_WRITTEN_KEYS=1): new "
                + string.Join(", ", keys.Except(listed).Take(20)) + "; gone " + string.Join(", ", listed.Except(keys).Take(20)));
            ProcessStartInfo start = new("pwsh") { UseShellExecute = false, RedirectStandardOutput = true, RedirectStandardError = true, CreateNoWindow = true };
            foreach (var argument in new[] { "-NoProfile", "-ExecutionPolicy", "Bypass", "-File", Path.Combine(workspace, "scripts/check-written-keys.ps1"), "-Root", workspace }) start.ArgumentList.Add(argument);
            try
            {
                using var process = Process.Start(start)!; var error = process.StandardError.ReadToEndAsync(); var output = process.StandardOutput.ReadToEnd();
                process.WaitForExit();
                Require(process.ExitCode == 0, output + error.Result);
            }
            catch (System.ComponentModel.Win32Exception) { Skip("PowerShell 7 (pwsh) is not on PATH"); }
        });
        Test("Every value the profile checks accept is written inside the range its component keeps (Quad Views, pupil shift, Visual realism, Cheeky)", () =>
        {
            // The value side of scripts/check-written-keys.ps1. Each number of the profile is set to values over a wide grid, on
            // profiles that write every block; a value ProfileValidation accepts (no error the base profile does not have already)
            // must reach the file inside the range the component clamps that key to, read from the component's own source, so the
            // app never shows one number while the component quietly uses another (Cheeky would also rewrite its INI). The engine
            // module's other keys are read back by its own invariant test; OFXR takes fixed sets.
            static VrProfile AllOn(VrProfile p)
            {
                object o = p with { };
                foreach (var prop in typeof(VrProfile).GetProperties().Where(x => (x.PropertyType == typeof(bool) || x.PropertyType == typeof(bool?)) && x.SetMethod is { IsPublic: true } && x.Name != nameof(VrProfile.Desktop))) prop.SetValue(o, true);
                return (VrProfile)o;
            }
            string? Read(string relative) => File.Exists(Path.Combine(workspace, relative)) ? File.ReadAllText(Path.Combine(workspace, relative)) : null;
            var inv = System.Globalization.CultureInfo.InvariantCulture;
            static double? Bound(string text) => double.TryParse(text.Trim().TrimEnd('f', 'F'), System.Globalization.NumberStyles.Float, System.Globalization.CultureInfo.InvariantCulture, out var v) ? v : null;
            // writer \t section \t key (section empty: any section) -> the range the component keeps; two sources of one key: both hold.
            var ranges = new Dictionary<string, (double Lo, double Hi)>(StringComparer.OrdinalIgnoreCase);
            void Range(string id, double lo, double hi) => ranges[id] = ranges.TryGetValue(id, out var r) ? (Math.Max(r.Lo, lo), Math.Min(r.Hi, hi)) : (lo, hi);
            // Quad Views: its start-up parse (layer.cpp) and the live reload's mirror (dcsvr_live.h).
            foreach (var text in new[] { Read("native/quadviews/source/openxr-api-layer/layer.cpp"), Read("native/quadviews/dcsvr_live.h") }.OfType<string>())
                foreach (System.Text.RegularExpressions.Match m in System.Text.RegularExpressions.Regex.Matches(text, @"name == ""(\w+)""\)\s*\{\s*(?:if \(!ToFloat\(value, f\)\) return false;\s*)?[^;{}]*?std::(clamp|max)\(([^;]*?)\);"))
                {
                    var args = m.Groups[3].Value.Split(',');
                    if (m.Groups[2].Value == "clamp" && args.Length == 3 && Bound(args[1]) is { } lo && Bound(args[2]) is { } hi) Range("QuadViews\t\t" + m.Groups[1].Value, lo, hi);
                    else if (m.Groups[2].Value == "max" && args.Length == 2 && Bound(args[0]) is { } min) Range("QuadViews\t\t" + m.Groups[1].Value, min, double.MaxValue);
                }
            // The pupil shift layer: std::clamp(ini_float(L"Key", default, path[, L"Section"]), lo, hi), and in the settings it
            // parses off the frame thread (settings_io.hpp) std::clamp(ini_float(get, L"Key", default[, L"Section"]), lo, hi).
            foreach (var pupil in new[] { Read("native/pupil_shift/pupil_shift_layer.cpp"), Read("native/pupil_shift/settings_io.hpp") }.OfType<string>())
                foreach (System.Text.RegularExpressions.Match m in System.Text.RegularExpressions.Regex.Matches(pupil, @"std::clamp\(ini_float\((?:get,\s*)?L""(\w+)"",\s*[^,()]+(?:,\s*path)?(?:,\s*L""(\w+)"")?\),\s*([-\d.]+f?),\s*([-\d.]+f?)\)"))
                    if (Bound(m.Groups[3].Value) is { } lo && Bound(m.Groups[4].Value) is { } hi) Range("PupilShift\t" + (m.Groups[2].Success ? m.Groups[2].Value : "PupilShift") + "\t" + m.Groups[1].Value, lo, hi);
            // Visual realism in the engine module: the key read into a field, then the field clamped (color_grade.h SanitizeMode,
            // vrfx.h Sanitize).
            void Fields(string? text, string readPattern, string clampPattern, Func<string, string[]> sections)
            {
                if (text is null) return;
                var clamps = System.Text.RegularExpressions.Regex.Matches(text, clampPattern).Where(m => Bound(m.Groups[2].Value) is not null && Bound(m.Groups[3].Value) is not null)
                    .GroupBy(m => m.Groups[1].Value).ToDictionary(g => g.Key, g => (Bound(g.First().Groups[2].Value)!.Value, Bound(g.First().Groups[3].Value)!.Value));
                foreach (System.Text.RegularExpressions.Match m in System.Text.RegularExpressions.Regex.Matches(text, readPattern))
                    if (clamps.TryGetValue(m.Groups[1].Value, out var c)) foreach (var section in sections(m.Groups[2].Value)) Range(section + "\t" + m.Groups[3].Value, c.Item1, c.Item2);
            }
            Fields(Read("native/dcsqvcull/src/color_grade.h"), @"p\.(\w+) = Ini[DI]\(ini, (s|L""Color""), L""(\w+)""", @"p\.(\w+) = ClampD\(p\.\1, ([-\d.]+), ([-\d.]+)",
                s => s == "s" ? ["DcsQvCull\tColorFix", "DcsQvCull\tColorEnhanced"] : ["DcsQvCull\tColor"]);
            Fields(Read("native/dcsqvcull/src/vrfx.h"), @"p\.(\w+) = ([fi])\(L""(\w+)""", @"p\.(\w+) = c\(p\.\1, ([-\d.]+), ([-\d.]+)", _ => ["DcsQvCull\tVrFx"]);
            // 3D headphone audio: binaural_config.h's table {L"Key", KeyType::Int|Float, default, min, max, "ui"}, which the module clamps to.
            if (Read("native/binaural/include/binaural_config.h") is { } audioTable)
                foreach (System.Text.RegularExpressions.Match m in System.Text.RegularExpressions.Regex.Matches(audioTable, @"\{L""(\w+)"", KeyType::(?:Int|Float), [-\d.]+, ([-\d.]+), ([-\d.]+),"))
                    if (Bound(m.Groups[2].Value) is { } lo && Bound(m.Groups[3].Value) is { } hi) Range("DcsQvCull\tAudio\t" + m.Groups[1].Value, lo, hi);
            // Cheeky: addon.cpp reads "Key" into settings.field, settings.cpp stores std::clamp(settings.field, lo, hi).
            if (Read("native/cheeky/source/src/addon.cpp") is { } addon && Read("native/cheeky/source/src/settings.cpp") is { } stored)
            {
                var clamps = System.Text.RegularExpressions.Regex.Matches(stored, @"std::clamp\(\s*settings\.(\w+),\s*([-\d.]+F?),\s*([-\d.]+F?)\s*\)").Where(m => Bound(m.Groups[2].Value) is not null && Bound(m.Groups[3].Value) is not null)
                    .GroupBy(m => m.Groups[1].Value).ToDictionary(g => g.Key, g => (Bound(g.First().Groups[2].Value)!.Value, Bound(g.First().Groups[3].Value)!.Value));
                foreach (System.Text.RegularExpressions.Match m in System.Text.RegularExpressions.Regex.Matches(addon, @"get_config_value\(\s*nullptr,\s*config_section,\s*""(\w+)"",\s*settings\.(\w+)\s*\)"))
                    if (clamps.TryGetValue(m.Groups[2].Value, out var c)) Range("Cheeky\tCheekyFoveatedDLSS\t" + m.Groups[1].Value, c.Item1, c.Item2);
            }
            var vr = AllOn(new VrProfile { FrameGen = FrameGeneration.Nvidia, QuadViews = QuadProvider.QuadViewsFoveated, Gaze = GazeMode.EyeTracked, Runtime = RuntimeKind.Pimax, ColorMode = ColorMode.Enhanced });
            VrProfile[] bases = [vr, vr with { Runtime = RuntimeKind.VirtualDesktop, QuestPro = false, Gaze = GazeMode.Fixed }, vr with { DepthBoostMode = DepthBoostMode.Enhanced, Gaze = GazeMode.Fixed }, vr with { QuadViews = QuadProvider.None }];
            double[] grid = [-1000, -100, -20, -10, -5, -4, -3, -2, -1.5, -1, -0.6, -0.5, -0.25, -0.1, 0, 0.0004, 0.0005, 0.001, 0.01, 0.05, 0.1, 0.12, 0.15, 0.19, 0.2, 0.25, 0.3, 0.45,
                0.5, 0.6, 0.75, 0.9, 1, 1.1, 1.2, 1.25, 1.5, 2, 2.5, 3, 4, 5, 6, 8, 10, 15, 20, 30, 40, 50, 60, 80, 100, 120, 150, 200, 250, 300, 400, 500, 1000, 2000, 3000, 5000, 10000];
            var numbers = typeof(VrProfile).GetProperties().Where(x => (x.PropertyType == typeof(double) || x.PropertyType == typeof(int)) && x.SetMethod is { IsPublic: true }).ToArray();
            var problems = new List<string>(); var checkedKeys = new HashSet<string>(StringComparer.OrdinalIgnoreCase); var accepted = 0;
            void Check(string writer, string ini, string what)
            {
                var section = "";
                foreach (var raw in ini.Split('\n'))
                {
                    var line = raw.Trim();
                    if (line.Length == 0 || line[0] == ';' || line[0] == '#') continue;
                    if (line[0] == '[' && line[^1] == ']') { section = line[1..^1]; continue; }
                    var eq = line.IndexOf('=');
                    if (eq <= 0) continue;
                    var key = line[..eq].Trim();
                    if (!ranges.TryGetValue(writer + "\t" + section + "\t" + key, out var r) && !ranges.TryGetValue(writer + "\t\t" + key, out r)) continue;
                    if (!double.TryParse(line[(eq + 1)..].Trim(), System.Globalization.NumberStyles.Float, inv, out var v)) continue;
                    checkedKeys.Add(writer + "\t" + section + "\t" + key);
                    if (v < r.Lo - 1e-6 * Math.Max(1, Math.Abs(r.Lo)) || v > r.Hi + 1e-6 * Math.Max(1, Math.Abs(r.Hi)))
                        problems.Add($"{what}: {writer} [{section}] {key}={line[(eq + 1)..].Trim()} is outside {r.Lo.ToString(inv)}..{r.Hi.ToString(inv)}");
                }
            }
            foreach (var b in bases)
            {
                var known = ProfileValidation.Validate(b).Where(i => i.Severity == IssueSeverity.Error).Select(i => i.Code).ToHashSet(StringComparer.Ordinal);
                foreach (var prop in numbers)
                    foreach (var value in grid)
                    {
                        if (prop.PropertyType == typeof(int) && value != Math.Floor(value)) continue;
                        object o = b with { };
                        prop.SetValue(o, prop.PropertyType == typeof(int) ? (object)(int)value : value);
                        var p = (VrProfile)o;
                        if (ProfileValidation.Validate(p).Any(i => i.Severity == IssueSeverity.Error && !known.Contains(i.Code))) continue;
                        accepted++;
                        var what = $"{prop.Name}={value.ToString(inv)}";
                        Check("QuadViews", ConfigurationWriters.QuadViews(p), what); Check("PupilShift", ConfigurationWriters.PupilShift(p, 64), what);
                        Check("DcsQvCull", ConfigurationWriters.DcsQvCull(p, "C:/cache"), what); Check("Cheeky", ConfigurationWriters.Cheeky(p), what);
                    }
            }
            int Count(string writer) => checkedKeys.Count(k => k.StartsWith(writer + "\t", StringComparison.Ordinal));
            // Each source still yields its ranges (a changed source format would otherwise make this test pass on nothing).
            Require(accepted > 500 && Count("QuadViews") >= 15 && Count("PupilShift") >= 15 && Count("DcsQvCull") >= 25 && Count("Cheeky") >= 15,
                $"too few values checked: {accepted} accepted; keys QuadViews {Count("QuadViews")}, PupilShift {Count("PupilShift")}, DcsQvCull {Count("DcsQvCull")}, Cheeky {Count("Cheeky")}");
            Require(problems.Count == 0, string.Join("\n", problems.Distinct().Take(30)));
        });
        Test("Import: a JSON file that is not a DCS Control profile is refused with a plain message", () =>
        {
            var service = new ControlService(root, Path.Combine(root, "import-json/state"));
            var report = Make("import-json/dcs-control-report.json", "{\"schemaVersion\":1,\"version\":\"0.5.10-preview\",\"inventory\":{}}");
            try { service.LoadProfile(report); throw new Exception("A report was imported as a profile"); }
            catch (InvalidDataException e) { Require(e.Message.Contains("not a DCS Control profile"), e.Message); }
        });
    }
}
