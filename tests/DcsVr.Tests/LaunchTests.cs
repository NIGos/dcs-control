using System.Diagnostics;
using System.Text;
using DcsVr.Core;

namespace DcsVr.Tests;

/// <summary>Launch DCS and Launch in 2D: the draft applied at launch, what the pilot's own changes keep, Optimizations only.</summary>
static class LaunchTests
{
    // Launch in 2D, then the pilot changes DCS's window, frame limit and V-sync there: the new values are the pilot's own.
    internal static (ControlService Service, InventorySnapshot Inventory, string Options, Func<string, string?> Get, Action<string, string> Set) MonitorChanges(string name, string graphics)
    {
        var prefix = "launch-2d-changes/" + name;
        var exe = Make(prefix + "/bin/DCS.exe", "Never execute this fixture"); var options = Make(prefix + "/options.lua", "options = { VR = {enable=false}, graphics = { " + graphics + " Upscaling=\"DLSS\", }, miscellaneous = { launcher=true, }, }");
        var runtime = Make(prefix + "/runtime.json", "{\"runtime\":{\"library_path\":\"runtime.dll\"}}"); Make(prefix + "/runtime.dll", "Never load this fixture");
        var service = new ControlService(root, Path.Combine(root, prefix, "state")); var inventory = new InventorySnapshot { DcsExecutable = exe, OptionsPath = options, PimaxRuntime = runtime };
        service.Apply(service.Preview(new VrProfile { SmallDcsWindow = true, DisableDcsVSync = true }, inventory));
        return (service, inventory, options, key => new LuaOptions(File.ReadAllText(options)).Get(key.Split('.')), (key, raw) => AtomicFile.WriteText(options, new LuaOptions(File.ReadAllText(options)).SetLiteral(key.Split('.'), raw)));
    }
    internal const string MonitorGraphics = "width=2560, height=1440, fullScreen=true, aspect=1.7777777777778, sync=true, maxFPS=144,";
    // ---- Launch DCS: one click brings the installed profile in line with the draft, then launches ---------------------
    internal static (ControlService Service, InventorySnapshot Inventory, string Options, string Runtime) SyncFixture(string name)
    {
        var prefix = "launch-sync/" + name;
        var exe = Make(prefix + "/bin/DCS.exe", "Never execute this fixture"); var options = Make(prefix + "/options.lua", Lua);
        Make(prefix + "/runtime.dll", "Never load this fixture"); var runtime = Make(prefix + "/runtime.json", "{\"runtime\":{\"library_path\":\"runtime.dll\"}}");
        return (new ControlService(root, Path.Combine(root, prefix, "state")), new() { DcsExecutable = exe, OptionsPath = options, PimaxRuntime = runtime }, options, runtime);
    }

    public static void Register()
    {
        Test("Optimizations only leaves DCS, its VR setting, runtime and layers as the user has them, and adds only the optimizations", () =>
        {
            var exe = Make("desktop/bin/DCS.exe", "fixture");
            var options = Make("desktop/sg/DCS/Config/options.lua", "options = {\n\t[\"VR\"] = {\n\t\t[\"enable\"] = true,\n\t},\n\t[\"graphics\"] = {\n\t\t[\"maxFPS\"] = 144,\n\t\t[\"width\"] = 2560,\n\t\t[\"height\"] = 1440,\n\t\t[\"fullScreen\"] = true,\n\t},\n}\n");
            var engine = Path.GetDirectoryName(Make("desktop/components/dcsqvcull/DcsQvCull.dll", "loader"))!;
            Make("desktop/components/dcsqvcull/DcsQvCullPayload.dll", "payload"); Make("desktop/components/dcsqvcull/DcsQvCull.lua", "-- hook");
            // No OpenXR runtime on this PC at all.
            var inventory = new InventorySnapshot { DcsExecutable = exe, OptionsPath = options };
            var vr = new VrProfile { QuadViews = QuadProvider.QuadViewsFoveated, NeuralRendering = true, FrameGen = FrameGeneration.Nvidia, CpuBoost = true, EngineOptimizations = true, BoostPrefetch = PrefetchFix.Skip,
                SmallDcsWindow = true, LowerMonitor = true, PauseTobiiDesktop = true, FpsLimit = FpsLimitMode.MatchRefresh, DisableDcsVSync = true };
            var desktop = ProfileValidation.ResolveFeatures(vr with { Desktop = true });
            // The VR settings stay in the profile for the next VR flight (an app restart, Pimax again); none of them runs.
            Require(desktop.QuadViews == QuadProvider.QuadViewsFoveated && desktop.NeuralRendering && desktop.FrameGen == FrameGeneration.Nvidia && desktop.PauseTobiiDesktop, "VR settings kept");
            var launch = desktop.ForLaunch();
            Require(launch.QuadViews == QuadProvider.None && !launch.NeuralRendering && launch.FrameGen == FrameGeneration.Off && !launch.UsesCheeky && !launch.UsesQuadFocus && !desktop.UsesTobiiPause, "VR features off at launch");
            Require(ProfileValidation.ResolveFeatures(desktop with { Desktop = false }) is { QuadViews: QuadProvider.QuadViewsFoveated, NeuralRendering: true, UsesQuadFocus: true }, "Pimax again brings them back");
            Require(desktop.SmallDcsWindow && desktop.LowerMonitor && !desktop.UsesSmallDcsWindow && !desktop.UsesLowerMonitor && desktop.UsesBoostHelper && !desktop.BoostHelperElevated, "VR helpers kept for later but not run");
            var planner = new DeploymentPlanner(new(null, null, null, EngineDirectory: engine));
            var plan = planner.Build(desktop, inventory, Path.Combine(root, "desktop/managed"));
            // No OpenXR variable at all: the PC's own runtime and layers (another headset, its own Quad Views) stay in charge.
            Require(plan.LaunchEnvironment.Keys.All(k => !k.StartsWith("XR", StringComparison.OrdinalIgnoreCase) && !k.StartsWith("DISABLE_", StringComparison.OrdinalIgnoreCase) && !k.StartsWith("DCSVR_PREFETCH", StringComparison.OrdinalIgnoreCase)), string.Join(",", plan.LaunchEnvironment.Keys));
            // options.lua is not touched: VR on or off, frame limit, window and vertical sync stay the user's.
            Require(plan.Files.All(f => f.Path != options));
            // The optimizations (prefetch fix included, in DcsQvCull.ini) go to Saved Games; nothing to DCS's install folder.
            var ini = Encoding.Unicode.GetString(plan.Files.Single(f => f.Path.EndsWith("DcsQvCull.ini", StringComparison.OrdinalIgnoreCase)).Content);
            Require(ini.Contains("Mode=skip") && plan.Files.All(f => !f.Path.StartsWith(Path.GetDirectoryName(Path.GetFullPath(exe))!, StringComparison.OrdinalIgnoreCase)));
            Require(!LaunchSafety.ProfileFolders(desktop, inventory).Contains(Path.GetDirectoryName(exe)!, StringComparer.OrdinalIgnoreCase));
            Require(plan.Files.All(f => !f.Path.Contains("quadviews", StringComparison.OrdinalIgnoreCase) && !f.Path.Contains("ofxr", StringComparison.OrdinalIgnoreCase)));
            // The readiness checks never ask for a runtime or a headset.
            Require(!ProfileValidation.Validate(desktop, inventory).Any(i => i.Severity == IssueSeverity.Error));
            // A former Sboys user without SteamVR, and VR settings that need a runtime file, never block Optimizations only.
            Require(!ProfileValidation.Validate(desktop with { Runtime = RuntimeKind.SboysSteamVr }, inventory).Any(i => i.Severity == IssueSeverity.Error), "Sboys route kept, SteamVR absent");
            // A VR profile on the same PC still needs its runtime.
            try { planner.Build(ProfileValidation.ResolveFeatures(vr with { NeuralRendering = false }), inventory, Path.Combine(root, "desktop/managed-vr")); Require(false, "VR without a runtime must be refused"); }
            catch (InvalidDataException e) { Require(e.Message.Contains("OpenXR runtime")); }
        });
        Test("GitHub #65: a VR profile with Quad Views off and none of our OpenXR layers leaves the pilot's own Quad Views on; our layers or a provider still turn it off", () =>
        {
            const string OwnQv = "DISABLE_XR_APILAYER_MBUCCHIA_quad_views_foveated";
            var exe = Make("own-qv/bin/DCS.exe", "fixture");
            var options = Make("own-qv/sg/DCS/Config/options.lua", "options = {\n\t[\"VR\"] = {\n\t\t[\"enable\"] = true,\n\t\t[\"openxr_quadView\"] = true,\n\t},\n\t[\"graphics\"] = {\n\t\t[\"maxFPS\"] = 90,\n\t\t[\"sync\"] = true,\n\t},\n}\n");
            var runtime = Make("own-qv/runtime.json", "{\"runtime\":{\"library_path\":\"runtime.dll\"}}"); Make("own-qv/runtime.dll", "fixture");
            var engine = Path.GetDirectoryName(Make("own-qv/components/dcsqvcull/DcsQvCull.dll", "loader"))!;
            Make("own-qv/components/dcsqvcull/DcsQvCullPayload.dll", "payload"); Make("own-qv/components/dcsqvcull/DcsQvCull.lua", "-- hook");
            Make("own-qv/components/dcsqvcull/" + ConfigurationWriters.CpuOptDll, "cpu opt");
            var ofxrDll = Make("own-qv/components/ofxr/XR_APILAYER_XRFrameBridge_diagnostic.dll", "fixture ofxr");
            var pupilDll = Make("own-qv/components/pupilshift/XR_APILAYER_DCSVR_pupil_shift.dll", "fixture pupil shift");
            var inventory = new InventorySnapshot { DcsExecutable = exe, OptionsPath = options, PimaxRuntime = runtime };
            var planner = new DeploymentPlanner(new(null, null, null, OfxrLayerDll: ofxrDll, EngineDirectory: engine, PupilShiftDll: pupilDll));
            var noLayerPlanner = new DeploymentPlanner(new(null, null, null, OfxrLayerDll: ofxrDll, EngineDirectory: engine));
            var n = 0;
            ApplyPlan Build(VrProfile p, DeploymentPlanner? other = null) => (other ?? planner).Build(p, inventory, Path.Combine(root, "own-qv/managed" + n++));
            static string Chain(ApplyPlan plan) => plan.LaunchEnvironment.GetValueOrDefault("XR_ENABLE_API_LAYERS") ?? "(unset)";
            // The reporter's profile: Pimax headset, Quad Views off, no frame generation, DLSS 5, pupil shift or Depth boost; only
            // Engine Optimizations and CPU Boost. DCS's own openxr_quadView = true stays, and their Quad-Views-Foveated install
            // (registered in Windows) keeps running for DCS: before the fix it was turned off and DCS rendered full stereo.
            var issue = ProfileValidation.ResolveFeatures(new VrProfile { Runtime = RuntimeKind.Pimax, QuadViews = QuadProvider.None, FrameGen = FrameGeneration.Off,
                NeuralRendering = false, FoveatedDlss = false, PupilShift = false, DepthBoost = false, EngineOptimizations = true, CpuBoost = true, EngineCpuOptInflate = true });
            var plan = Build(issue);
            Require(Chain(plan) == "" && plan.LaunchEnvironment["XR_API_LAYER_PATH"] == "", "no layer of ours: " + Chain(plan));
            Require(!plan.LaunchEnvironment.ContainsKey(OwnQv), "the pilot's own Quad Views is left on: " + string.Join(",", plan.LaunchEnvironment.Keys));
            Require(plan.Files.Any(f => f.Path.EndsWith("DcsQvCull.ini", StringComparison.OrdinalIgnoreCase)), "Engine Optimizations installed");
            Require(plan.Files.Where(f => f.Path == options).SelectMany(f => f.LuaChanges ?? []).All(c => c.Path != "VR.openxr_quadView"), "DCS's quad view option is left as it is");
            Require(plan.LaunchEnvironment[VectorXr.DisableVariable] == "1" && plan.LaunchEnvironment["XRFG_DISABLE_OFXR_BRIDGE"] == "1", "VectorXR and a registered OFXR stay off for DCS as before");
            Require(!DeploymentPlanner.OwnQuadViewsOff(issue, []), "the rule on its own");
            // 3D audio's late head tracking loads the pupil shift layer only when the component is there: the rule follows the chain.
            var audio = issue with { BinauralAudio = true, BinauralLateHeadTracking = true };
            var withHeadPose = Build(audio); var withoutHeadPose = Build(audio, noLayerPlanner);
            Require(Chain(withHeadPose) == "XR_APILAYER_DCSVR_pupil_shift" && withHeadPose.LaunchEnvironment[OwnQv] == "1", "pupil shift layer in the chain: own Quad Views off; " + Chain(withHeadPose));
            Require(Chain(withoutHeadPose) == "" && !withoutHeadPose.LaunchEnvironment.ContainsKey(OwnQv), "no pupil shift component, no layer: own Quad Views on; " + Chain(withoutHeadPose));
            // Our layers in the chain, with Quad Views off: the pilot's own Quad Views is turned off as before (it would load above them).
            var panel = Build(issue with { HeadsetPanel = true });
            Require(Chain(panel) == "XR_APILAYER_XRFrameBridge_diagnostic" && panel.LaunchEnvironment[OwnQv] == "1", "headset panel (OFXR): " + Chain(panel));
            var fg = Build(issue with { FrameGen = FrameGeneration.Nvidia });
            Require(Chain(fg) == "XR_APILAYER_XRFrameBridge_diagnostic" && fg.LaunchEnvironment[OwnQv] == "1", "frame generation (OFXR): " + Chain(fg));
            // The page promises normal stereo there, so DCS's own quad view option goes off too: on the Pimax route the runtime
            // would otherwise still give DCS Pimax's quad views. Owned, so Back to stock DCS puts true back.
            LuaValueChange? QuadOption(ApplyPlan p) => p.Files.Where(f => f.Path == options).SelectMany(f => f.LuaChanges ?? []).FirstOrDefault(c => c.Path == "VR.openxr_quadView");
            foreach (var (name, built) in new[] { ("frame generation", fg), ("headset panel", panel), ("head pose", withHeadPose) })
                Require(QuadOption(built) is { } change && change.InstalledRaw == "false" && change.PreviousRaw == "true", $"{name}: openxr_quadView {QuadOption(built)?.InstalledRaw ?? "(unchanged)"}");
            Require(QuadOption(withoutHeadPose) is null, "no layer of ours: DCS's quad view option is left as it is");
            // VectorXR's head rotation kept: VectorXR is loaded explicitly, so the chain is not empty.
            Make("own-qv/vxr/layer.dll", "fixture layer");
            var vxrManifest = Make("own-qv/vxr/vectorxr.json", "{\"file_format_version\":\"1.0.0\",\"api_layer\":{\"name\":\"" + VectorXr.LayerName + "\",\"library_path\":\".\\\\layer.dll\",\"api_version\":\"1.1\",\"implementation_version\":\"1\",\"description\":\"fixture\",\"disable_environment\":\"" + VectorXr.DisableVariable + "\"}}");
            var withVxr = new DeploymentPlanner(new(null, null, null, EngineDirectory: engine)).Build(issue with { KeepVectorXrHeadRotation = true },
                inventory with { Layers = [new("HKLM", vxrManifest, true, VectorXr.LayerName, Path.Combine(Path.GetDirectoryName(vxrManifest)!, "layer.dll"), true)] }, Path.Combine(root, "own-qv/managed-vxr"));
            Require(Chain(withVxr) == VectorXr.LayerName && withVxr.LaunchEnvironment[OwnQv] == "1", "VectorXR kept: " + Chain(withVxr));

            // VectorXR's own Quadviews, on for DCS in its app (GitHub #82): DCS's option on, and the pilot's own install off, so one provider runs.
            var vxrDll = Path.Combine(Path.GetDirectoryName(vxrManifest)!, "layer.dll");
            var ownQvDll = Make("own-qv/installed/XR_APILAYER_MBUCCHIA_quad_views_foveated.dll", "the pilot's own build");
            var ownQvManifest = Make("own-qv/installed/openxr-api-layer.json", File.ReadAllText(vxrManifest).Replace(VectorXr.LayerName, DeploymentPlanner.QuadViewsLayerName).Replace("layer.dll", "XR_APILAYER_MBUCCHIA_quad_views_foveated.dll"));
            var bothInventory = inventory with { Layers = [new("HKLM", ownQvManifest, true, DeploymentPlanner.QuadViewsLayerName, ownQvDll, true), new("HKLM", vxrManifest, true, VectorXr.LayerName, vxrDll, true)] };
            var vxrProfile = issue with { KeepVectorXrHeadRotation = true };
            var noConfig = VectorXr.ConfigPathProvider;
            static string VxrSettings(bool quad) => "{\"version\":3,\"applications\":[{\"id\":\"dcs\",\"match\":{\"exe\":\"DCS.exe\"}}],\"modules\":{\"pivotxr\":{\"enabled\":true},\"quadviews\":{\"enabled\":" + (quad ? "true" : "false") + "}}}";
            try
            {
                foreach (var quad in new[] { true, false })
                {
                    var config = Make($"own-qv/vxr/settings-{quad}.json", VxrSettings(quad)); VectorXr.ConfigPathProvider = () => config;
                    Require(VectorXr.RunsQuadViews(vxrProfile, bothInventory) == quad, "VectorXR Quadviews " + quad);
                    var built = new DeploymentPlanner(new(null, null, null, EngineDirectory: engine)).Build(vxrProfile, bothInventory, Path.Combine(root, "own-qv/managed-vxrquad" + quad));
                    Require(Chain(built).Contains(VectorXr.LayerName) && Chain(built).Contains(DeploymentPlanner.QuadViewsLayerName) == !quad, $"one provider with VectorXR Quadviews {quad}: " + Chain(built));
                    Require(built.LaunchEnvironment.GetValueOrDefault(OwnQv) == "1", "the registered own Quad Views off");
                    Require(!built.Files.SelectMany(f => f.LuaChanges ?? []).Any(c => c.Path == "VR.openxr_quadView" && c.InstalledRaw == "false"), "DCS's option is never turned off under a provider");
                    var checks = VectorXr.Checks(vxrProfile, bothInventory).ToArray();
                    Require(checks.Any(c => c.Id == "vectorxr-quad" && c.State == CheckState.Pass) == quad && !checks.Any(c => c.Id == "vectorxr-modules"), "Checks says who does quad views");
                }
                var on = Make("own-qv/vxr/settings-on.json", VxrSettings(true)); VectorXr.ConfigPathProvider = () => on;
                // Ultraleap registered in Windows would load above VectorXR's Quadviews, as it did above Quad Views (GitHub #20): it goes
                // directly below VectorXR, and stays above OFXR (#35).
                const string Hands = "XR_APILAYER_ULTRALEAP_hand_tracking";
                var handsDll = Make("own-qv/ultraleap/layer.dll", "fixture");
                var handsManifest = Make("own-qv/ultraleap/hands.json", File.ReadAllText(vxrManifest).Replace(VectorXr.LayerName, Hands).Replace(VectorXr.DisableVariable, "DISABLE_" + Hands));
                var handsInventory = bothInventory with { Layers = [.. bothInventory.Layers, new("HKLM", handsManifest, true, Hands, handsDll, true)] };
                ApplyPlan WithHands(VrProfile p, string name) => planner.Build(p, handsInventory, Path.Combine(root, "own-qv/managed-vxrhands-" + name));
                var hands = WithHands(vxrProfile, "plain");
                Require(Chain(hands) == VectorXr.LayerName + ";" + Hands && hands.LaunchEnvironment.GetValueOrDefault("DISABLE_" + Hands) == "1", "below VectorXR: " + Chain(hands));
                Require(hands.Files.Any(f => f.Path.EndsWith("hand-tracking.json")), "its manifest");
                var handsFg = WithHands(vxrProfile with { FrameGen = FrameGeneration.Nvidia }, "fg");
                Require(Chain(handsFg) == VectorXr.LayerName + ";" + Hands + ";XR_APILAYER_XRFrameBridge_diagnostic" && handsFg.LaunchEnvironment.GetValueOrDefault("DISABLE_" + Hands) == "1", "frame generation: above OFXR: " + Chain(handsFg));
                Require(DeploymentPlanner.RegisteredLayersLoaded(vxrProfile, handsInventory).Contains(Hands), "turning it on or off in Windows applies the profile again");
                Require(OtherLayers.AddOns(vxrProfile, handsInventory).Single(l => l.Name == Hands).Note.StartsWith("Loaded below Quad Views"), "VR add-ons page");
                // VectorXR for its head rotation only: Ultraleap loads as before.
                var offConfig = Make("own-qv/vxr/settings-hands-off.json", VxrSettings(false)); VectorXr.ConfigPathProvider = () => offConfig;
                var noOwn = handsInventory with { Layers = [.. handsInventory.Layers.Where(l => l.Name != DeploymentPlanner.QuadViewsLayerName)] };
                var rotation = planner.Build(vxrProfile, noOwn, Path.Combine(root, "own-qv/managed-vxrhands-rotation"));
                Require(Chain(rotation) == VectorXr.LayerName && !rotation.LaunchEnvironment.ContainsKey("DISABLE_" + Hands), "head rotation only: " + Chain(rotation));
                VectorXr.ConfigPathProvider = () => on;
                var offOptions = Make("own-qv/vxr/sg/DCS/Config/options.lua", "options = {\n\t[\"VR\"] = {\n\t\t[\"enable\"] = true,\n\t\t[\"openxr_quadView\"] = false,\n\t},\n\t[\"graphics\"] = {\n\t\t[\"maxFPS\"] = 90,\n\t\t[\"sync\"] = true,\n\t},\n}\n");
                var turnedOn = new DeploymentPlanner(new(null, null, null, EngineDirectory: engine)).Build(vxrProfile, bothInventory with { OptionsPath = offOptions }, Path.Combine(root, "own-qv/managed-vxrquad-option"));
                Require(turnedOn.Files.SelectMany(f => f.LuaChanges ?? []).Any(c => c.Path == "VR.openxr_quadView" && c.InstalledRaw == "true"), "an option left off by 0.7.6 or 0.7.7 is turned on");
                // Where it would stack, or DLSS needs stereo: as before, with the warning.
                foreach (var other in new[] { vxrProfile with { QuadViews = QuadProvider.QuadViewsFoveated }, vxrProfile with { FoveatedDlss = true } })
                    Require(!VectorXr.RunsQuadViews(other, bothInventory) && VectorXr.Checks(other, bothInventory).Any(c => c.Id == "vectorxr-modules" && c.Detail.Contains("Quadviews")), "stacking is still warned about");
                Require(!VectorXr.RunsQuadViews(issue, bothInventory) && !VectorXr.RunsQuadViews(vxrProfile with { Desktop = true }, bothInventory), "VectorXR not kept, Optimizations only");
                Require(VectorXr.Checks(vxrProfile with { FrameGen = FrameGeneration.Nvidia }, bothInventory).Any(c => c.Id == "vectorxr-quad" && c.State == CheckState.Manual), "with frame generation a note");
            }
            finally { VectorXr.ConfigPathProvider = noConfig; }
            // A Quad Views provider picked in the profile runs alone: bundled (it sets the variable itself) and Pimax's own, also
            // with none of our layers.
            var pimaxNative = Build(issue with { QuadViews = QuadProvider.PimaxNative });
            Require(Chain(pimaxNative) == "" && pimaxNative.LaunchEnvironment[OwnQv] == "1", "Pimax's own Quad Views: " + Chain(pimaxNative));
            Require(DeploymentPlanner.OwnQuadViewsOff(issue with { QuadViews = QuadProvider.QuadViewsFoveated }, []) && DeploymentPlanner.OwnQuadViewsOff(issue, ["XR_APILAYER_CHEEKY_foveated_dlss"]),
                "bundled Quad Views; stereo Cheeky's layer");
            // Optimizations only keeps it as before.
            Require(!DeploymentPlanner.OwnQuadViewsOff(issue with { Desktop = true, QuadViews = QuadProvider.PimaxNative }, ["XR_APILAYER_DCSVR_pupil_shift"]), "Optimizations only");
            // The page's flag (no plan built) is the planner's own rule: it agrees with every Build above, chain and variable.
            var vxrInventory = inventory with { Layers = [new("HKLM", vxrManifest, true, VectorXr.LayerName, Path.Combine(Path.GetDirectoryName(vxrManifest)!, "layer.dll"), true)] };
            foreach (var (name, built, profile, inv, present) in new[] {
                ("#65", plan, issue, inventory, true), ("head pose", withHeadPose, audio, inventory, true), ("head pose, no component", withoutHeadPose, audio, inventory, false),
                ("panel", panel, issue with { HeadsetPanel = true }, inventory, true), ("frame generation", fg, issue with { FrameGen = FrameGeneration.Nvidia }, inventory, true),
                ("VectorXR", withVxr, issue with { KeepVectorXrHeadRotation = true }, vxrInventory, false), ("Pimax native", pimaxNative, issue with { QuadViews = QuadProvider.PimaxNative }, inventory, true) })
            {
                var flag = DeploymentPlanner.OwnQuadViewsOff(profile, inv, present);
                Require(flag == built.LaunchEnvironment.ContainsKey(OwnQv) && DeploymentPlanner.LoadsOwnLayers(profile.ForLaunch(), inv, present) == (Chain(built) != ""),
                    $"{name}: page flag {flag}, chain '{Chain(built)}'");
            }
            // What the page gets (ControlService.OwnQuadViews): the flag, and whether Windows has a Quad Views registered and on.
            var service = new ControlService(Path.Combine(root, "own-qv/distribution"), Path.Combine(root, "own-qv/state"));
            var qvDll = Make("own-qv/registered-qv/XR_APILAYER_MBUCCHIA_quad_views_foveated.dll", "fixture");
            LayerFact Qv(bool enabled) => new("HKLM", Path.Combine(Path.GetDirectoryName(qvDll)!, "openxr-api-layer.json"), enabled, DeploymentPlanner.QuadViewsLayerName, qvDll, true);
            Require(service.OwnQuadViews(issue, inventory with { Layers = [Qv(true)] }) == (false, true) && service.OwnQuadViews(issue, inventory) == (false, false)
                && service.OwnQuadViews(issue, inventory with { Layers = [Qv(false)] }) == (false, false) && service.OwnQuadViews(issue with { FrameGen = FrameGeneration.Nvidia }, inventory with { Layers = [Qv(true)] }) == (true, true),
                "registered and on; none; turned off in Windows; frame generation turns it off");
        });
        Test("GitHub #65: with Quad Views off, the pilot's own registered Quad Views is loaded in its place in our chain when a layer of ours loads (its own folder and settings); engine-only Visual realism adds no layer", () =>
        {
            const string OwnQv = "DISABLE_XR_APILAYER_MBUCCHIA_quad_views_foveated";
            var exe = Make("own-qv-chain/bin/DCS.exe", "fixture");
            var options = Make("own-qv-chain/sg/DCS/Config/options.lua", "options = {\n\t[\"VR\"] = {\n\t\t[\"enable\"] = true,\n\t\t[\"openxr_quadView\"] = true,\n\t},\n\t[\"graphics\"] = {\n\t\t[\"maxFPS\"] = 90,\n\t\t[\"sync\"] = true,\n\t},\n}\n");
            var runtime = Make("own-qv-chain/runtime.json", "{\"runtime\":{\"library_path\":\"runtime.dll\"}}"); Make("own-qv-chain/runtime.dll", "fixture");
            var engine = Path.GetDirectoryName(Make("own-qv-chain/components/dcsqvcull/DcsQvCull.dll", "loader"))!;
            Make("own-qv-chain/components/dcsqvcull/DcsQvCullPayload.dll", "payload"); Make("own-qv-chain/components/dcsqvcull/DcsQvCull.lua", "-- hook");
            var ofxrDll = Make("own-qv-chain/components/ofxr/XR_APILAYER_XRFrameBridge_diagnostic.dll", "fixture ofxr");
            var pupilDll = Make("own-qv-chain/components/pupilshift/XR_APILAYER_DCSVR_pupil_shift.dll", "fixture pupil shift");
            // The pilot's own install as mbucchia's installer leaves it: DLL, manifest (implicit, with its disable_environment) and
            // the pilot's own settings.cfg, all in one folder outside the app.
            var qvDll = Make("own-qv-chain/Program Files/OpenXR-Quad-Views-Foveated/XR_APILAYER_MBUCCHIA_quad_views_foveated.dll", "the pilot's own build");
            var qvFolder = Path.GetDirectoryName(qvDll)!;
            string QvManifest(bool canDisable) => "{\"file_format_version\":\"1.0.0\",\"api_layer\":{\"name\":\"XR_APILAYER_MBUCCHIA_quad_views_foveated\",\"library_path\":\".\\\\XR_APILAYER_MBUCCHIA_quad_views_foveated.dll\",\"api_version\":\"1.0\",\"implementation_version\":\"1\",\"description\":\"fixture\""
                + (canDisable ? ",\"disable_environment\":\"DISABLE_XR_APILAYER_MBUCCHIA_quad_views_foveated\"" : "") + "}}";
            var qvManifest = Make("own-qv-chain/Program Files/OpenXR-Quad-Views-Foveated/openxr-api-layer.json", QvManifest(true));
            var settings = Make("own-qv-chain/Program Files/OpenXR-Quad-Views-Foveated/settings.cfg", "turbo_mode=0\nperipheral_multiplier=0.4\n");
            var settingsBefore = File.ReadAllText(settings);
            LayerFact Registered(string manifest, bool enabled = true) => new("HKLM", manifest, enabled, DeploymentPlanner.QuadViewsLayerName, qvDll, true);
            var inventory = new InventorySnapshot { DcsExecutable = exe, OptionsPath = options, PimaxRuntime = runtime, Layers = [Registered(qvManifest)] };
            var planner = new DeploymentPlanner(new(null, null, null, OfxrLayerDll: ofxrDll, EngineDirectory: engine, PupilShiftDll: pupilDll));
            var n = 0;
            ApplyPlan Build(VrProfile p, InventorySnapshot? inv = null) => planner.Build(p, inv ?? inventory, Path.Combine(root, "own-qv-chain/managed" + n++));
            static string Chain(ApplyPlan plan) => plan.LaunchEnvironment.GetValueOrDefault("XR_ENABLE_API_LAYERS") ?? "(unset)";
            LuaValueChange? QuadOption(ApplyPlan p) => p.Files.Where(f => f.Path == options).SelectMany(f => f.LuaChanges ?? []).FirstOrDefault(c => c.Path == "VR.openxr_quadView");
            var pilot = ProfileValidation.ResolveFeatures(new VrProfile { Runtime = RuntimeKind.Pimax, QuadViews = QuadProvider.None, FrameGen = FrameGeneration.Off,
                NeuralRendering = false, FoveatedDlss = false, PupilShift = false, DepthBoost = false, EngineOptimizations = false });

            // Engine-only Visual realism (the color modes, G vision without the gaze): no layer of ours, nothing turned off.
            var color = pilot with { ColorMode = ColorMode.Enhanced, GVision = true, GVisionUseGaze = false };
            Require(color.UsesVisualRealism && !color.UsesPerceptionLayer, "engine-only fixture");
            var colorPlan = Build(color);
            Require(Chain(colorPlan) == "" && !colorPlan.LaunchEnvironment.ContainsKey(OwnQv) && QuadOption(colorPlan) is null, "color modes and G vision: " + Chain(colorPlan));
            Require(colorPlan.Files.Any(f => f.Path.EndsWith("DcsQvCull.ini", StringComparison.OrdinalIgnoreCase)), "the engine module runs them");

            // G vision following the eyes on the Pimax route publishes the gaze from the pupil shift layer: the pilot's own Quad
            // Views goes right below it, from its own folder, and the registered copy is off so it does not load twice.
            var gaze = pilot with { GVision = true, GVisionUseGaze = true };
            Require(gaze.UsesGazePublish, "gaze fixture");
            var gazePlan = Build(gaze);
            Require(Chain(gazePlan) == "XR_APILAYER_DCSVR_pupil_shift;XR_APILAYER_MBUCCHIA_quad_views_foveated", "G vision with the gaze: " + Chain(gazePlan));
            Require(gazePlan.LaunchEnvironment[OwnQv] == "1", "the registered copy is off for this DCS (the same DLL runs in the chain)");
            var written = gazePlan.Files.Single(f => f.Path.EndsWith("quad-views.json", StringComparison.OrdinalIgnoreCase));
            using (var doc = System.Text.Json.JsonDocument.Parse(written.Content))
            {
                var layer = doc.RootElement.GetProperty("api_layer");
                Require(string.Equals(layer.GetProperty("library_path").GetString(), Path.GetFullPath(qvDll), StringComparison.OrdinalIgnoreCase) && !layer.TryGetProperty("disable_environment", out _),
                    "explicit manifest pointing at the pilot's own DLL: " + Encoding.UTF8.GetString(written.Content));
            }
            // Nothing of the pilot's install is copied or written: it reads its own settings.cfg.
            Require(gazePlan.Files.All(f => !f.Path.StartsWith(qvFolder, StringComparison.OrdinalIgnoreCase) && !f.Path.EndsWith("settings.cfg", StringComparison.OrdinalIgnoreCase))
                && !gazePlan.LaunchEnvironment.ContainsKey("DCSVR_QUAD_SETTINGS") && File.ReadAllText(settings) == settingsBefore, "the pilot's settings untouched");
            Require(QuadOption(gazePlan) is null, "DCS's quad view option is left as the pilot has it");
            var launchJson = Encoding.UTF8.GetString(gazePlan.Files.Single(f => f.Path.EndsWith("launch.json", StringComparison.OrdinalIgnoreCase)).Content);
            Require(launchJson.Contains("openxr-api-layer.json") && launchJson.Contains("XR_APILAYER_MBUCCHIA_quad_views_foveated.dll"), "its manifest and DLL are launch dependencies");
            Require(JsonData.Deserialize<VrProfile>(Encoding.UTF8.GetString(gazePlan.Files.Single(f => f.Path.EndsWith("profile.json", StringComparison.OrdinalIgnoreCase)).Content)).QuadViews == QuadProvider.None,
                "the saved profile keeps Quad Views off");

            // Frame generation: where the bundled Quad Views would be, above OFXR.
            var fg = Build(pilot with { FrameGen = FrameGeneration.Nvidia });
            Require(Chain(fg) == "XR_APILAYER_MBUCCHIA_quad_views_foveated;XR_APILAYER_XRFrameBridge_diagnostic" && QuadOption(fg) is null, "frame generation: " + Chain(fg));
            // Eye-focus blur and frame generation together.
            var dof = Build(pilot with { GazeDof = true, FrameGen = FrameGeneration.Nvidia });
            Require(Chain(dof) == "XR_APILAYER_DCSVR_pupil_shift;XR_APILAYER_MBUCCHIA_quad_views_foveated;XR_APILAYER_XRFrameBridge_diagnostic", "eye-focus blur with frame generation: " + Chain(dof));

            // Ultraleap and the eye-tracker bridge go below it, as below the bundled Quad Views.
            var handsDll = Make("own-qv-chain/ultraleap/UltraleapHandTracking.dll", "fixture");
            var handsManifest = Make("own-qv-chain/ultraleap/UltraleapHandTracking.json", "{\"file_format_version\":\"1.0.0\",\"api_layer\":{\"name\":\"XR_APILAYER_ULTRALEAP_hand_tracking\",\"library_path\":\"UltraleapHandTracking.dll\",\"api_version\":\"1.0\",\"implementation_version\":\"1\",\"description\":\"fixture\",\"disable_environment\":\"DISABLE_XR_APILAYER_ULTRALEAP_hand_tracking\"}}");
            var bridgeDll = Make("own-qv-chain/eyetrackers/XR_APILAYER_mbucchia_eye_trackers.dll", "fixture");
            var bridgeManifest = Make("own-qv-chain/eyetrackers/XR_APILAYER_mbucchia_eye_trackers.json", "{\"file_format_version\":\"1.0.0\",\"api_layer\":{\"name\":\"XR_APILAYER_MBUCCHIA_eye_trackers\",\"library_path\":\"XR_APILAYER_mbucchia_eye_trackers.dll\",\"api_version\":\"1.0\",\"implementation_version\":\"1\",\"description\":\"fixture\",\"disable_environment\":\"DISABLE_XR_APILAYER_MBUCCHIA_eye_trackers\"}}");
            var crowded = inventory with { Layers = [Registered(qvManifest), new("HKLM", handsManifest, true, HandTrackingLayer.LayerName, handsDll, true), new("HKLM", bridgeManifest, true, "XR_APILAYER_MBUCCHIA_eye_trackers", bridgeDll, true)] };
            var crowdedPlan = Build(gaze with { FrameGen = FrameGeneration.Nvidia }, crowded);
            Require(Chain(crowdedPlan) == "XR_APILAYER_DCSVR_pupil_shift;XR_APILAYER_MBUCCHIA_quad_views_foveated;XR_APILAYER_ULTRALEAP_hand_tracking;XR_APILAYER_XRFrameBridge_diagnostic;XR_APILAYER_MBUCCHIA_eye_trackers",
                "Ultraleap and the bridge below it: " + Chain(crowdedPlan));
            Require(crowdedPlan.LaunchEnvironment["DISABLE_XR_APILAYER_ULTRALEAP_hand_tracking"] == "1" && crowdedPlan.LaunchEnvironment["DISABLE_XR_APILAYER_MBUCCHIA_eye_trackers"] == "1", "their registered copies off");
            var loaded = DeploymentPlanner.RegisteredLayersLoaded(gaze with { FrameGen = FrameGeneration.Nvidia }, crowded);
            Require(loaded.Contains(HandTrackingLayer.LayerName) && loaded.Contains("XR_APILAYER_MBUCCHIA_eye_trackers") && DeploymentPlanner.RegisteredLayersLoaded(color, crowded).Count == 0,
                "the cheap check decides as Build: " + string.Join(",", loaded));
            // The VR add-ons page and Checks say what Build does: Ultraleap moves below the pilot's own Quad Views only when a
            // layer of ours loads, and OpenXR Toolkit does not work with any Quad Views DCS gets.
            var crowdedService = new ControlService(Path.Combine(root, "own-qv-chain/pages-distribution"), Path.Combine(root, "own-qv-chain/pages-state"));
            var toolkit = new LayerFact("HKLM", Make("own-qv-chain/toolkit/toolkit.json", "{\"file_format_version\":\"1.0.0\",\"api_layer\":{\"name\":\"XR_APILAYER_MBUCCHIA_toolkit\",\"library_path\":\"toolkit.dll\",\"api_version\":\"1.0\",\"implementation_version\":\"1\",\"description\":\"fixture\",\"disable_environment\":\"DISABLE_XR_APILAYER_MBUCCHIA_toolkit\"}}"), true, OtherLayers.ToolkitLayer, null, true);
            var withToolkit = crowded with { Layers = [.. crowded.Layers, toolkit] };
            string Note(VrProfile p, InventorySnapshot inv, string layer) => OtherLayers.AddOns(p, inv).Single(l => l.Name == layer).Note;
            ReadinessCheck[] PageChecks(VrProfile p, InventorySnapshot inv) => [.. Readiness.Check(p, inv, crowdedService).Checks];
            foreach (var (name, p, moved, quads) in new[] { ("frame generation", pilot with { FrameGen = FrameGeneration.Nvidia }, true, true), ("none of our layers", color, false, true),
                ("Foveated SR turns it off", pilot with { FoveatedDlss = true }, false, false), ("Optimizations only", pilot with { FrameGen = FrameGeneration.Nvidia, Desktop = true }, false, false) })
            {
                Require(Note(p, withToolkit, HandTrackingLayer.LayerName) == (moved ? "Loaded below Quad Views, so DCS keeps its quad views." : "Loads as in other games."), $"{name}: Ultraleap: {Note(p, withToolkit, HandTrackingLayer.LayerName)}");
                Require(Note(p, withToolkit, OtherLayers.ToolkitLayer).StartsWith(quads ? "Does not work with Quad Views." : "Can clash with these add-ons.", StringComparison.Ordinal), $"{name}: OpenXR Toolkit: {Note(p, withToolkit, OtherLayers.ToolkitLayer)}");
                var said = PageChecks(p, withToolkit);
                const string Bridge = "XR_APILAYER_MBUCCHIA_eye_trackers";
                Require(Note(p, withToolkit, Bridge) == (moved ? "Loaded where eye tracking needs it." : "Loads as in other games."), $"{name}: eye-tracker bridge: {Note(p, withToolkit, Bridge)}");
                Require(!said.Any(c => c.Id == "implicit-layers" && c.Detail.Contains(Bridge)), $"{name}: Checks does not call the bridge unknown");
                Require(said.Any(c => c.Id == "hand-tracking") == moved, $"{name}: Checks, Ultraleap");
                Require(p.Desktop ? !said.Any(c => c.Id == "layer-openxr-toolkit") : said.Single(c => c.Id == "layer-openxr-toolkit").Detail.Contains("does not work with Quad Views") == quads, $"{name}: Checks, OpenXR Toolkit");
            }
            Require(Note(color, withToolkit with { Layers = [toolkit] }, OtherLayers.ToolkitLayer).StartsWith("Can clash", StringComparison.Ordinal), "no Quad Views at all: as before");

            // Stereo DLSS 5 / Foveated Super Resolution (Cheeky) needs stereo: the old rule, the pilot's own Quad Views is off.
            var stereo = pilot with { FoveatedDlss = true };
            Require(DeploymentPlanner.OwnQuadViewsInChain(stereo, inventory, true) is null && DeploymentPlanner.OwnQuadViewsOff(stereo, inventory, true), "Cheeky in stereo");
            // A registration that cannot be turned off for one process, one turned off in Windows, or none: as before.
            var stuck = Make("own-qv-chain/stuck/openxr-api-layer.json", QvManifest(false));
            foreach (var (name, inv) in new[] { ("no disable_environment", inventory with { Layers = [Registered(stuck)] }), ("off in Windows", inventory with { Layers = [Registered(qvManifest, false)] }), ("none", inventory with { Layers = [] }) })
            {
                var built = Build(pilot with { FrameGen = FrameGeneration.Nvidia }, inv);
                Require(Chain(built) == "XR_APILAYER_XRFrameBridge_diagnostic" && built.LaunchEnvironment[OwnQv] == "1" && QuadOption(built)?.InstalledRaw == "false", $"{name}: " + Chain(built));
            }
            // A Quad Views picked in the profile and Optimizations only are unchanged.
            Require(DeploymentPlanner.OwnQuadViewsInChain(pilot with { QuadViews = QuadProvider.PimaxNative, FrameGen = FrameGeneration.Nvidia }, inventory, true) is null
                && DeploymentPlanner.OwnQuadViewsInChain(pilot with { Desktop = true, FrameGen = FrameGeneration.Nvidia }, inventory, true) is null, "provider picked; Optimizations only");

            // The page's flag (no plan built) agrees with every Build: off only where the variable turns the pilot's own Quad Views
            // off without a copy in the chain; the chain is empty exactly when LoadsOwnLayers says so.
            foreach (var (name, built, profile, inv) in new[] { ("color", colorPlan, color, inventory), ("gaze", gazePlan, gaze, inventory), ("frame generation", fg, pilot with { FrameGen = FrameGeneration.Nvidia }, inventory),
                ("crowded", crowdedPlan, gaze with { FrameGen = FrameGeneration.Nvidia }, crowded) })
            {
                var layers = Chain(built).Split(';', StringSplitOptions.RemoveEmptyEntries);
                var flag = DeploymentPlanner.OwnQuadViewsOff(profile, inv, true);
                Require(flag == DeploymentPlanner.OwnQuadViewsOff(profile, layers) && !flag && DeploymentPlanner.LoadsOwnLayers(profile.ForLaunch(), inv, true) == (layers.Length > 0)
                    && (DeploymentPlanner.OwnQuadViewsInChain(profile, inv, true) is not null) == layers.Contains(DeploymentPlanner.QuadViewsLayerName), $"{name}: page flag {flag}, chain '{Chain(built)}'");
                // Review 2026-12-13: the cheap check names the pilot's own Quad Views exactly when Build moves it into the chain.
                Require(DeploymentPlanner.RegisteredLayersLoaded(profile.ForLaunch(), inv, true).Contains(DeploymentPlanner.QuadViewsLayerName) == layers.Contains(DeploymentPlanner.QuadViewsLayerName)
                    && DeploymentPlanner.RegisteredLayerTitle(DeploymentPlanner.QuadViewsLayerName) == "your own Quad Views (Quad-Views-Foveated)", $"{name}: registered layers");
            }
            var service = new ControlService(Path.Combine(root, "own-qv-chain/distribution"), Path.Combine(root, "own-qv-chain/state"));
            Require(service.OwnQuadViews(pilot with { FrameGen = FrameGeneration.Nvidia }, inventory) == (false, true), "the page: your own Quad Views stays on");
        });
        Test("The pilot's own Quad Views with its Turbo mode on is turned off with frame generation, and Checks says how to keep it", () =>
        {
            // settings.cfg as upstream ships it (the lines that matter): Turbo on, off on Varjo and SteamVR.
            const string shipped = "# Common settings\nturbo_mode=1\n\n[Oculus]\nperipheral_multiplier=0.4\n\n[Varjo]\nturbo_mode=0\n\n[SteamVR]\n# Turbo Mode causes unexplained errors with SteamVR.\nturbo_mode=0\n";
            foreach (var (text, runtime, expected) in new[] {
                (shipped, "Pimax OpenXR", true), (shipped, "VirtualDesktopXR", true), (shipped, "SteamVR/OpenXR", false),
                ("", "Pimax OpenXR", true), ("turbo_mode=0\r\n", "Pimax OpenXR", false), ("#turbo_mode=0\n", "Pimax OpenXR", true), ("turbo_mode=off\n", "Pimax OpenXR", true),
                ("[exe:DCS]\nturbo_mode=0\n", "Pimax OpenXR", false), ("[exe:Other]\nturbo_mode=0\n", "Pimax OpenXR", true), ("[app:DCS]\nturbo_mode= 0\n", "Pimax OpenXR", false),
                ("[app:DCS World]\nturbo_mode=0\n", "Pimax OpenXR", true), // DCS calls itself "DCS": the layer skips this section
                ("turbo_mode=0\n[Varjo]\nturbo_mode=1\n", "Pimax OpenXR", false),
                // A headset's name: not known here, so it can only turn Turbo on.
                ("[Pimax Crystal]\nturbo_mode=0\n", "Pimax OpenXR", true), ("turbo_mode=0\n[Pimax Crystal]\nturbo_mode=1\n", "Pimax OpenXR", true) })
                Require(OwnQuadTurbo.Apply(text, runtime, true) == expected, runtime + ": " + text);

            var exe = Make("own-qv-turbo/bin/DCS.exe", "fixture");
            var options = Make("own-qv-turbo/sg/DCS/Config/options.lua", "options = {\n\t[\"VR\"] = {\n\t\t[\"enable\"] = true,\n\t\t[\"openxr_quadView\"] = true,\n\t},\n\t[\"graphics\"] = {\n\t\t[\"maxFPS\"] = 90,\n\t\t[\"sync\"] = true,\n\t},\n}\n");
            var runtimeJson = Make("own-qv-turbo/runtime.json", "{\"runtime\":{\"library_path\":\"runtime.dll\"}}"); Make("own-qv-turbo/runtime.dll", "fixture");
            var ofxrDll = Make("own-qv-turbo/components/ofxr/XR_APILAYER_XRFrameBridge_diagnostic.dll", "fixture ofxr");
            var pupilDll = Make("own-qv-turbo/components/pupilshift/XR_APILAYER_DCSVR_pupil_shift.dll", "fixture pupil shift");
            var qvDll = Make("own-qv-turbo/qv/XR_APILAYER_MBUCCHIA_quad_views_foveated.dll", "the pilot's own build");
            var qvManifest = Make("own-qv-turbo/qv/openxr-api-layer.json", "{\"file_format_version\":\"1.0.0\",\"api_layer\":{\"name\":\"XR_APILAYER_MBUCCHIA_quad_views_foveated\",\"library_path\":\".\\\\XR_APILAYER_MBUCCHIA_quad_views_foveated.dll\",\"api_version\":\"1.0\",\"implementation_version\":\"1\",\"description\":\"fixture\",\"disable_environment\":\"DISABLE_XR_APILAYER_MBUCCHIA_quad_views_foveated\"}}");
            Make("own-qv-turbo/qv/settings.cfg", shipped);
            var inventory = new InventorySnapshot { DcsExecutable = exe, OptionsPath = options, PimaxRuntime = runtimeJson, SteamVrRuntime = runtimeJson,
                Layers = [new("HKLM", qvManifest, true, DeploymentPlanner.QuadViewsLayerName, qvDll, true)] };
            var planner = new DeploymentPlanner(new(null, null, null, OfxrLayerDll: ofxrDll, PupilShiftDll: pupilDll));
            var n = 0;
            ApplyPlan Build(VrProfile p) => planner.Build(p, inventory, Path.Combine(root, "own-qv-turbo/managed" + n++));
            static string Chain(ApplyPlan plan) => plan.LaunchEnvironment.GetValueOrDefault("XR_ENABLE_API_LAYERS") ?? "(unset)";
            const string Off = "XR_APILAYER_XRFrameBridge_diagnostic", Kept = "XR_APILAYER_MBUCCHIA_quad_views_foveated;XR_APILAYER_XRFrameBridge_diagnostic";
            var pilot = ProfileValidation.ResolveFeatures(new VrProfile { Runtime = RuntimeKind.Pimax, QuadViews = QuadProvider.None, FrameGen = FrameGeneration.Nvidia,
                NeuralRendering = false, FoveatedDlss = false, PupilShift = false, DepthBoost = false, EngineOptimizations = false });

            // Turbo on: off for this DCS, normal stereo, and said.
            var built = Build(pilot);
            Require(Chain(built) == Off && built.LaunchEnvironment["DISABLE_XR_APILAYER_MBUCCHIA_quad_views_foveated"] == "1"
                && built.Files.Where(f => f.Path == options).SelectMany(f => f.LuaChanges ?? []).Any(c => c.Path == "VR.openxr_quadView" && c.InstalledRaw == "false"), "Turbo with frame generation: " + Chain(built));
            // An install that names another variable, next to a registration with no path at all.
            var otherManifest = Make("own-qv-turbo/other/openxr-api-layer.json", File.ReadAllText(qvManifest).Replace("DISABLE_XR_APILAYER_MBUCCHIA_quad_views_foveated", "DISABLE_MY_QUAD_VIEWS"));
            var other = planner.Build(pilot, inventory with { Layers = [new("HKLM", "", true, null, null, false), new("HKLM", otherManifest, true, DeploymentPlanner.QuadViewsLayerName, qvDll, true)] }, Path.Combine(root, "own-qv-turbo/managed-other"));
            Require(Chain(other) == Off && other.LaunchEnvironment.GetValueOrDefault("DISABLE_MY_QUAD_VIEWS") == "1", "turned off by its own variable");
            Require(DeploymentPlanner.OwnQuadViewsOff(pilot, inventory, true) && !DeploymentPlanner.RegisteredLayersLoaded(pilot.ForLaunch(), inventory, true).Contains(DeploymentPlanner.QuadViewsLayerName), "the page and the cheap check agree");
            Require(OwnQuadTurbo.Check(pilot, inventory) is { State: CheckState.Warning } said && said.Detail.Contains("turbo_mode=0", StringComparison.Ordinal), "Checks says how to keep it");
            Require(OwnQuadTurbo.Check(pilot, inventory with { DcsSettings = new Dictionary<string, string> { ["VR.openxr_quadView"] = "false" } }) is { State: CheckState.Manual }, "only a note when DCS does not ask for quad views");

            // Nothing changes without frame generation, on SteamVR (off there as shipped), with Optimizations only, or without an install.
            var blur = pilot with { PupilShift = true, FrameGen = FrameGeneration.Off };
            Require(Chain(Build(blur)) == "XR_APILAYER_DCSVR_pupil_shift;XR_APILAYER_MBUCCHIA_quad_views_foveated" && OwnQuadTurbo.Check(blur, inventory) is null, "Turbo without frame generation: " + Chain(Build(blur)));
            var steam = pilot with { Runtime = RuntimeKind.SboysSteamVr };
            Require(Chain(Build(steam)) == Kept && OwnQuadTurbo.Check(steam, inventory) is null, "SteamVR");
            Require(OwnQuadTurbo.Check(pilot with { Desktop = true }, inventory) is null && OwnQuadTurbo.Check(pilot, inventory with { Layers = [] }) is null, "Optimizations only; none installed");

            // An alternative provider folder is the pilot's explicit choice: used, and only said.
            var folder = pilot with { QuadViews = QuadProvider.QuadViewsFoveated, QuadViewsLayerDirectory = Path.GetDirectoryName(qvDll) };
            Require(OwnQuadTurbo.Check(folder, inventory) is { State: CheckState.Warning } && OwnQuadTurbo.Check(folder with { QuadViewsLayerDirectory = null }, inventory) is null, "alternative folder; bundled");

            // The pilot turns Turbo off in the file they edit: kept again.
            var none = OwnQuadTurbo.UserSettingsProvider;
            var user = Make("own-qv-turbo/local/Quad-Views-Foveated/settings.cfg", "turbo_mode=0\n");
            OwnQuadTurbo.UserSettingsProvider = () => user;
            try { Require(Chain(Build(pilot)) == Kept && OwnQuadTurbo.Check(pilot, inventory) is null && OwnQuadTurbo.Check(folder, inventory) is null, "turned off in the pilot's settings.cfg"); }
            finally { OwnQuadTurbo.UserSettingsProvider = none; }
        });
        Test("Quad Views off: the page's summary says what the planner does (normal stereo, the pilot's own, Pimax's own) (Node)", () =>
        {
            // The page's rule (quadOffSummary, in a <uses-rules> region, used by featureSummary's Quad Views off case), run with the backend's ownQuadViews facts.
            var app = PageScript();
            var regions = UsesRulesRegions(app);
            Require(regions.Contains("function quadOffSummary(p)", StringComparison.Ordinal) && app.Contains("if (p.quadViews === 'None') return quadOffSummary(p);", StringComparison.Ordinal), "featureSummary's Quad Views off rule");
            var script = "let state, profile; const summary = quadOffSummary;\n" + regions + "\nconst out = [];"
                + " for (const [off, installed, runtime] of [[true,false,'Pimax'],[true,true,'SteamVR'],[false,true,'Pimax'],[false,false,'Pimax'],[false,false,'SteamVR']]) {"
                + " state = {ownQuadViews:{off, installed}}; out.push(summary({quadViews:'None', runtime})); }"
                // Not known yet (before the first scan): the hedged line.
                + " state = {}; out.push(summary({quadViews:'None', runtime:'SteamVR'}));"
                + " state = {ownQuadViews:{off:true, installed:true, turbo:true}}; out.push(summary({quadViews:'None', runtime:'Pimax'}));"
                + " state = {ownQuadViews:{off:true, installed:true, turbo:false, vectorXr:true}}; out.push(summary({quadViews:'None', runtime:'Pimax'})); process.stdout.write(JSON.stringify(out));";
            ProcessStartInfo start = new("node") { UseShellExecute = false, RedirectStandardOutput = true, RedirectStandardError = true, CreateNoWindow = true };
            start.ArgumentList.Add("-e"); start.ArgumentList.Add(script);
            Process node;
            try { node = Process.Start(start)!; }
            catch (System.ComponentModel.Win32Exception) { Skip("node is not on PATH"); return; }
            using (node)
            {
                var output = node.StandardOutput.ReadToEndAsync(); var error = node.StandardError.ReadToEndAsync();
                if (!node.WaitForExit(30000)) { node.Kill(true); throw new Exception("node timed out"); }
                Require(node.ExitCode == 0, "node: " + error.Result);
                var texts = System.Text.Json.JsonDocument.Parse(output.Result).RootElement.EnumerateArray().Select(e => e.GetString()).ToArray();
                // Home shows the switch off next to it, so the line says only what happens instead.
                string[] expected = ["Normal stereo rendering", "Normal stereo rendering", "Your own Quad Views stays on",
                    "Pimax's own Quad Views runs if it is on in Pimax Play", "Normal stereo rendering", "Your own Quad Views, if installed, stays as it is", "Normal stereo: Turbo is on in your own Quad Views (see Checks)", "VectorXR's Quadviews runs"];
                Require(texts.SequenceEqual(expected), string.Join(" / ", texts));
            }
        });
        Test("Profile launches skip the DCS launcher, whose restart loses the profile process", () =>
        {
            var exe = Make("nolauncher/bin/DCS.exe", "fixture"); var options = Make("nolauncher/options.lua", "options = {\n\t[\"miscellaneous\"] = {\n\t\t[\"launcher\"] = true,\n\t},\n\t[\"graphics\"] = {\n\t},\n\t[\"VR\"] = {\n\t},\n}\n");
            var runtime = Make("nolauncher/runtime.json", "{\"runtime\":{\"library_path\":\"runtime.dll\"}}"); Make("nolauncher/runtime.dll", "fixture");
            var plan = new DeploymentPlanner(new(null, null, null)).Build(new VrProfile { QuadViews = QuadProvider.None }, new() { DcsExecutable = exe, OptionsPath = options, PimaxRuntime = runtime }, Path.Combine(root, "nolauncher/managed"));
            var change = plan.Files.Single(f => f.Path == options).LuaChanges!.Single(c => c.Path == "miscellaneous.launcher");
            Require(change.PreviousRaw == "true" && change.InstalledRaw == "false");
            var kept = new DeploymentPlanner(new(null, null, null)).Build(new VrProfile { QuadViews = QuadProvider.None, KeepDcsLauncher = true }, new() { DcsExecutable = exe, OptionsPath = options, PimaxRuntime = runtime }, Path.Combine(root, "nolauncher/managed-kept"));
            Require(kept.Files.Where(f => f.Path == options).SelectMany(f => f.LuaChanges ?? []).All(c => c.Path != "miscellaneous.launcher"));
        });
        Test("Another mod's dxgi.dll is backed up, replaced and reported, and Back to stock DCS brings it back", () =>
        {
            var exe = Make("loaders/bin/DCS.exe", "fixture"); var options = Make("loaders/options.lua", Lua); var other = Make("loaders/bin/dxgi.dll", "other-mod");
            var runtime = Make("loaders/runtime.json", "{\"runtime\":{\"library_path\":\"runtime.dll\"}}"); Make("loaders/runtime.dll", "fixture");
            var cheeky = new ComponentCache(Path.Combine(root, "loaders/cache")).Import(PackageCatalog.Get("cheeky"), Path.Combine(workspace, ".cache/packages", PackageCatalog.Get("cheeky").ArchiveName));
            var p = new VrProfile { QuadViews = QuadProvider.None, FoveatedDlss = true };
            var plan = new DeploymentPlanner(new(null, cheeky, Path.Combine(workspace, "artifacts/native/cheeky/bin/Release/CheekyOpenXRLayer.dll"))).Build(p, new() { DcsExecutable = exe, OptionsPath = options, PimaxRuntime = runtime }, Path.Combine(root, "loaders/managed"));
            var store = new OriginalsStore(Path.Combine(root, "originals/loaders"));
            Require(store.Apply(plan).ReplacedForeign.SequenceEqual([other]) && Hashing.FileSha256(other) == Hashing.FileSha256(Path.Combine(cheeky, "dxgi.dll")));
            Require(store.Status().Files.Single(f => f.Path == other) is { Action: "restore", Foreign: true });
            Require(store.RestoreOriginals().Complete && File.ReadAllText(other) == "other-mod" && File.ReadAllText(options) == Lua);
        });
        Test("Launch in 2D starts DCS with the pilot's own window, frame cap and vertical sync; the next Launch DCS sets the profile's back", () =>
        {
            const string lua = "options = { VR = {enable=false}, graphics = { width=2560, height=1440, fullScreen=true, aspect=1.7777777777778, sync=true, maxFPS=144, Upscaling=\"DLSS\", }, miscellaneous = { launcher=true, }, }";
            var exe = Make("launch-2d-window/bin/DCS.exe", "Never execute this fixture"); var options = Make("launch-2d-window/options.lua", lua);
            var runtime = Make("launch-2d-window/runtime.json", "{\"runtime\":{\"library_path\":\"runtime.dll\"}}"); Make("launch-2d-window/runtime.dll", "Never load this fixture");
            var service = new ControlService(root, Path.Combine(root, "launch-2d-window", "state"));
            var inventory = new InventorySnapshot { DcsExecutable = exe, OptionsPath = options, PimaxRuntime = runtime };
            service.Apply(service.Preview(new VrProfile { SmallDcsWindow = true, DisableDcsVSync = true }, inventory));
            string? Get(string key) => new LuaOptions(File.ReadAllText(options)).Get(key.Split('.'));
            var installed = ControlService.MonitorSettings.ToDictionary(k => k, Get);
            Require(Get("graphics.width") == "1280" && Get("graphics.fullScreen") == "false" && Get("graphics.sync") == "false" && Get("VR.enable") == "true", "the profile's values are installed");
            service.PrepareLaunchApplied(in2D: true);
            var written = service.PrepareMonitorStart();
            Require(written.Count >= 4 && Get("graphics.width") == "2560" && Get("graphics.height") == "1440" && Get("graphics.fullScreen") == "true" && Get("graphics.sync") == "true" && Get("graphics.maxFPS") == "144", string.Join(", ", written) + " / " + File.ReadAllText(options));
            Require(Get("VR.enable") == "true" && Get("miscellaneous.launcher") == "false" && Get("graphics.Upscaling") == "\"DLSS\"", "everything else the profile owns stays, VR.enable included");
            Require(service.Originals.Read().State == "applied" && service.ReadAppliedProfile() is { Profile.SmallDcsWindow: true }, "the profile stays applied");
            Require(service.PrepareMonitorStart().Count == 0, "a second call has nothing to write");
            // The next Launch DCS: the profile's values come back in place, said as the 2D start's doing; then the contract holds.
            var sync = service.SyncApplied(null, inventory);
            Require(sync.Kind == LaunchSyncKind.SettingsRealigned && sync.Message.Contains("Launch in 2D"), sync.Kind + ": " + sync.Message);
            Require(ControlService.MonitorSettings.All(k => Get(k) == installed[k]), File.ReadAllText(options));
            service.PrepareLaunchApplied();
            Require(service.SyncApplied(null, inventory).Kind == LaunchSyncKind.Unchanged, "nothing more to do");
            // A 2D start, then Back to stock DCS: the pilot's own values, VR.enable off again.
            service.PrepareMonitorStart();
            Require(service.RestoreOriginals().Complete && Get("graphics.width") == "2560" && Get("graphics.fullScreen") == "true" && Get("graphics.sync") == "true" && Get("VR.enable") == "false" && Get("miscellaneous.launcher") == "true", File.ReadAllText(options));
        });
        Test("Launch in 2D: the window, frame limit and V-sync the pilot sets in DCS come back at the next Launch in 2D and with Back to stock DCS", () =>
        {
            var (service, inventory, options, get, set) = MonitorChanges("kept", MonitorGraphics);
            void PilotsValues(string when) => Require(get("graphics.width") == "1920" && get("graphics.height") == "1080" && get("graphics.maxFPS") == "100" && get("graphics.sync") == "false" && get("graphics.fullScreen") == "true", when + ": " + File.ReadAllText(options));
            service.PrepareMonitorStart();
            // V-sync off is also what the profile writes: it is the pilot's all the same, the 2D start had put it on.
            set("graphics.width", "1920"); set("graphics.height", "1080"); set("graphics.maxFPS", "100"); set("graphics.sync", "false");
            // A launch refused because DCS still runs changes nothing and forgets nothing.
            var previous = DcsProcess.Provider; DcsProcess.Provider = () => [new(4242, inventory.DcsExecutable!)];
            try { Throws<InvalidOperationException>(() => service.SyncApplied(null, inventory)); } finally { DcsProcess.Provider = previous; }
            PilotsValues("DCS runs");
            Require(service.SyncApplied(null, inventory).Kind == LaunchSyncKind.SettingsRealigned && get("graphics.width") == "1280" && get("graphics.sync") == "false", "the headset flight has the profile's values: " + File.ReadAllText(options));
            Require(service.SyncApplied(null, inventory).Kind == LaunchSyncKind.Unchanged);
            service.PrepareMonitorStart();
            PilotsValues("the next Launch in 2D");
            service.SyncApplied(null, inventory);
            Require(service.RestoreOriginals().Complete, "restored"); PilotsValues("Back to stock DCS");
            Require(get("VR.enable") == "false" && get("miscellaneous.launcher") == "true" && Directory.GetFiles(service.Originals.Directory, "*.flag").Length == 0, "the rest is stock: " + File.ReadAllText(options));
        });
        Test("Launch in 2D: the pilot's changes are also kept when the profile changed before the next launch, and by Back to stock DCS right after the flight", () =>
        {
            var (service, inventory, options, get, set) = MonitorChanges("draft", MonitorGraphics);
            service.PrepareMonitorStart(); set("graphics.width", "1920"); set("graphics.maxFPS", "100");
            Require(service.SyncApplied(service.ReadAppliedProfile()!.Profile with { DepthBoost = false, DisableDcsVSync = false }, inventory).Kind == LaunchSyncKind.Applied && get("graphics.width") == "1280", File.ReadAllText(options));
            service.PrepareMonitorStart();
            Require(get("graphics.width") == "1920" && get("graphics.maxFPS") == "100" && get("graphics.sync") == "true", "the next Launch in 2D: " + File.ReadAllText(options));
            // V-sync is not the profile's any more. Windowed is the profile's value too: chosen in 2D, it is the pilot's.
            set("graphics.fullScreen", "false");
            Require(service.RestoreOriginals().Complete && get("graphics.width") == "1920" && get("graphics.fullScreen") == "false", "Back to stock DCS: " + File.ReadAllText(options));
            // A new profile after that: nothing of the old flight is left to be taken for the pilot's.
            service.SyncApplied(new VrProfile { SmallDcsWindow = true, DisableDcsVSync = true }, inventory); service.SyncApplied(null, inventory);
            Require(service.Originals.RecordedSettings(options)!["graphics.width"] == "1920", "the record");
        });
        Test("Launch in 2D: a change is kept also when the pilot's values were the profile's and nothing had to be set", () =>
        {
            var (service, inventory, options, get, set) = MonitorChanges("same", MonitorGraphics);
            var installed = ControlService.MonitorSettings.ToDictionary(k => k, get);
            service.PrepareMonitorStart(); foreach (var (key, value) in installed) set(key, value!);
            service.SyncApplied(null, inventory);
            Require(service.PrepareMonitorStart().Count == 0, "nothing to set");
            set("graphics.width", "1920"); set("graphics.height", "1080");
            service.SyncApplied(null, inventory); Require(get("graphics.width") == "1280");
            service.PrepareMonitorStart();
            Require(get("graphics.width") == "1920" && get("graphics.height") == "1080", File.ReadAllText(options));
        });
        Test("Turn off Color Grading: off for the flight, the pilot's preset back once DCS has closed (GitHub #117)", () =>
        {
            const string key = ControlService.ColorGradingSetting;
            var (service, inventory, options, get, set) = MonitorChanges("grading", MonitorGraphics + " ColorGradingLUT=3,");
            var flag = Path.Combine(service.Originals.Directory, "flight-only.flag");
            void Closed() { if (File.Exists(flag)) File.SetLastWriteTimeUtc(flag, DateTime.UtcNow - ControlService.FlightOnlyGrace - TimeSpan.FromSeconds(1)); service.ReturnFlightOnlySettings(); }
            var profile = service.ReadAppliedProfile()!.Profile;
            var before = File.ReadAllText(options);
            service.SyncApplied(profile, inventory); Closed();
            Require(get(key) == "3" && !File.Exists(flag), "option off: the preset is never touched");
            profile = profile with { ColorGradingOff = true };
            service.SyncApplied(profile, inventory);
            Require(get(key) == "0", "off for the flight"); service.PrepareLaunchApplied();
            Require(service.ReturnFlightOnlySettings().Count == 0 && get(key) == "0", "not while the launch is still starting DCS");
            Closed();
            Require(get(key) == "3" && get("graphics.width") == "1280", "the preset is back, the rest of the profile stays: " + File.ReadAllText(options));
            Closed(); Require(get(key) == "3", "once");
            var again = service.SyncApplied(profile, inventory);
            Require(again.Kind == LaunchSyncKind.SettingsRealigned && again.Message == "DCS's Color Grading is off for VR flights." && get(key) == "0", again.Kind + ": " + again.Message);
            // Another preset chosen in that flight, then one in a DCS started without DCS Control: both are the pilot's.
            set(key, "5"); Closed(); Require(get(key) == "5", "chosen in the flight");
            set(key, "7"); service.SyncApplied(profile, inventory); Require(get(key) == "0"); Closed(); Require(get(key) == "7", "chosen between two flights");
            // Launch in 2D: nothing there needs it off.
            service.SyncApplied(profile, inventory); service.PrepareMonitorStart(); Require(get(key) == "7", "on the monitor");
            // A change of the draft, the option off, Back to stock DCS.
            service.SyncApplied(profile with { DisableDcsVSync = false }, inventory); Require(get(key) == "0"); Closed(); Require(get(key) == "7", "after another apply");
            service.SyncApplied(profile, inventory); service.SyncApplied(profile with { ColorGradingOff = false }, inventory);
            Require(get(key) == "7" && !File.Exists(flag), "option off again");
            service.SyncApplied(profile, inventory); Require(get(key) == "0" && service.RestoreOriginals().Complete && get(key) == "7" && !File.Exists(flag), "Back to stock DCS");
            // Turned off by the pilot in DCS between two flights: it stays off.
            service.SyncApplied(profile, inventory); Closed(); set(key, "0"); service.SyncApplied(profile, inventory); Closed();
            Require(get(key) == "0", "the pilot's own off");
            // Off already when the profile is applied, a preset picked afterwards: off again at the next launch.
            set(key, "6"); service.SyncApplied(profile, inventory); Require(get(key) == "0", "a preset picked after an apply with none"); Closed(); Require(get(key) == "6", "and back");
            set(key, "0"); service.SyncApplied(profile, inventory); Closed();
            Require(service.RestoreOriginals().Complete && get(key) == "0" && get("graphics.width") == "2560", "stock: " + File.ReadAllText(options));
            service.SyncApplied(profile, inventory); Closed(); set(key, "4"); service.SyncApplied(profile, inventory);
            Require(get(key) == "0", "first applied with no preset"); Closed(); Require(get(key) == "4" && service.RestoreOriginals().Complete && get(key) == "4", "the later preset is the pilot's");
            // The option written by DCS only after the profile was applied.
            File.WriteAllText(options, new LuaOptions(File.ReadAllText(options)).Remove(key.Split('.'))); service.SyncApplied(profile, inventory); Require(get(key) is null, "no option, none written");
            set(key, "2"); service.SyncApplied(profile, inventory); Require(get(key) == "0", "the option came later"); Closed(); Require(get(key) == "2", "its preset is back");
        });
        Test("Launch applies a draft when nothing is applied, then changes nothing while the draft is unchanged", () =>
        {
            var f = SyncFixture("first");
            var draft = new VrProfile { FpsLimit = FpsLimitMode.Custom, RenderedFpsCap = 60 };
            var (first, start) = f.Service.SyncAndPrepareLaunch(draft, f.Inventory);
            Require(first.Kind == LaunchSyncKind.Applied && first.ReplacedProfileId is null && start.FileName == f.Inventory.DcsExecutable, "Applied with a backup, then the launch contract checks out");
            Require(new LuaOptions(File.ReadAllText(f.Options)).Get("graphics", "maxFPS") == "60");
            var firstAt = f.Service.Originals.Status().LastActionAt;
            var again = f.Service.SyncApplied(draft with { Name = "Renamed only" }, f.Inventory);
            Require(again.Kind == LaunchSyncKind.Unchanged && again.Journal.Id == first.Journal.Id && f.Service.Originals.Status().LastActionAt == firstAt, "Unchanged draft: nothing written, no new backup");
            Require(f.Service.SyncApplied(null, f.Inventory) is { Kind: LaunchSyncKind.Unchanged }, "No draft (CLI launch) uses the applied profile");
            Require(f.Service.RestoreOriginals().Complete && File.ReadAllText(f.Options) == Lua);
            Throws<InvalidOperationException>(() => f.Service.SyncApplied(null, f.Inventory)); // the CLI has nothing to launch
        });
        Test("Launch DCS goes ahead next to a DCS_server.exe of the same install; only a write into its bin folder waits for it", () =>
        {
            var f = SyncFixture("dedicated-server");
            var bin = Path.GetDirectoryName(f.Inventory.DcsExecutable)!;
            var previous = DcsProcess.HelperProvider;
            try
            {
                DcsProcess.HelperProvider = () => [new(42, "DCS_server", Path.Combine(bin, "DCS_server.exe"))];
                var draft = new VrProfile { FpsLimit = FpsLimitMode.Custom, RenderedFpsCap = 60 };
                var (first, start) = f.Service.SyncAndPrepareLaunch(draft, f.Inventory);
                Require(first.Kind == LaunchSyncKind.Applied && start.FileName == f.Inventory.DcsExecutable, "first launch applies next to the server: " + first.Message);
                Require(f.Service.SyncAndPrepareLaunch(draft, f.Inventory).Sync.Kind == LaunchSyncKind.Unchanged, "and launches again unchanged");
                Require(f.Service.SyncAndPrepareLaunch(draft with { RenderedFpsCap = 72 }, f.Inventory).Sync.Kind == LaunchSyncKind.Applied, "a changed draft outside bin is applied too");
                // A plan that writes into DCS's bin folder waits for the server; one that holds the same bytes there already does not.
                var dxgi = Path.Combine(bin, "dxgi.dll");
                var plan = new ApplyPlan("bin-test", "bin test", [new FileMutation(dxgi, null, Encoding.UTF8.GetBytes("loader"), "test")], new Dictionary<string, string>(), f.Inventory.DcsExecutable!);
                void ServerRefused(Action action) { try { action(); } catch (InvalidOperationException e) when (e.Message.Contains("DCS_server.exe")) { return; } throw new Exception("not refused for the server"); }
                ServerRefused(() => f.Service.Apply(plan));
                Require(!File.Exists(dxgi), "nothing written into bin");
                DcsProcess.HelperProvider = () => [];
                f.Service.Apply(plan);
                DcsProcess.HelperProvider = () => [new(42, "DCS_server", Path.Combine(bin, "DCS_server.exe"))];
                f.Service.Apply(plan); // dxgi.dll holds these bytes already: nothing is written there
                ServerRefused(() => f.Service.RestoreOriginals()); // puts dxgi.dll back: a write into bin
                DcsProcess.HelperProvider = () => [];
                Require(f.Service.RestoreOriginals().Complete && !File.Exists(dxgi) && File.ReadAllText(f.Options) == Lua);
            }
            finally { DcsProcess.HelperProvider = previous; }
        });
        Test("A component shipped with a .sha256 is planned with that hash: a file that is not the one its .sha256 names is never planned", () =>
        {
            var exe = Make("component-sha/game/bin/DCS.exe", "fixture"); var options = Make("component-sha/sg/DCS/Config/options.lua", Lua);
            var runtime = Make("component-sha/runtime.json", "{\"runtime\":{\"library_path\":\"runtime.dll\"}}"); Make("component-sha/runtime.dll", "fixture");
            var dll = Make("component-sha/components/pupilshift/XR_APILAYER_DCSVR_pupil_shift.dll", "layer as checked");
            var expected = Hashing.BytesSha256(Encoding.UTF8.GetBytes("layer as checked"));
            File.WriteAllText(dll + ".sha256", expected + "\n");
            var service = new ControlService(root, Path.Combine(root, "component-sha/state"));
            var inventory = new InventorySnapshot { DcsExecutable = exe, OptionsPath = options, PimaxRuntime = runtime };
            var profile = new VrProfile { Id = "sha-test", QuadViews = QuadProvider.PimaxNative, Gaze = GazeMode.EyeTracked, PupilShift = true };
            var planner = new DeploymentPlanner(new(null, null, null, PupilShiftDll: dll));
            var entry = planner.Build(profile, inventory, service.ManagedRoot).Files.Single(f => Path.GetFileName(f.Path) == PupilShiftStatus.LayerDll);
            Require(entry.Source.Sha256 == expected && entry.Source.SourcePath == Path.GetFullPath(dll), "planned with the .sha256's hash");
            // The file changed after its .sha256 was written (or after ControlService checked it): the planner refuses it itself.
            File.WriteAllText(dll, "another layer");
            Throws<InvalidDataException>(() => planner.Build(profile, inventory, service.ManagedRoot));
            Throws<InvalidDataException>(() => FileContent.FromFile(dll, expected));
            Require(FileContent.FromFile(dll, Hashing.BytesSha256(Encoding.UTF8.GetBytes("another layer")).ToUpperInvariant()).Length == "another layer".Length, "the hash is compared without case");
            // A component without a .sha256 (a development build's output) is planned as it is, as before.
            File.Delete(dll + ".sha256");
            Require(planner.Build(profile, inventory, service.ManagedRoot).Files.Single(f => Path.GetFileName(f.Path) == PupilShiftStatus.LayerDll).Source.Length == "another layer".Length);
        });
        Test("Back to stock DCS removes PupilShift.<pid>.log, written by a second DCS start, with the pupil shift layer", () =>
        {
            var exe = Make("pupil-pid-log/game/bin/DCS.exe", "fixture"); var options = Make("pupil-pid-log/sg/DCS/Config/options.lua", Lua);
            var runtime = Make("pupil-pid-log/runtime.json", "{\"runtime\":{\"library_path\":\"runtime.dll\"}}"); Make("pupil-pid-log/runtime.dll", "fixture");
            var dll = Make("pupil-pid-log/components/pupilshift/XR_APILAYER_DCSVR_pupil_shift.dll", "layer");
            var service = new ControlService(root, Path.Combine(root, "pupil-pid-log/state"));
            var inventory = new InventorySnapshot { DcsExecutable = exe, OptionsPath = options, PimaxRuntime = runtime };
            var profile = new VrProfile { Id = "pid-log", QuadViews = QuadProvider.PimaxNative, Gaze = GazeMode.EyeTracked, PupilShift = true };
            service.Apply(new DeploymentPlanner(new(null, null, null, PupilShiftDll: dll)).Build(profile, inventory, service.ManagedRoot));
            var folder = PupilShiftStatus.Folder(service.ManagedRoot, profile.Id);
            foreach (var name in new[] { PupilShiftStatus.LogName, "PupilShift.4242.log" }) File.WriteAllText(Path.Combine(folder, name), "10:00:00.000 settings: enabled=1\n");
            File.WriteAllText(Path.Combine(folder, "notes.txt"), "the pilot's own file");
            Require(service.RestoreOriginals(exe, options).Complete, "restored");
            Require(!File.Exists(Path.Combine(folder, "PupilShift.4242.log")) && !File.Exists(Path.Combine(folder, PupilShiftStatus.LogName)), "both logs go with the layer");
            Require(File.Exists(Path.Combine(folder, "notes.txt")), "a file the layer never declared stays");
        });
        Test("Hashing the PC page's files never puts an older inventory back over a scan that finished meanwhile", () =>
        {
            var older = new InventorySnapshot { DcsExecutable = "older" }; var newer = new InventorySnapshot { DcsExecutable = "newer" };
            var field = older; var hashedFor = new List<string?>();
            InventorySnapshot Hash(InventorySnapshot i) { hashedFor.Add(i.DcsExecutable); if (ReferenceEquals(i, older)) field = newer; return i with { OptionsPath = "hashed" }; }
            var stored = WindowsInventory.HashLatestAsync(() => field, h => field = h, hash: Hash).GetAwaiter().GetResult();
            Require(stored && field.DcsExecutable == "newer" && field.OptionsPath == "hashed" && hashedFor.SequenceEqual(["older", "newer"]), "the newer scan is hashed and kept: " + field.DcsExecutable + " " + string.Join(",", hashedFor));
            // A new scan during every round: nothing is stored, the newest scan stays.
            var scans = 0; field = older;
            var none = WindowsInventory.HashLatestAsync(() => field, h => field = h, hash: i => { field = new InventorySnapshot { DcsExecutable = "scan " + ++scans }; return i with { OptionsPath = "hashed" }; }).GetAwaiter().GetResult();
            Require(!none && field.DcsExecutable == "scan 2" && field.OptionsPath is null, "the newest scan stays: " + field.DcsExecutable);
            // Nothing in between: the hashed inventory is stored.
            field = older;
            Require(WindowsInventory.HashLatestAsync(() => field, h => field = h, hash: i => i with { OptionsPath = "hashed" }).GetAwaiter().GetResult() && field is { DcsExecutable: "older", OptionsPath: "hashed" });
        });
        Test("DCS's settings are read again after DCS changed them, also when a scan that began before ends later (GitHub #87)", () =>
        {
            string Options(string name, string aa) => Make("dcs-reread/" + name + "/options.lua", "options = {\n\t[\"graphics\"] = {\n\t\t[\"AA\"] = \"" + aa + "\",\n\t},\n}\n");
            var path = Options("a", "TAA"); var t = new DateTime(2026, 12, 24, 10, 0, 0, DateTimeKind.Utc); File.SetLastWriteTimeUtc(path, t);
            var chosen = path; var scan = new InventorySnapshot { DcsExecutable = "scan 1", DcsSettings = WindowsInventory.ReadDcsSettings(path) }; var held = scan; var reads = 0;
            var refresh = new DcsSettingsRefresh(); Action? during = null;
            void Changed() => refresh.RefreshAsync(() => chosen, () => held, i => held = i, p => { reads++; var s = WindowsInventory.ReadDcsSettings(p); during?.Invoke(); return s; }).GetAwaiter().GetResult();
            string? Aa() => held.DcsSettings.GetValueOrDefault("graphics.AA")?.Trim('"');
            Changed(); Changed();
            Require(ReferenceEquals(held, scan) && reads == 1, "nothing changed: read once, the inventory stays the same object");
            Options("a", "DLAA"); File.SetLastWriteTimeUtc(path, t.AddMinutes(1)); Changed();
            Require(Aa() == "DLAA" && held.DcsExecutable == "scan 1", "DLAA set in DCS: " + Aa());
            held = scan with { DcsExecutable = "scan 2" }; Changed();
            Require(Aa() == "DLAA" && held.DcsExecutable == "scan 2", "a scan with the values from before ended later: " + Aa());
            // Another install's options.lua with the same write time (a copied Saved Games folder).
            chosen = Options("b", "MSAA"); File.SetLastWriteTimeUtc(chosen, t.AddMinutes(1)); Changed();
            Require(Aa() == "MSAA", "another options.lua: " + Aa());
            // Chosen while the first one is being read: its values are not taken for the other's.
            File.SetLastWriteTimeUtc(chosen, t.AddMinutes(2)); var before = held; during = () => chosen = path; Options("b", "OFF"); Changed();
            Require(ReferenceEquals(held, before), "options.lua chosen anew during the reading");
            // Being written: the last values stay, and it is read once it is whole.
            during = null; Changed(); Require(Aa() == "DLAA", Aa() ?? "none"); File.Delete(path); Changed(); Require(Aa() == "DLAA", "missing: the last values stay");
        });
        Test("baseline.json after an apply and a restore holds only members 0.5.10 knows (it refuses unknown ones)", () =>
        {
            var f = SyncFixture("baseline-0510");
            string[] known = ["schemaVersion", "files", "current", "state", "lastActionAt", "lastAction"];
            void Check(string step)
            {
                var json = System.Text.Json.Nodes.JsonNode.Parse(File.ReadAllText(Path.Combine(f.Service.Originals.Directory, "baseline.json")))!.AsObject();
                var unknown = json.Select(p => p.Key).Where(k => !known.Contains(k)).ToArray();
                Require(unknown.Length == 0, step + ": members 0.5.10 refuses: " + string.Join(", ", unknown));
            }
            f.Service.SyncApplied(new VrProfile { FpsLimit = FpsLimitMode.Custom, RenderedFpsCap = 60 }, f.Inventory); Check("applied");
            f.Service.SyncApplied(new VrProfile { FpsLimit = FpsLimitMode.Custom, RenderedFpsCap = 72 }, f.Inventory); Check("applied over");
            Require(f.Service.RestoreOriginals().Complete); Check("restored");
        });
        Test("Launch after a change writes the draft over the applied profile and checks the launch contract", () =>
        {
            var f = SyncFixture("changed");
            var before = f.Service.SyncApplied(new VrProfile { FpsLimit = FpsLimitMode.Custom, RenderedFpsCap = 60 }, f.Inventory);
            var originals = f.Service.Originals.Status();
            var (after, start) = f.Service.SyncAndPrepareLaunch(new VrProfile { FpsLimit = FpsLimitMode.Custom, RenderedFpsCap = 72 }, f.Inventory);
            Require(after.Kind == LaunchSyncKind.Applied && after.ReplacedProfileId == before.Journal.ProfileId && after.Journal.Id != before.Journal.Id && start.FileName == f.Inventory.DcsExecutable && after.Message.Contains(" over "), after.Message);
            Require(f.Service.Originals.Status() is { State: "applied" } now && now.Count == originals.Count && now.Current!.Id == after.Journal.Id, "Same originals, the new profile is the applied one");
            // The original options.lua is still the one from before the first apply.
            Require(new LuaOptions(File.ReadAllText(f.Options)).Get("graphics", "maxFPS") == "72" && f.Service.RestoreOriginals().Complete && File.ReadAllText(f.Options) == Lua);
        });
        Test("Launch never stops on edited, leftover or foreign files: it writes over them; an invalid draft writes nothing", () =>
        {
            var f = SyncFixture("overwrite");
            var appliedDraft = new VrProfile { FpsLimit = FpsLimitMode.Custom, RenderedFpsCap = 60 };
            var applied = f.Service.SyncApplied(appliedDraft, f.Inventory);
            // Invalid draft: checked like Preview before anything is written.
            var before = applied.Journal.Entries.ToDictionary(e => e.Path, e => Hashing.FileSha256(e.Path));
            Throws<InvalidDataException>(() => f.Service.SyncApplied(new VrProfile { NeuralIntensity = 2 }, f.Inventory));
            Require(before.All(p => Hashing.FileSha256(p.Key) == p.Value) && f.Service.PrepareLaunchApplied().FileName == f.Inventory.DcsExecutable, "The applied profile is untouched");
            // A file the applied profile created was edited, another deleted: the next launch simply writes the profile again.
            var launch = applied.Journal.Entries.Single(e => Path.GetFileName(e.Path) == "launch.json").Path; AtomicFile.WriteText(launch, File.ReadAllText(launch) + " ");
            var profile = applied.Journal.Entries.Single(e => Path.GetFileName(e.Path) == "profile.json").Path;
            var changed = f.Service.SyncApplied(appliedDraft with { RenderedFpsCap = 50 }, f.Inventory);
            Require(changed.Kind == LaunchSyncKind.Applied && f.Service.PrepareLaunchApplied().FileName == f.Inventory.DcsExecutable, changed.Message);
            File.Delete(profile);
            var again = f.Service.SyncApplied(appliedDraft, f.Inventory);
            Require(again.Kind == LaunchSyncKind.Applied && File.Exists(profile) && f.Service.PrepareLaunchApplied().FileName == f.Inventory.DcsExecutable, again.Message);
            Require(applied.Journal.Entries.Count >= 3 && f.Service.RestoreOriginals().Complete && File.ReadAllText(f.Options) == Lua && !File.Exists(launch));
        });
        Test("Launch sets the profile's own DCS settings back in place when DCS rewrote them, keeping DCS's other changes", () =>
        {
            var f = SyncFixture("lua-drift");
            var draft = new VrProfile { FpsLimit = FpsLimitMode.Custom, RenderedFpsCap = 60 };
            var applied = f.Service.SyncApplied(draft, f.Inventory);
            var others = applied.Journal.Entries.Where(e => e.LuaChanges is null).ToDictionary(e => e.Path, e => Hashing.FileSha256(e.Path));
            // DCS writes options.lua back on exit: Max FPS changed in its settings, and a comment of its own.
            string DcsRewrite(string maxFps) { var text = new LuaOptions(File.ReadAllText(f.Options)).Set(["graphics", "maxFPS"], int.Parse(maxFps)); return text.Replace("-- preserve comment", "-- written by DCS"); }
            AtomicFile.WriteText(f.Options, DcsRewrite("120"));
            Throws<IOException>(() => f.Service.PrepareLaunchApplied());
            var (sync, start) = f.Service.SyncAndPrepareLaunch(draft, f.Inventory);
            Require(sync.Kind == LaunchSyncKind.SettingsRealigned && sync.Message.Contains("graphics.maxFPS") && sync.Journal.Id == applied.Journal.Id && start.FileName == f.Inventory.DcsExecutable, sync.Message);
            Require(new LuaOptions(File.ReadAllText(f.Options)).Get("graphics", "maxFPS") == "60" && File.ReadAllText(f.Options).Contains("-- written by DCS"), "Only the owned key was set back");
            Require(f.Service.Originals.ReadCurrent()!.Id == applied.Journal.Id && others.All(p => Hashing.FileSha256(p.Key) == p.Value), "Same applied profile, no other file written");
            Require(f.Service.SyncApplied(draft, f.Inventory).Kind == LaunchSyncKind.Unchanged, "Up to date afterwards");
            // A changed draft on top of DCS's rewrite: written over it, keeping DCS's own change.
            AtomicFile.WriteText(f.Options, DcsRewrite("144"));
            var replaced = f.Service.SyncApplied(draft with { RenderedFpsCap = 72 }, f.Inventory);
            Require(replaced.Kind == LaunchSyncKind.Applied && replaced.ReplacedProfileId == applied.Journal.ProfileId && replaced.Journal.Id != applied.Journal.Id, replaced.Message);
            Require(new LuaOptions(File.ReadAllText(f.Options)).Get("graphics", "maxFPS") == "72" && File.ReadAllText(f.Options).Contains("-- written by DCS"));
            // Back to stock DCS merges the owned keys back and keeps DCS's own change.
            Require(f.Service.RestoreOriginals().Complete && new LuaOptions(File.ReadAllText(f.Options)).Get("graphics", "maxFPS") == "89" && File.ReadAllText(f.Options).Contains("-- written by DCS"));
        });
        Test("Launch applies the same profile again when an external dependency changed since Apply", () =>
        {
            var f = SyncFixture("dependency");
            var first = f.Service.SyncApplied(new VrProfile(), f.Inventory);
            AtomicFile.WriteText(f.Runtime, "{\"runtime\":{\"library_path\":\"runtime.dll\"},\"updated\":true}");
            Throws<IOException>(() => f.Service.PrepareLaunchApplied());
            var (again, start) = f.Service.SyncAndPrepareLaunch(new VrProfile(), f.Inventory);
            Require(again.Kind == LaunchSyncKind.Applied && again.Message.Contains("again") && again.Journal.Id != first.Journal.Id && start.FileName == f.Inventory.DcsExecutable, again.Message);
            Require(f.Service.RestoreOriginals().Complete && File.ReadAllText(f.Options) == Lua);
        });
        Test("Launch updates only Pimax Play's focus values in place, and Back to stock DCS stays clean", () =>
        {
            var source = Path.Combine(workspace, "external/quadviews/bin/x64/Release");
            var quadDir = Path.Combine(root, "launch-sync/pimax/dist/components/quadviews"); Directory.CreateDirectory(quadDir);
            foreach (var name in new[] { "XR_APILAYER_MBUCCHIA_quad_views_foveated.dll", "openxr-api-layer.json", "settings.cfg" })
            { File.Copy(Path.Combine(source, name), Path.Combine(quadDir, name)); File.WriteAllText(Path.Combine(quadDir, name + ".sha256"), Hashing.FileSha256(Path.Combine(quadDir, name))); }
            var exe = Make("launch-sync/pimax/bin/DCS.exe", "Never execute this fixture"); var options = Make("launch-sync/pimax/options.lua", Lua);
            var runtime = Make("launch-sync/pimax/runtime.json", "{\"runtime\":{\"library_path\":\"runtime.dll\"}}"); Make("launch-sync/pimax/runtime.dll", "Never load this fixture");
            var pimax = Make("launch-sync/pimax/global.json", PimaxJson(1, .66, .20, .66, .66));
            var previous = PimaxFovea.SettingsPath; PimaxFovea.SettingsPath = pimax;
            try
            {
                var service = new ControlService(Path.Combine(root, "launch-sync/pimax/dist"), Path.Combine(root, "launch-sync/pimax/state"));
                var inventory = new InventorySnapshot { DcsExecutable = exe, OptionsPath = options, PimaxRuntime = runtime };
                var draft = new VrProfile { QuadViews = QuadProvider.QuadViewsFoveated, FoveaWidth = .44, FoveaHeight = .41 };
                var applied = service.SyncApplied(draft, inventory); var countBefore = service.Originals.Status().Count;
                string Entry(string file) => applied.Journal.Entries.Single(e => Path.GetFileName(e.Path) == file).Path;
                var settings = Entry("settings.cfg"); var fovea = Entry(AppliedFovea.FileName); var launchJson = File.ReadAllText(Entry("launch.json"));
                Require(File.ReadAllText(settings).Contains("horizontal_focus_section=0.57"), "Applied with Pimax Fine 33/10");
                Require(service.SyncApplied(draft, inventory).Kind == LaunchSyncKind.Unchanged, "Unchanged Pimax values: nothing written");
                File.WriteAllText(pimax, PimaxJson(0, .33, .33, .33, .33));
                var (updated, start) = service.SyncAndPrepareLaunch(draft, inventory);
                Require(updated.Kind == LaunchSyncKind.FoveaUpdated && updated.Message == "Pimax Play changed: focus updated to Quick 33% × 33% · 113% · 20%." && start.FileName == exe, updated.Message);
                Require(updated.Journal.Id == applied.Journal.Id && service.Originals.Status().Count == countBefore, "Same applied profile, no new backup");
                Require(File.ReadAllText(settings).Contains("horizontal_focus_section=0.33") && File.ReadAllText(settings).Contains("vertical_focus_section=0.33"), "settings.cfg holds Quick 33%");
                Require(PimaxFovea.ReadApplied(Entry("profile.json")) is { } written && Math.Abs(written.FoveaWidth - .33) < 1e-9 && written.Stamp == PimaxFovea.Read(pimax)!.Stamp, "pimax-fovea.json updated");
                Require(File.ReadAllText(Entry("launch.json")) == launchJson && JsonData.Deserialize<VrProfile>(File.ReadAllText(Entry("profile.json"))) == draft, "Nothing else changed");
                var journal = service.Originals.ReadCurrent()!;
                Require(journal.Entries.Where(e => e.Path == settings || e.Path == fovea).All(e => e.InstalledSha256 == Hashing.FileSha256(e.Path)), "The applied profile records the new installed hashes");
                Require(PimaxFovea.ChangedSinceApply(draft, PimaxFovea.ReadApplied(Entry("profile.json"))) is null && service.SyncApplied(null, inventory).Kind == LaunchSyncKind.Unchanged, "Up to date afterwards");
                // Applied by a version that took Fine's sliders as the size (GitHub #85): corrected in place at the next launch, once, and named as such.
                File.WriteAllText(pimax, PimaxJson(1, .66, .20, .66, .66)); var fine = PimaxFovea.Resolve(draft).Profile; var sum = fine with { FoveaWidth = .43, FoveaHeight = .66 };
                service.Originals.UpdateInstalled([(settings, Encoding.UTF8.GetBytes(File.ReadAllText(settings).Replace(ConfigurationWriters.QuadViews(PimaxFovea.Resolve(draft, Make("launch-sync/pimax/quick.json", PimaxJson(0, .33, .33, .33, .33))).Profile), ConfigurationWriters.QuadViews(sum)))),
                    (fovea, Encoding.UTF8.GetBytes(JsonData.Serialize(AppliedFovea.From(sum, "0.43|0.66"))))]);
                Require(File.ReadAllText(settings).Contains("horizontal_focus_section=0.43"), "the earlier size is installed");
                Require(service.SyncApplied(draft, inventory) is { Kind: LaunchSyncKind.FoveaUpdated, Message: "Pimax Play's Fine mode is now read at its real size: focus updated to 57% × 34% of the view." }
                    && File.ReadAllText(settings).Contains("horizontal_focus_section=0.57") && File.ReadAllText(settings).Contains("vertical_focus_section=0.34") && service.SyncApplied(draft, inventory).Kind == LaunchSyncKind.Unchanged, "Fine corrected in place, once");
                // Fine with a larger real size, applied by a version up to 0.8.1: the start shows that profile with the size it flies, as its own values, and
                // the launch writes the same settings.cfg (GitHub #85). Choosing From Pimax Play afterwards gives the real size.
                File.WriteAllText(pimax, PimaxJson(1, .33, .33, .33, .33)); Require(service.SyncApplied(draft, inventory).Kind == LaunchSyncKind.FoveaUpdated, "Fine 16/16");
                var flew = PimaxFovea.KeepShown(draft)!; var real = PimaxFovea.Resolve(draft).Profile;
                service.Originals.UpdateInstalled([(settings, Encoding.UTF8.GetBytes(File.ReadAllText(settings).Replace(ConfigurationWriters.QuadViews(real), ConfigurationWriters.QuadViews(flew)))),
                    (fovea, Encoding.UTF8.GetBytes(JsonData.Serialize(AppliedFovea.From(flew, "0.33|0.33|1.125|0.198062|1"))))]);
                var flownBytes = File.ReadAllText(settings); Require(flownBytes.Contains("horizontal_focus_section=0.33"), "the earlier Fine size is installed");
                var keep = ProfileMigrations.AtStart(service.StateRoot, Entry("profile.json"), null);
                Require(keep.Ran.Contains(ProfileMigrations.PimaxFineKept) && keep.MigratedApplied == flew && ProfileMigrations.AtStart(service.StateRoot, Entry("profile.json"), null) is { Ran.Count: 0 } later && later.MigratedApplied == flew, "kept, and still so until it is applied");
                applied = service.SyncApplied(keep.MigratedApplied, inventory); settings = Entry("settings.cfg");
                Require(File.ReadAllText(settings) == flownBytes && ProfileMigrations.AtStart(service.StateRoot, Entry("profile.json"), null).MigratedApplied is null, "the flight is byte for byte the same; applied once");
                applied = service.SyncApplied(draft, inventory); settings = Entry("settings.cfg"); fovea = Entry(AppliedFovea.FileName);
                Require(File.ReadAllText(settings).Contains("horizontal_focus_section=0.67") && ProfileMigrations.AtStart(service.StateRoot, Entry("profile.json"), null).MigratedApplied is null, "From Pimax Play again: the real size, not turned back");
                // On the monitor no record of Pimax Play's values is written: the size of before is kept at the start the update
                // runs, once; From Pimax Play chosen after it stays, for the next VR flight.
                var monitor = draft with { Desktop = true, QuadFocusAdapter = false }; var monitorState = Path.Combine(root, "fine-monitor"); if (Directory.Exists(monitorState)) Directory.Delete(monitorState, true);
                applied = service.SyncApplied(monitor, inventory);
                Require(!applied.Journal.Entries.Any(e => e.Path.EndsWith(AppliedFovea.FileName, StringComparison.OrdinalIgnoreCase)), "the monitor: no record");
                Require(ProfileMigrations.AtStart(monitorState, Entry("profile.json"), null).MigratedApplied is { Desktop: true, FoveaSource: FoveaSource.Profile, FoveaWidth: .33 }, "the monitor: kept with the update");
                Require(ProfileMigrations.AtStart(monitorState, Entry("profile.json"), null).MigratedApplied is null && PimaxFovea.KeepShown(monitor, written: null) is null, "the monitor: From Pimax Play is not turned back at a later start");
                Require(service.SyncApplied(monitor, inventory).Kind == LaunchSyncKind.Unchanged, "the monitor: nothing to update");
                Directory.Delete(monitorState, true);
                applied = service.SyncApplied(draft, inventory); settings = Entry("settings.cfg"); fovea = Entry(AppliedFovea.FileName);
                // An edited settings.cfg is not updated in place: the profile is written again in full, over the edit.
                File.WriteAllText(pimax, PimaxJson(1, .66, .20, .66, .66)); AtomicFile.WriteText(settings, File.ReadAllText(settings) + "# user\n");
                Require(service.SyncApplied(draft, inventory).Kind == LaunchSyncKind.Applied && !File.ReadAllText(settings).EndsWith("# user\n") && File.ReadAllText(settings).Contains("horizontal_focus_section=0.57"), "Written again");
                // Installed by 0.8.1 itself (its settings.cfg has no dcsvr_shared_sharpening): applied in full, and the launch says what changed.
                applied = service.SyncApplied(draft, inventory); settings = Entry("settings.cfg"); fovea = Entry(AppliedFovea.FileName);
                service.Originals.UpdateInstalled([(settings, Encoding.UTF8.GetBytes(File.ReadAllText(settings).Replace(ConfigurationWriters.QuadViews(fine), ConfigurationWriters.QuadViews(sum)).Replace("\ndcsvr_shared_sharpening=1", ""))),
                    (fovea, Encoding.UTF8.GetBytes(JsonData.Serialize(AppliedFovea.From(sum, "0.43|0.66"))))]);
                Require(File.ReadAllText(settings) is var old081 && old081.Contains("horizontal_focus_section=0.43") && !old081.Contains("dcsvr_shared_sharpening"), "0.8.1's settings.cfg");
                applied = service.SyncApplied(draft, inventory); settings = Entry("settings.cfg"); fovea = Entry(AppliedFovea.FileName);
                Require(applied.Kind == LaunchSyncKind.Applied && applied.Message.EndsWith(" again (Pimax Play's Fine mode is now read at its real size: focus updated to 57% × 34% of the view).", StringComparison.Ordinal)
                    && File.ReadAllText(settings).Contains("horizontal_focus_section=0.57") && service.SyncApplied(draft, inventory).Kind == LaunchSyncKind.Unchanged, applied.Message);
                Require(service.RestoreOriginals().Complete && File.ReadAllText(options) == Lua && !File.Exists(settings) && !File.Exists(fovea), "Back to stock DCS after in-place updates completes");
            }
            finally { PimaxFovea.SettingsPath = previous; }
        });
    }
}
