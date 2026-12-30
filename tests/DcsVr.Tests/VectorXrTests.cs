using System.Text;
using System.Text.Json;
using DcsVr.Core;

namespace DcsVr.Tests;

/// <summary>Keep VectorXR head rotation (VrProfile.KeepVectorXrHeadRotation): the launch environment with the option off
/// and on, VectorXR's settings read for DCS (fixtures in fixtures/vectorxr, written for these tests), the Checks lines,
/// and XRNeckSafer's own line among the other layers.</summary>
static class VectorXrTests
{
    public static void Register(Action<string, Action> test, Action<bool, string> require, string root, string workspace)
    {
        void Require(bool value, string message = "Assertion failed") => require(value, message);
        string Make(string relative, string text) { var path = PathPolicy.UnderRoot(root, relative); AtomicFile.WriteText(path, text); return path; }
        string Fixture(string name) => Path.Combine(workspace, "tests/DcsVr.Tests/fixtures/vectorxr", name);
        // A registration with its manifest (and its disable variable, as VectorXR 0.21 and XRNeckSafer write it).
        LayerFact Layer(string name, bool disable = true) => new("HKLM", Make($"vectorxr-layers/{name}{(disable ? "" : "-stuck")}.json",
            "{\"file_format_version\":\"1.0.0\",\"api_layer\":{\"name\":\"" + name + "\",\"library_path\":\"layer.dll\",\"api_version\":\"1.1\",\"implementation_version\":\"1\",\"description\":\"fixture\""
            + (disable ? ",\"disable_environment\":\"DISABLE_" + name + "\"" : "") + "}}"), true, name, null, true);
        const string Lua = "options = { VR = {enable=false, openxr_quadView = true}, graphics = { Upscaling = \"DLSS\", maxFPS=89, }, }";

        test("Keep VectorXR head rotation: every registration stays off; on, VectorXR is loaded explicitly below Quad Views (above OFXR, or last)", () =>
        {
            var exe = Make("vectorxr-plan/bin/DCS.exe", "fixture"); var options = Make("vectorxr-plan/options.lua", Lua);
            var runtime = Make("vectorxr-plan/runtime.json", "{\"runtime\":{\"library_path\":\"runtime.dll\"}}"); Make("vectorxr-plan/runtime.dll", "fixture");
            // VectorXR's registration as its installer writes it: a relative library path and its disable variable; a second,
            // turned-off one in HKCU with another variable (both are set for DCS).
            Make("vectorxr-plan/vxr/XR_APILAYER_DIENERTECH_VECTORXR.dll", "fixture layer");
            var manifest = Make("vectorxr-plan/vxr/XR_APILAYER_DIENERTECH_VECTORXR.json", "{\"file_format_version\":\"1.0.0\",\"api_layer\":{\"name\":\"XR_APILAYER_DIENERTECH_VECTORXR\",\"library_path\":\".\\\\XR_APILAYER_DIENERTECH_VECTORXR.dll\",\"api_version\":\"1.1\",\"implementation_version\":\"1\",\"description\":\"fixture\",\"disable_environment\":\"DISABLE_XR_APILAYER_DIENERTECH_VECTORXR\"}}");
            var userManifest = Make("vectorxr-plan/vxr-user/vectorxr.json", "{\"file_format_version\":\"1.0.0\",\"api_layer\":{\"name\":\"XR_APILAYER_DIENERTECH_VECTORXR\",\"library_path\":\"missing.dll\",\"api_version\":\"1.1\",\"implementation_version\":\"1\",\"description\":\"fixture\",\"disable_environment\":\"DISABLE_VECTORXR_USER\"}}");
            var dll = Path.Combine(Path.GetDirectoryName(manifest)!, "XR_APILAYER_DIENERTECH_VECTORXR.dll");
            var inventory = new InventorySnapshot { DcsExecutable = exe, OptionsPath = options, PimaxRuntime = runtime,
                Layers = [new("HKLM", manifest, true, VectorXr.LayerName, dll, true), new("HKCU", userManifest, false, VectorXr.LayerName, null, false)] };
            var ofxrDll = Make("vectorxr-plan/ofxr/XR_APILAYER_XRFrameBridge_diagnostic.dll", "fixture ofxr");
            ApplyPlan Build(VrProfile p, string folder) => new DeploymentPlanner(new(null, null, null, OfxrLayerDll: ofxrDll)).Build(p, inventory, Path.Combine(root, "vectorxr-plan", folder));
            Dictionary<string, string> Launch(ApplyPlan plan)
            {
                using var json = JsonDocument.Parse(plan.Files.Single(f => Path.GetFileName(f.Path) == "launch.json").Source.Read());
                return json.RootElement.GetProperty("environment").EnumerateObject().ToDictionary(p => p.Name, p => p.Value.GetString()!);
            }
            string[] Chain(ApplyPlan plan) => plan.LaunchEnvironment.TryGetValue("XR_ENABLE_API_LAYERS", out var v) ? v.Split(';') : [];
            bool Off(ApplyPlan plan) => plan.LaunchEnvironment[VectorXr.DisableVariable] == "1" && plan.LaunchEnvironment["DISABLE_VECTORXR_USER"] == "1" && Launch(plan)[VectorXr.DisableVariable] == "1";
            var off = Build(new VrProfile { QuadViews = QuadProvider.None }, "off");
            Require(Off(off) && !Chain(off).Contains(VectorXr.LayerName) && !off.Files.Any(f => Path.GetFileName(f.Path) == "vectorxr.json"), "off: every registration off in DCS, nothing loaded");
            // On, frame generation off: last in the chain (the only layer here), the registration still off.
            var on = Build(new VrProfile { QuadViews = QuadProvider.None, KeepVectorXrHeadRotation = true }, "on");
            Require(Off(on) && Chain(on).SequenceEqual([VectorXr.LayerName]), "on, no frame generation: loaded last; chain " + string.Join(";", Chain(on)));
            var written = on.Files.Single(f => Path.GetFileName(f.Path) == "vectorxr.json");
            using (var m = JsonDocument.Parse(written.Source.Read()))
            {
                var layer = m.RootElement.GetProperty("api_layer");
                Require(layer.GetProperty("library_path").GetString() == Path.GetFullPath(dll) && !layer.TryGetProperty("disable_environment", out _) && layer.GetProperty("name").GetString() == VectorXr.LayerName,
                    "explicit manifest: absolute library, no disable variable");
            }
            Require(on.LaunchEnvironment["XR_API_LAYER_PATH"] == Path.GetDirectoryName(written.Path), "its manifest is in the profile's layer folder");
            using (var l = JsonDocument.Parse(on.Files.Single(f => Path.GetFileName(f.Path) == "launch.json").Source.Read()))
                Require(l.RootElement.GetProperty("dependencies").EnumerateObject().Any(p => string.Equals(p.Name, Path.GetFullPath(dll), StringComparison.OrdinalIgnoreCase)), "its library is a launch dependency (a VectorXR update re-applies)");
            // On, frame generation on: directly above OFXR, so OFXR and the runtime get the real head.
            var fg = Build(new VrProfile { QuadViews = QuadProvider.None, FrameGen = FrameGeneration.Nvidia, KeepVectorXrHeadRotation = true }, "fg");
            Require(Off(fg) && Chain(fg).SequenceEqual([VectorXr.LayerName, "XR_APILAYER_XRFrameBridge_diagnostic"]), "on, frame generation: above OFXR; chain " + string.Join(";", Chain(fg)));
            // The place in a full chain: below Pupil shift, Cheeky, Quad Views and Ultraleap; above OFXR, else above the
            // eye-tracker bridge, else last.
            Require(VectorXr.InsertAt(["XR_APILAYER_DCSVR_pupil_shift", "XR_APILAYER_CHEEKY_foveated_dlss", "XR_APILAYER_MBUCCHIA_quad_views_foveated", HandTrackingLayer.LayerName, "XR_APILAYER_XRFrameBridge_diagnostic"]) == 4
                && VectorXr.InsertAt(["XR_APILAYER_DCSVR_pupil_shift", "XR_APILAYER_MBUCCHIA_quad_views_foveated"]) == 2
                && VectorXr.InsertAt(["XR_APILAYER_MBUCCHIA_quad_views_foveated", "XR_APILAYER_MBUCCHIA_eye_trackers"]) == 1, "chain positions");
            Require(DeploymentPlanner.RegisteredLayersLoaded(new VrProfile { QuadViews = QuadProvider.None, KeepVectorXrHeadRotation = true }, inventory).Contains(VectorXr.LayerName)
                && !DeploymentPlanner.RegisteredLayersLoaded(new VrProfile { QuadViews = QuadProvider.None }, inventory).Contains(VectorXr.LayerName)
                && DeploymentPlanner.RegisteredLayerTitle(VectorXr.LayerName) == "VectorXR", "turned on or off in Windows: a change Launch DCS applies");
            // On, but VectorXR turned off in Windows: nothing loaded, the variables still set.
            var gone = new DeploymentPlanner(new(null, null, null)).Build(new VrProfile { QuadViews = QuadProvider.None, KeepVectorXrHeadRotation = true },
                inventory with { Layers = [new("HKLM", manifest, false, VectorXr.LayerName, dll, true)] }, Path.Combine(root, "vectorxr-plan", "gone"));
            Require(gone.LaunchEnvironment[VectorXr.DisableVariable] == "1" && !Chain(gone).Contains(VectorXr.LayerName), "turned off in Windows: not loaded");
            // Optimizations only never sets it, with the option or without.
            var desktop = Build(new VrProfile { Desktop = true, KeepVectorXrHeadRotation = true }, "desktop");
            Require(!desktop.LaunchEnvironment.ContainsKey(VectorXr.DisableVariable) && !Chain(desktop).Contains(VectorXr.LayerName) && !new VrProfile { Desktop = true, KeepVectorXrHeadRotation = true }.KeepsVectorXr, "Optimizations only: the pilot's own layers");
            // Saved only when on (WrittenWhenChanged): a profile without it is one older versions open unchanged.
            Require(!JsonData.Serialize(new VrProfile()).Contains("keepVectorXrHeadRotation", StringComparison.OrdinalIgnoreCase)
                && JsonData.Deserialize<VrProfile>(JsonData.Serialize(new VrProfile { KeepVectorXrHeadRotation = true })).KeepVectorXrHeadRotation, "saved when on, read back");
        });

        test("VectorXR settings: the modules that run for DCS, read as VectorXR resolves them", () =>
        {
            var only = VectorXr.ReadSettings(Fixture("pivot-only.json"), @"C:\DCS World\bin\DCS.exe");
            Require(only.Readable && only.Pivot && only.OtherModules.Count == 0, "Pivot only for DCS (matched by file name in any case); another game's Depth and Turbo, a disabled profile and Mirror do not count: " + string.Join(", ", only.OtherModules));
            var stacked = VectorXr.ReadSettings(Fixture("stacked.json"), "DCS.exe");
            Require(stacked.Readable && stacked.Pivot && stacked.OtherModules.SequenceEqual(["Frame Generation", "Quadviews", "Depth"]),
                "module-wide Quadviews, a DCS profile for frame generation and Depth (enabled when unsaid), a full path in match.exe, a trailing comma: " + string.Join(", ", stacked.OtherModules));
            var byDefault = VectorXr.ReadSettings(Fixture("default-pivot.json"), "DCS.exe");
            Require(byDefault.Readable && byDefault.Pivot && byDefault.OtherModules.Count == 0, "Pivot's default profile applies to every game, also one not listed");
            var pivotOff = VectorXr.ReadSettings(Fixture("pivot-off.json"), "DCS.exe");
            Require(pivotOff.Readable && !pivotOff.Pivot, "a disabled Pivot profile for DCS: no head rotation");
            Require(!VectorXr.ReadSettings(Fixture("pivot-only.json"), "DCS_mt.exe").Pivot, "another exe name: not DCS's profile");
            var unknown = VectorXr.ReadSettings(Fixture("unknown-layout.json"), "DCS.exe");
            Require(!unknown.Readable && unknown.Problem!.Contains("unknown layout"), "an unknown layout is said, never guessed");
            Require(!VectorXr.ReadSettings(Path.Combine(root, "vectorxr-none/settings.json"), "DCS.exe").Readable && !VectorXr.ParseSettings("{ not json", null, "DCS.exe").Readable && !VectorXr.ReadSettings(null, "DCS.exe").Readable, "missing, broken, no location");
            // Read only: the file is unchanged, and a file VectorXR holds open for writing can still be read.
            var copy = Path.Combine(root, "vectorxr-open/settings.json"); Directory.CreateDirectory(Path.GetDirectoryName(copy)!); File.Copy(Fixture("pivot-only.json"), copy);
            var before = File.ReadAllBytes(copy);
            using (new FileStream(copy, FileMode.Open, FileAccess.ReadWrite, FileShare.ReadWrite)) Require(VectorXr.ReadSettings(copy, "DCS.exe").Pivot, "read while another program has it open");
            foreach (var part in new[] { "\"id\": \"", "\"applicationIds\": [\"" })
            {
                var broken = File.ReadAllText(Fixture("pivot-only.json")).Replace(part, part + "\\ud800"); var half = copy + ".half"; File.WriteAllText(half, broken);
                Require(broken.Contains("ud800") && VectorXr.ReadSettings(half, "DCS.exe") is not null, "half a character in " + part);
            }
            Require(File.ReadAllBytes(copy).SequenceEqual(before), "never written");
        });

        test("VectorXR settings location: VECTORXR_CONFIG_PATH, else LOCALAPPDATA\\VectorXR\\config\\settings.json", () =>
        {
            var saved = Environment.GetEnvironmentVariable(VectorXr.ConfigVariable);
            try
            {
                Environment.SetEnvironmentVariable(VectorXr.ConfigVariable, null);
                Require(VectorXr.DefaultConfigPath() == Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "VectorXR", "config", "settings.json"), VectorXr.DefaultConfigPath() ?? "null");
                Environment.SetEnvironmentVariable(VectorXr.ConfigVariable, "\"" + Path.Combine(root, "own.json") + "\"");
                Require(VectorXr.DefaultConfigPath() == Path.Combine(root, "own.json"), "its own variable, quotes removed");
            }
            finally { Environment.SetEnvironmentVariable(VectorXr.ConfigVariable, saved); }
        });

        test("VectorXR checks: off says it stays off, on reads its settings, warns on stacking, Pimax Quad Views and XRNeckSafer", () =>
        {
            var provider = VectorXr.ConfigPathProvider;
            try
            {
                var installed = new InventorySnapshot { DcsExecutable = @"C:\DCS World\bin\DCS.exe", Layers = [Layer(VectorXr.LayerName)] };
                var bundled = new VrProfile { QuadViews = QuadProvider.QuadViewsFoveated };
                var keep = bundled with { KeepVectorXrHeadRotation = true };
                ReadinessCheck[] Run(VrProfile p, InventorySnapshot inv, string fixture) { VectorXr.ConfigPathProvider = () => fixture; return VectorXr.Checks(p, inv).ToArray(); }
                var off = Run(bundled, installed, Fixture("stacked.json"));
                Require(off.Single() is { Id: "vectorxr", State: CheckState.Pass } o && o.Detail.Contains("turns it off for DCS only") && o.Detail.Contains("Keep VectorXR head rotation"), "off: one pass line, as before, with the way to keep it");
                Require(Run(bundled, new InventorySnapshot(), Fixture("stacked.json")).Length == 0, "off and not installed: nothing");
                Require(Run(bundled with { Desktop = true, KeepVectorXrHeadRotation = true }, installed, Fixture("stacked.json")).Length == 0, "Optimizations only: nothing");
                bool Offers(VrProfile p, InventorySnapshot inv, string fixture) { VectorXr.ConfigPathProvider = () => fixture; return VectorXr.OffersHeadRotation(p, inv); }
                Require(Offers(bundled, installed, Fixture("pivot-only.json")) && Offers(bundled, installed, Fixture("default-pivot.json")) && Offers(bundled, installed, Fixture("unknown-layout.json")), "Home offers it while Pivot turns DCS's view, or its settings are not understood");
                Require(!Offers(bundled, installed, Fixture("pivot-off.json")) && !Offers(bundled, installed, Path.Combine(root, "vectorxr-none/settings.json")) && !Offers(keep, installed, Fixture("pivot-only.json"))
                    && !Offers(bundled with { QuadViews = QuadProvider.PimaxNative }, installed, Fixture("pivot-only.json")) && !Offers(bundled with { Desktop = true }, installed, Fixture("pivot-only.json")) && !Offers(bundled, new InventorySnapshot(), Fixture("pivot-only.json"))
                    && !Offers(bundled, installed with { Layers = [Layer(VectorXr.LayerName, disable: false)] }, Fixture("pivot-only.json")), "no offer: Pivot off, never set up, already on, on a monitor, not installed, a version that cannot be moved");
                var neck = installed with { Layers = [Layer(VectorXr.LayerName), Layer("XR_APILAYER_NOVENDOR_XRNeckSafer")] };
                Require(!Offers(bundled, neck, Fixture("pivot-only.json")) && Offers(bundled with { LayersOffForDcs = ["XR_APILAYER_NOVENDOR_XRNeckSafer"] }, neck, Fixture("pivot-only.json")), "no offer beside XRNeckSafer, whose turn would add up, unless it is off for DCS");
                var missing = Run(keep, new InventorySnapshot { Layers = [Layer(VectorXr.LayerName) with { Enabled = false }] }, Fixture("pivot-only.json"));
                Require(missing.Single() is { State: CheckState.Manual } m && m.Detail.Contains("not installed"), "on, but turned off in Windows");
                var good = Run(keep, installed, Fixture("pivot-only.json"));
                Require(good.Single() is { Id: "vectorxr", State: CheckState.Pass } g && g.Detail.Contains("Pivot") && g.Detail.Contains("other modules are off"), "Pivot only: one pass");
                var stacked = Run(keep, installed, Fixture("stacked.json"));
                Require(stacked.Single(c => c.Id == "vectorxr-modules") is { State: CheckState.Warning } s && s.Detail == "VectorXR has Frame Generation, Quadviews and Depth on for DCS. They would stack on this profile's own. In VectorXR, turn them off for DCS and keep only Pivot.", "stacking: names what to turn off");
                Require(stacked.Single(c => c.Id == "vectorxr").State == CheckState.Pass, "Pivot itself still on");
                Require(Run(keep, installed, Fixture("pivot-off.json")).Single() is { State: CheckState.Manual } p && p.Detail.Contains("Pivot is off for DCS"), "Pivot off for DCS: said");
                Require(Run(keep, installed, Fixture("unknown-layout.json")).Single() is { State: CheckState.Manual } u && u.Detail.Contains("could not be read") && u.Detail.Contains("only Pivot"), "unknown layout: check it yourself");
                var pimax = Run(keep with { QuadViews = QuadProvider.PimaxNative }, installed, Fixture("pivot-only.json"));
                Require(pimax.Single(c => c.Id == "vectorxr-pimax-quad") is { State: CheckState.Warning } q && q.Detail.Contains("Pimax Quad Views") && q.Detail.Contains("Bundled Quad Views"), "Pimax's own Quad Views: warned");
                Require(!Run(keep with { QuadViews = QuadProvider.None }, installed, Fixture("pivot-only.json")).Any(c => c.Id == "vectorxr-pimax-quad"), "stereo: no Quad Views warning");
                var both = Run(keep, installed with { Layers = [Layer(VectorXr.LayerName), Layer("XR_APILAYER_NOVENDOR_XRNeckSafer")] }, Fixture("pivot-only.json"));
                Require(both.Single(c => c.Id == "vectorxr-necksafer") is { State: CheckState.Warning } n && n.Detail.Contains("add up"), "XRNeckSafer and VectorXR together: the turns add up");
                Require(good.Concat(stacked).Concat(pimax).Concat(both).All(c => c.State != CheckState.Error), "never a blocker");
                // REVIEW_R5 #15: a registration without a disable variable cannot be turned off or moved for DCS alone.
                var stuck = installed with { Layers = [Layer(VectorXr.LayerName, disable: false)] };
                Require(Run(keep, stuck, Fixture("pivot-only.json")).Single() is { Id: "vectorxr", State: CheckState.Manual } sk && sk.Detail.Contains("can't be moved below Quad Views"), "on, a registration that cannot be moved: said, not a pass");
                Require(Run(bundled, stuck, Fixture("pivot-only.json")).Single() is { Id: "vectorxr", State: CheckState.Manual } so && so.Detail.Contains("can't be turned off for DCS alone"), "off, a registration that cannot be turned off: said, not 'keeps it off'");
                // Through the Checks: the VectorXR lines are there, and VectorXR is never in the general other-layers warning.
                VectorXr.ConfigPathProvider = () => Fixture("stacked.json");
                var report = Readiness.Check(keep, installed, new ControlService(root, Path.Combine(root, "vectorxr-check/state")));
                Require(report.Checks.Any(c => c.Id == "vectorxr-modules") && !report.Checks.Any(c => c.Id == "implicit-layers"), string.Join("; ", report.Checks.Select(c => c.Id)));
            }
            finally { VectorXr.ConfigPathProvider = provider; }
        });

        test("XRNeckSafer gets its own line among the other layers: it works with these settings and its author now recommends VectorXR", () =>
        {
            var necksafer = Layer("XR_APILAYER_NOVENDOR_XRNeckSafer");
            Require(OtherLayers.Classify(necksafer) == OtherLayerKind.NeckSafer, "classified");
            var qv = new VrProfile { QuadViews = QuadProvider.QuadViewsFoveated };
            var checks = OtherLayers.Checks(qv, [necksafer, Layer("XR_APILAYER_FREDEMMOTT_OpenKneeboard")]).ToArray();
            Require(checks.Single(c => c.Id == "layer-xrnecksafer") is { State: CheckState.Pass } n && n.Detail.StartsWith("XRNeckSafer is on and works with these settings.", StringComparison.Ordinal) && n.Detail.Contains("recommends VectorXR") && n.Detail.Contains("Keep VectorXR head rotation"), "its own pass line");
            Require(checks.Single(c => c.Id == "layer-known").Detail == "OpenKneeboard is on. It works alongside these settings.", "not in the harmless list any more");
            Require(!OtherLayers.Checks(qv with { KeepVectorXrHeadRotation = true }, [necksafer]).Single().Detail.Contains("Keep VectorXR head rotation"), "with VectorXR kept, no pointer to the option");
        });

        test("Other VR add-ons: Off for DCS sets each named layer's own disable variable at launch, also in Optimizations only; layers the app handles and ones without a variable are never offered", () =>
        {
            var toolkit = Layer("XR_APILAYER_MBUCCHIA_toolkit"); var kneeboard = Layer("XR_APILAYER_FREDEMMOTT_OpenKneeboard");
            var stuck = Layer("XR_APILAYER_SOMEONE_overlay", disable: false); var vector = Layer(VectorXr.LayerName); var hands = Layer(HandTrackingLayer.LayerName);
            var gone = new LayerFact("HKCU", Make("vectorxr-layers/gone.json", "{}"), true, "XR_APILAYER_SOMEONE_gone", null, false);
            var offInWindows = toolkit with { Enabled = false, Scope = "HKCU" };
            bool Can(params LayerFact[] l) => OtherLayers.CanTurnOff(l, new VrProfile());
            Require(Can(toolkit) && Can(kneeboard) && !Can(stuck) && !Can(vector) && !Can(hands) && !Can(gone) && !Can(offInWindows) && Can(toolkit, offInWindows), "who can be turned off");
            // A second registration of the same name without the variable would still load: no switch for that name.
            var twin = Layer("XR_APILAYER_MBUCCHIA_toolkit", disable: false) with { Scope = "HKCU" };
            Require(!Can(toolkit, twin) && !Can(twin, toolkit), "a twin without its variable: no switch, in either order");
            var twinInventory = new InventorySnapshot { Layers = [toolkit, twin] };
            var twinProfile = new VrProfile { LayersOffForDcs = ["XR_APILAYER_MBUCCHIA_toolkit"] };
            Require(!OtherLayers.LaunchDisables(twinProfile, twinInventory).Any() && OtherLayers.AddOns(twinProfile, twinInventory).Single() is { CanTurnOff: false, State: "warn" }
                && !OtherLayers.Checks(twinProfile with { QuadViews = QuadProvider.QuadViewsFoveated }, [toolkit, twin]).Any(c => c.Id == "layers-off-for-dcs"), "the twin: not reported as off");
            // Cheeky and OFXR of the pilot's own: replaced only while the profile loads its own Cheeky (which turns the
            // registered one off by its variable); otherwise lines of their own, with the switch.
            var cheeky = new LayerFact("HKLM", Make("vectorxr-layers/cheeky.json", "{\"file_format_version\":\"1.0.0\",\"api_layer\":{\"name\":\"XR_APILAYER_CHEEKY_foveated_dlss\",\"library_path\":\"layer.dll\",\"api_version\":\"1.1\",\"implementation_version\":\"1\",\"description\":\"fixture\",\"disable_environment\":\"CHEEKY_OPENXR_LAYER_DISABLE\"}}"), true, "XR_APILAYER_CHEEKY_foveated_dlss", null, true);
            var ofxr = Layer("XR_APILAYER_XRFrameBridge_diagnostic"); var own = new InventorySnapshot { Layers = [cheeky, ofxr] };
            var dlss5 = new VrProfile { NeuralRendering = true, FrameGen = FrameGeneration.Off };
            var withDlss = OtherLayers.AddOns(dlss5, own); var withoutDlss = OtherLayers.AddOns(new VrProfile { FrameGen = FrameGeneration.Off }, own);
            Require(withDlss.Single(l => l.Name == cheeky.Name) is { CanTurnOff: false, Note: "Its own copy stays off for DCS: DCS Control loads its own." }
                && withoutDlss.Single(l => l.Name == cheeky.Name) is { CanTurnOff: true, Note: "Loads in DCS as in other games.", Title: "Cheeky (DLSS)" }
                && withoutDlss.Single(l => l.Name == ofxr.Name) is { CanTurnOff: true, State: "info" }
                && OtherLayers.AddOns(new VrProfile { FrameGen = FrameGeneration.Nvidia }, own).Single(l => l.Name == ofxr.Name) is { CanTurnOff: true, State: "warn", Note: "Can clash with DCS Control's own frame generation." },
                string.Join(" | ", withDlss.Concat(withoutDlss)));
            // The pilot's own OFXR with the variable Launch DCS sets for every VR profile: off for DCS, so no clash and no switch.
            var ownOfxr = new LayerFact("HKCU", Make("vectorxr-layers/ofxr-own.json", "{\"file_format_version\":\"1.0.0\",\"api_layer\":{\"name\":\"XR_APILAYER_XRFrameBridge_diagnostic\",\"library_path\":\"layer.dll\",\"api_version\":\"1.1\",\"implementation_version\":\"1\",\"description\":\"fixture\",\"disable_environment\":\"XRFG_DISABLE_OFXR_BRIDGE\"}}"), true, "XR_APILAYER_XRFrameBridge_diagnostic", null, true);
            OtherLayers.AddOn OfxrLine(VrProfile p, params LayerFact[] layers) => OtherLayers.AddOns(p, new InventorySnapshot { Layers = layers }).Single();
            var generated = new VrProfile { FrameGen = FrameGeneration.Nvidia }; var ungenerated = new VrProfile { FrameGen = FrameGeneration.Off };
            Require(OfxrLine(generated, ownOfxr) is { CanTurnOff: false, State: "ok", Note: "Its own copy stays off for DCS: DCS Control loads its own." }, "own OFXR, frame generation on: " + OfxrLine(generated, ownOfxr));
            Require(OfxrLine(ungenerated, ownOfxr) is { CanTurnOff: false, State: "info", Note: "Its own copy stays off for DCS. Use Frame generation under Picture instead." }, "own OFXR, frame generation off: " + OfxrLine(ungenerated, ownOfxr));
            Require(OfxrLine(generated with { Desktop = true }, ownOfxr) is { CanTurnOff: true, State: "info", Note: "Loads in DCS as in other games." }, "own OFXR, Optimizations only: " + OfxrLine(generated with { Desktop = true }, ownOfxr));
            Require(OfxrLine(generated, ownOfxr, Layer("XR_APILAYER_XRFrameBridge_diagnostic", disable: false)) is { CanTurnOff: false, State: "warn" } twinOfxr && twinOfxr.Note.StartsWith("Can clash", StringComparison.Ordinal), "a second registration without the variable still loads");
            // A VectorXR without its variable cannot be turned off for DCS: said so, not "off for DCS".
            var oldVector = Layer(VectorXr.LayerName, disable: false);
            Require(OtherLayers.AddOns(new VrProfile(), new InventorySnapshot { Layers = [oldVector] }).Single() is { State: "warn" } v && v.Note.Contains("Update VectorXR"), "an old VectorXR");
            var exe = Make("addons-plan/bin/DCS.exe", "fixture"); var options = Make("addons-plan/options.lua", Lua);
            var runtime = Make("addons-plan/runtime.json", "{\"runtime\":{\"library_path\":\"runtime.dll\"}}"); Make("addons-plan/runtime.dll", "fixture");
            var inventory = new InventorySnapshot { DcsExecutable = exe, OptionsPath = options, PimaxRuntime = runtime, Layers = [toolkit, offInWindows, kneeboard, stuck, vector, hands, gone] };
            var profile = new VrProfile { QuadViews = QuadProvider.None, LayersOffForDcs = ["xr_apilayer_mbucchia_TOOLKIT", "XR_APILAYER_SOMEONE_overlay", VectorXr.LayerName, HandTrackingLayer.LayerName] };
            Require(OtherLayers.LaunchDisables(profile, inventory).SequenceEqual(["DISABLE_XR_APILAYER_MBUCCHIA_toolkit"]), "only the toolkit's variable (every registration of it, once): " + string.Join(",", OtherLayers.LaunchDisables(profile, inventory)));
            foreach (var (name, p) in new[] { ("VR", profile), ("Optimizations only", profile with { Desktop = true }) })
            {
                var plan = new DeploymentPlanner(new(null, null, null)).Build(p, inventory, Path.Combine(root, "addons-plan", name.Replace(' ', '-')));
                Require(plan.LaunchEnvironment.GetValueOrDefault("DISABLE_XR_APILAYER_MBUCCHIA_toolkit") == "1" && !plan.LaunchEnvironment.ContainsKey("DISABLE_XR_APILAYER_FREDEMMOTT_OpenKneeboard"), name + ": the toolkit off, the kneeboard on");
            }
            var none = new DeploymentPlanner(new(null, null, null)).Build(profile with { LayersOffForDcs = [] }, inventory, Path.Combine(root, "addons-plan", "none"));
            Require(!none.LaunchEnvironment.ContainsKey("DISABLE_XR_APILAYER_MBUCCHIA_toolkit"), "nothing named: nothing turned off");
            // The card: one line per layer name, layers off in Windows left out, the switch where it can work.
            var lines = OtherLayers.AddOns(profile, inventory);
            OtherLayers.AddOn Line(string n) => lines.Single(l => l.Name == n);
            Require(lines.Count == 6 && Line("XR_APILAYER_MBUCCHIA_toolkit") is { CanTurnOff: true, Title: "OpenXR Toolkit", Note: "Off for DCS. Other games keep it." }
                && Line("XR_APILAYER_FREDEMMOTT_OpenKneeboard") is { CanTurnOff: true, State: "ok", Title: "OpenKneeboard" }
                && Line("XR_APILAYER_SOMEONE_overlay") is { CanTurnOff: false, State: "warn" } other && other.Note.Contains("in its own app") && other.Title == "SOMEONE overlay"
                && Line(VectorXr.LayerName) is { CanTurnOff: false, Title: "VectorXR" } && Line(HandTrackingLayer.LayerName) is { CanTurnOff: false }
                && Line("XR_APILAYER_SOMEONE_gone") is { CanTurnOff: false, State: "info" }, string.Join(" | ", lines));
            Require(OtherLayers.AddOns(new VrProfile { QuadViews = QuadProvider.QuadViewsFoveated }, inventory).Single(l => l.Name == "XR_APILAYER_MBUCCHIA_toolkit") is { State: "warn", Note: "Does not work with Quad Views." }, "not off: the toolkit's warning");
            // Home offers to turn the toolkit off while DCS gets quad views.
            var quad = new VrProfile { QuadViews = QuadProvider.QuadViewsFoveated }; var withToolkit = inventory with { Layers = [toolkit, kneeboard] };
            Require(AddOnOffers.For(quad, withToolkit).SequenceEqual([AddOnOffers.ToolkitOff]), "the toolkit with Quad Views");
            Require(AddOnOffers.For(quad with { LayersOffForDcs = [OtherLayers.ToolkitLayer] }, withToolkit).Count == 0 && AddOnOffers.For(quad with { QuadViews = QuadProvider.None }, withToolkit).Count == 0
                && AddOnOffers.For(quad with { Desktop = true }, withToolkit).Count == 0 && AddOnOffers.For(quad, inventory with { Layers = [kneeboard] }).Count == 0
                && AddOnOffers.For(quad, inventory with { Layers = [toolkit with { Enabled = false }] }).Count == 0 && AddOnOffers.For(quad, inventory with { Layers = [Layer(OtherLayers.ToolkitLayer, disable: false)] }).Count == 0,
                "no offer: off already, no quad views, on a monitor, not there, off in Windows, no switch for DCS alone");
            // Process Lasso next to CPU Boost, on a monitor too: Home and Checks say it.
            var lasso = new InventorySnapshot { ProcessLassoRunning = true }; var boosted = new VrProfile { CpuBoost = true, Desktop = true };
            Require(AddOnOffers.For(boosted, lasso).SequenceEqual([AddOnOffers.OneCpuManager]) && ProcessLasso.Check(boosted, lasso) is { Id: "process-lasso", State: CheckState.Manual }, "Process Lasso with CPU Boost");
            Require(AddOnOffers.For(boosted with { CpuBoost = false }, lasso).Count == 0 && AddOnOffers.For(boosted, new InventorySnapshot()).Count == 0 && ProcessLasso.Check(boosted with { CpuBoost = false }, lasso) is null, "nothing with CPU Boost off or without Process Lasso");
            // ReShade in DCS with Engine Optimizations on: what it is decides the text; not set up but not loading, or another program.
            var engine = new VrProfile { EngineOptimizations = true, CpuBoost = false }; var bare = new InventorySnapshot();
            IReadOnlyList<string> Beside(VrProfile p, params string[] files) => AddOnOffers.For(p, bare, graphics: new GraphicsAddon(GraphicsAddons.ReShade, null, files));
            Require(Beside(engine, "dxgi.dll").SequenceEqual([AddOnOffers.ReShade]) && Beside(engine, "dxgi2.dll", "reshade DCS VREM.addon64").SequenceEqual([AddOnOffers.ReShadeVrem])
                && Beside(engine, "dxgi.dll", "DCS_VREM2.addon64", "x.addon").SequenceEqual([AddOnOffers.ReShadeAddOn]), "ReShade alone, with VREM, with another add-on");
            Require(Beside(engine with { EngineOptimizations = false }, "dxgi.dll").Count == 0 && Beside(engine, "ReShade.ini").Count == 0 && AddOnOffers.For(engine, bare).Count == 0
                && AddOnOffers.For(engine, bare, graphics: new GraphicsAddon("Some Overlay", null, ["dxgi.dll"])).Count == 0, "no engine, no DLL, nothing found, another program");
            // Checks: the turned-off ones get one pass line instead of their warning.
            var checks = OtherLayers.Checks(profile with { QuadViews = QuadProvider.QuadViewsFoveated }, [toolkit, kneeboard]).ToArray();
            Require(checks.Single(c => c.Id == "layers-off-for-dcs") is { State: CheckState.Pass, Detail: "OpenXR Toolkit is off for DCS (VR add-ons). Other games keep it." } && !checks.Any(c => c.Id == "layer-openxr-toolkit") && checks.Any(c => c.Id == "layer-known"), string.Join("; ", checks.Select(c => c.Id)));
            // Saved only when set: profiles of earlier versions, which refuse unknown keys, stay readable.
            Require(!JsonData.Serialize(new VrProfile()).Contains("layersOffForDcs") && JsonData.Serialize(profile).Contains("layersOffForDcs"), "written only when set");
            Require(JsonData.Deserialize<VrProfile>(JsonData.Serialize(profile)).LayersOffForDcs.SequenceEqual(profile.LayersOffForDcs), "round trip");
        });
    }
}
