using System.Text;
using DcsVr.Core;

namespace DcsVr.Tests;

/// <summary>Pupil shift, Depth boost, Far depth, Even lights and Visual realism: what is written and what their logs say.</summary>
static class PerceptionTests
{
    // A long PupilShift.log of every line kind the Pupil shift page reads (and some it does not), "\r\n" and "\n" mixed.
    internal static string PupilLogSample(int seconds, int seed)
    {
        var rnd = new Random(seed); var inv = System.Globalization.CultureInfo.InvariantCulture; var sb = new StringBuilder();
        string T(int s) => $"{10 + s / 3600:00}:{s / 60 % 60:00}:{s % 60:00}.{rnd.Next(1000):000}";
        string F(double v, string format = "0.00") => v.ToString(format, inv);
        void Add(string line) => sb.Append(line).Append(rnd.Next(3) == 0 ? "\n" : "\r\n");
        Add($"{T(0)} XR_APILAYER_DCSVR_pupil_shift loaded");
        Add($"{T(0)} settings: enabled={(seed % 5 == 0 ? 0 : 1)} eye_radius=10.5mm virtual_image=1.50m max_gaze=35deg simulate=0 (0.0, 0.0) toggle=121:5 ipd=64.0mm");
        Add($"{T(0)} depth settings: enabled=1 mode=realistic max_scale=1.25 far=150..400m near=1.50m up=5.0mm/s down=40.0mm/s saccade_step=4.0mm recover=800ms hold=500ms pvr=1 key=121:6 transition=gradual transition_key=120:6 predict min=8.0deg");
        for (var s = 1; s <= seconds; s++)
        {
            var shifted = rnd.Next(6) == 0 ? 0 : rnd.Next(60, 91);
            var gx = rnd.NextDouble() * 30 - 15; var gy = rnd.NextDouble() * 20 - 10; var eye = -32.7 - rnd.NextDouble() * (rnd.Next(50) == 0 ? 1 : 0.1);
            Add($"{T(s)} stats: frames=90 shifted={shifted}" + (rnd.Next(4) == 0 ? "" : $" restored={rnd.Next(0, 361)}")
                + (shifted > 0 ? $" gaze x[{F(gx)}..{F(gx + rnd.NextDouble() * 5)}] y[{F(gy)}..{F(gy + rnd.NextDouble() * 3)}] deg, max shift {F(rnd.NextDouble())} mm" : "")
                + (rnd.Next(30) == 0 ? " (correction off)" : "") + $"; runtime left eye vs head x[{F(eye)}..{F(-32.7)}] z[0.00..0.00] mm"
                + (rnd.Next(2) == 0 ? $"; cant {F(6 + rnd.NextDouble(), "0.0")} deg, runtime IPD 65.5 mm, rendered IPD {F(64 + rnd.NextDouble() * 6, "0.0")} mm" : ""));
            var scale = 1 + rnd.NextDouble() * 0.25; var frames = rnd.Next(10) == 0 ? 0 : 90; var near = rnd.Next(frames + 1);
            Add($"{T(s)} depth: {(rnd.Next(40) == 0 ? "off (switch)" : "on")} source={new[] { "depth", "vergence", "probing", "none", "constant" }[rnd.Next(5)]}"
                + (rnd.Next(3) == 0 ? "" : $" vergence={new[] { "vergence", "probing", "constant" }[rnd.Next(3)]}") + $" fixation={new[] { "near", "far", "unknown" }[rnd.Next(3)]} distance {F(rnd.NextDouble() * 999)} m [0.70..999.00]"
                + $" scale {F(scale, "0.000")} [1.000..{F(scale + 0.01, "0.000")}] target {F(scale, "0.000")}; frames={frames} near={near} far={frames - near} unknown=0 no_gaze={(rnd.Next(3) == 0 ? frames : 0)} boosted={rnd.Next(frames + 1)} saccades=2 rejected=9;"
                + (rnd.Next(2) == 0 ? $" scene mode={(rnd.Next(2) == 0 ? "realistic" : "enhanced")} fresh={rnd.Next(46)} stale=2 moved=1 absent=0 edge={rnd.Next(5)} ambiguous=3 vetoes={rnd.Next(3)} depth_over=0;" : "")
                + $" IPD base 64.0 mm, render {F(64 * scale, "0.0")} mm");
            switch (rnd.Next(25))
            {
                case 0: Add($"{T(s)} predict: transition=predictive in effect samples=500 rate 500 Hz saccades={rnd.Next(5)} dropped=0 predicted={rnd.Next(4)} steps={rnd.Next(4)} mean_step {F(rnd.NextDouble() * 10)} mm confirmed={rnd.Next(3)} contradicted={rnd.Next(2)} expired=0 skipped short={rnd.Next(2)} no_grid=0 edge={rnd.Next(2)} ambiguous=0 outside=0 late=0 same=0; gain 1.02"); break;
                case 1: Add($"{T(s)} predict: transition=predictive fallback gradual: no usable Pimax PVR client (per-eye gaze) samples=0 rate 0 Hz saccades=0 predicted=0 steps=0 mean_step 0.00 mm confirmed=0"); break;
                case 2: Add($"{T(s)} hotkey: transition {(rnd.Next(2) == 0 ? "predictive" : "gradual")}"); break;
                case 3: Add($"{T(s)} depth: path {new[] { "dual camera (the engine draws the cockpit)", "legacy (Legacy=1)", "waiting for the engine's dual camera (x1)" }[rnd.Next(3)]}"); break;
                case 4: Add($"{T(s)} depth: engine dual camera {new[] { "acknowledged", "stopped (pause key)", "gone" }[rnd.Next(3)]}"); break;
                case 5: Add($"{T(s)} end_frame: restored {rnd.Next(5)} projection views"); break;
                case 6: Add($"{T(s)} some other line the page does not read: x[1..2]"); break;
                case 7: Add(""); break;
            }
        }
        return sb.ToString();
    }

    public static void Register()
    {
        Test("Pupil shift is deployed first in the layer chain with its ini, only for eye-tracked Quad Views", () =>
        {
            var exe = Make("pupil/game/bin/DCS.exe", "fixture"); var options = Make("pupil/sg/DCS/Config/options.lua", Lua);
            var runtime = Make("pupil/runtime.json", "{\"runtime\":{\"library_path\":\"runtime.dll\"}}"); Make("pupil/runtime.dll", "fixture");
            var dll = Make("pupil/components/pupilshift/XR_APILAYER_DCSVR_pupil_shift.dll", "layer");
            var inventory = new InventorySnapshot { DcsExecutable = exe, OptionsPath = options, PimaxRuntime = runtime };
            var planner = new DeploymentPlanner(new(null, null, null, PupilShiftDll: dll));
            var on = new VrProfile { QuadViews = QuadProvider.PimaxNative, Gaze = GazeMode.EyeTracked, PupilShift = true, PupilShiftEyeRadiusMm = 11, PupilShiftVirtualImageM = 1.2 };
            var plan = planner.Build(on, inventory, Path.Combine(root, "pupil/managed"));
            Require(plan.LaunchEnvironment["XR_ENABLE_API_LAYERS"].Split(';')[0] == "XR_APILAYER_DCSVR_pupil_shift");
            var ini = Encoding.UTF8.GetString(plan.Files.Single(f => f.Path.EndsWith("PupilShift.ini")).Content).ReplaceLineEndings("\n");
            Require(ini.Contains("[PupilShift]\nEnabled=1") && ini.Contains("EyeRadiusMm=11") && ini.Contains("VirtualImageM=1.2") && ini.Contains("SimulateGaze=0"));
            var manifest = Encoding.UTF8.GetString(plan.Files.Single(f => f.Path.EndsWith("pupil-shift.json")).Content);
            Require(manifest.Contains("XR_APILAYER_DCSVR_pupil_shift") && manifest.Contains("XR_APILAYER_DCSVR_pupil_shift.dll"));
            // Without a gaze (fixed focus or no Quad Views on the Quest 3 VD route, off) the layer is not installed and the profile says why.
            Require(!planner.Build(on with { PupilShift = false }, inventory, Path.Combine(root, "pupil/managed-off")).Files.Any(f => f.Path.Contains("pupilshift")));
            foreach (var off in new[] { on with { Gaze = GazeMode.Fixed, Runtime = RuntimeKind.VirtualDesktop }, on with { QuadViews = QuadProvider.None, Runtime = RuntimeKind.VirtualDesktop }, on with { Desktop = true } })
                Require(!off.UsesPupilShift && !off.UsesPerceptionLayer, "no gaze: no layer");
            Require(ProfileValidation.Validate(on with { Gaze = GazeMode.Fixed, Runtime = RuntimeKind.VirtualDesktop }).Any(i => i.Code == "pupil-gaze" && i.Severity == IssueSeverity.Warning));
            // 0.7.4: the Sboys route offers the standard OpenXR eye gaze too (XR_EXT_eye_gaze_interaction): the layer's own gaze.
            foreach (var sboys in new[] { on with { QuadViews = QuadProvider.QuadViewsFoveated, Gaze = GazeMode.Fixed, Runtime = RuntimeKind.SboysSteamVr }, on with { QuadViews = QuadProvider.None, Runtime = RuntimeKind.SboysSteamVr } })
                Require(sboys.UsesLayerOwnGaze && sboys.UsesPupilShift && sboys.UsesPerceptionLayer && !ProfileValidation.Validate(sboys).Any(i => i.Code == "pupil-gaze")
                    && ConfigurationWriters.PupilShift(sboys).ReplaceLineEndings("\n").Contains("QuadViewsFixedFocus=1") == (sboys.QuadViews != QuadProvider.None)
                    && (sboys with { GazeDof = true }).UsesGazeDof && (sboys with { PupilShift = false, GVision = true }).UsesGazePublish, "Sboys: Pupil shift, eye-focus blur and G vision's gaze from the layer's own gaze");
            // On the Pimax runtime the layer reads the OpenXR eye gaze itself: stereo, and a fixed Quad Views focus with
            // QuadViewsFixedFocus=1 (only then).
            foreach (var own in new[] { on with { Gaze = GazeMode.Fixed }, on with { QuadViews = QuadProvider.None } })
            {
                Require(own.UsesPupilShift && own.UsesLayerOwnGaze && !ProfileValidation.Validate(own).Any(i => i.Code == "pupil-gaze"), "the layer's own gaze");
                var ownIni = Encoding.UTF8.GetString(planner.Build(own, inventory, Path.Combine(root, "pupil/managed-own")).Files.Single(f => f.Path.EndsWith("PupilShift.ini")).Content).ReplaceLineEndings("\n");
                Require(ownIni.Contains("[PupilShift]\nEnabled=1") && ownIni.Contains("QuadViewsFixedFocus=1") == (own.QuadViews != QuadProvider.None), "QuadViewsFixedFocus with a fixed Quad Views focus only");
            }
            Require(!ini.Contains("QuadViewsFixedFocus"), "eye-tracked Quad Views: no QuadViewsFixedFocus");
            Require(!(on with { Gaze = GazeMode.Fixed, DepthBoost = true }).UsesDepthBoost, "Depth boost still needs eye-tracked Quad Views");
            Require(ProfileValidation.Validate(on with { PupilShiftEyeRadiusMm = 30 }).Any(i => i.Code == "pupil-radius" && i.Severity == IssueSeverity.Error));
            Require(ProfileValidation.Validate(on with { PupilShiftVirtualImageM = 0.1 }).Any(i => i.Code == "pupil-image"));
            Require(!ProfileValidation.Validate(on).Any(i => i.Code.StartsWith("pupil")));
            Throws<InvalidDataException>(() => new DeploymentPlanner(new(null, null, null)).Build(on, inventory, Path.Combine(root, "pupil/managed-missing")));
            // The in-flight switch: written to the ini, named for the diagnostic panel, and kept apart from the other keys.
            Require(ini.Contains("Toggle=121:5"));
            Require(ConfigurationWriters.PupilShift(on with { PupilShiftToggleKey = "Off" }).Contains("Toggle=0:0") && plan.LaunchEnvironment["DCSVR_PUPIL_HOTKEY"] == "0:0");
            Require(ProfileValidation.Validate(on with { EngineOptimizations = true, PupilShiftToggleKey = NeuralHotkeys.EngineDefault }).Any(i => i.Code == "hotkey-conflict"));
            Require(ProfileValidation.Validate(on with { EngineOptimizations = true, PupilShiftToggleKey = "120:3" }).Any(i => i.Code == "pupil-hotkey"));
            Require(!ProfileValidation.Validate(on with { PupilShift = false, EngineOptimizations = true, PupilShiftToggleKey = NeuralHotkeys.EngineDefault }).Any(i => i.Code == "hotkey-conflict"));
        });
        Test("Pupil shift takes over DCS's custom IPD (same value, applied by the layer) and leaves it alone otherwise", () =>
        {
            var exe = Make("pupil-ipd/game/bin/DCS.exe", "fixture"); var runtime = Make("pupil-ipd/runtime.json", "{\"runtime\":{\"library_path\":\"runtime.dll\"}}"); Make("pupil-ipd/runtime.dll", "fixture");
            var dll = Make("pupil-ipd/components/pupilshift/XR_APILAYER_DCSVR_pupil_shift.dll", "layer");
            var planner = new DeploymentPlanner(new(null, null, null, PupilShiftDll: dll));
            var on = new VrProfile { QuadViews = QuadProvider.PimaxNative, Gaze = GazeMode.EyeTracked, PupilShift = true, EyeDistance = EyeDistanceSource.DcsCustom };
            string Ini(ApplyPlan plan) => Encoding.UTF8.GetString(plan.Files.Single(f => f.Path.EndsWith("PupilShift.ini")).Content).ReplaceLineEndings("\n");
            IReadOnlyList<LuaValueChange> Lua(ApplyPlan plan) => plan.Files.Single(f => f.Path.EndsWith("options.lua")).LuaChanges ?? [];
            var custom = Make("pupil-ipd/sg/DCS/Config/options.lua", "options = {\n\t[\"VR\"] = {\n\t\t[\"custom_IPD\"] = \"64\",\n\t\t[\"custom_IPD_enable\"] = true,\n\t\t[\"enable\"] = true,\n\t},\n}\n");
            var plan = planner.Build(on, new InventorySnapshot { DcsExecutable = exe, OptionsPath = custom, PimaxRuntime = runtime }, Path.Combine(root, "pupil-ipd/managed"));
            Require(Ini(plan).Contains("Ipd=64\n") && Lua(plan).Any(c => c.Path == "VR.custom_IPD_enable" && c.InstalledRaw == "false"), "taken over");
            // Without DCS's custom IPD (or without Pupil shift) nothing changes.
            var plain = Make("pupil-ipd/sg2/DCS/Config/options.lua", "options = {\n\t[\"VR\"] = {\n\t\t[\"custom_IPD\"] = \"64\",\n\t\t[\"custom_IPD_enable\"] = false,\n\t\t[\"enable\"] = true,\n\t},\n}\n");
            plan = planner.Build(on, new InventorySnapshot { DcsExecutable = exe, OptionsPath = plain, PimaxRuntime = runtime }, Path.Combine(root, "pupil-ipd/managed2"));
            Require(Ini(plan).Contains("Ipd=0\n") && !Lua(plan).Any(c => c.Path.StartsWith("VR.custom_IPD")), "left alone");
            plan = planner.Build(on with { PupilShift = false }, new InventorySnapshot { DcsExecutable = exe, OptionsPath = custom, PimaxRuntime = runtime }, Path.Combine(root, "pupil-ipd/managed3"));
            Require(!Lua(plan).Any(c => c.Path.StartsWith("VR.custom_IPD")), "no Pupil shift, DCS keeps its IPD");
            // Eye distance: the headset's own (default) turns DCS's custom IPD off, with or without the layer (the layer then
            // uses the runtime's IPD, Ipd=0); Set here goes through the layer when it runs, else through DCS's own option.
            foreach (var layer in new[] { true, false })
            {
                plan = planner.Build(on with { PupilShift = layer, EyeDistance = EyeDistanceSource.Headset }, new InventorySnapshot { DcsExecutable = exe, OptionsPath = custom, PimaxRuntime = runtime }, Path.Combine(root, $"pupil-ipd/headset-{layer}"));
                Require(Lua(plan).Any(c => c.Path == "VR.custom_IPD_enable" && c.InstalledRaw == "false") && (!layer || Ini(plan).Contains("Ipd=0\n")), "headset IPD, layer " + layer);
                plan = planner.Build(on with { PupilShift = layer, EyeDistance = EyeDistanceSource.Manual, EyeDistanceMm = 65.5 }, new InventorySnapshot { DcsExecutable = exe, OptionsPath = plain, PimaxRuntime = runtime }, Path.Combine(root, $"pupil-ipd/manual-{layer}"));
                if (layer) Require(Ini(plan).Contains("Ipd=65.5\n") && !Lua(plan).Any(c => c.Path.StartsWith("VR.custom_IPD")), "manual through the layer");
                else Require(Lua(plan).Any(c => c.Path == "VR.custom_IPD_enable" && c.InstalledRaw == "true") && Lua(plan).Any(c => c.Path == "VR.custom_IPD" && c.InstalledRaw == "\"65.5\""), "manual through DCS's option");
            }
            plan = planner.Build(on with { EyeDistance = EyeDistanceSource.Headset }, new InventorySnapshot { DcsExecutable = exe, OptionsPath = plain, PimaxRuntime = runtime }, Path.Combine(root, "pupil-ipd/headset-plain"));
            Require(!Lua(plan).Any(c => c.Path.StartsWith("VR.custom_IPD")), "headset IPD already in use: nothing to change");
            Require(ProfileValidation.Validate(on with { EyeDistance = EyeDistanceSource.Manual, EyeDistanceMm = 30 }).Any(i => i.Code == "eye-distance"), "manual range");
            Require(JsonData.Deserialize<VrProfile>("{\"schemaVersion\":1,\"id\":\"old\"}").EyeDistance == EyeDistanceSource.Headset, "older profiles use the headset's eye distance");
            // The layer's log: the views' cant and the eye distances.
            var folder = Path.Combine(root, "pupil-ipd/status"); Make("pupil-ipd/status/" + PupilShiftStatus.LayerDll, "layer");
            Make("pupil-ipd/status/" + PupilShiftStatus.LogName, "10:00:02.000 stats: frames=90 shifted=90 restored=360 gaze x[-1.0..1.0] y[0.0..0.0] deg, max shift 0.20 mm; runtime left eye vs head x[-32.77..-32.77] z[0.00..0.00] mm; cant 6.1 deg, runtime IPD 65.5 mm, rendered IPD 64.0 mm\n");
            Require(PupilShiftStatus.Read(folder, false).Last is { CantDeg: 6.1, RuntimeIpdMm: 65.5, RenderedIpdMm: 64.0 });
            // Blind-spot audit C6: a DCS started while an earlier one still held PupilShift.log writes PupilShift.<pid>.log; the
            // newest of them is this session's.
            var pidLog = Make("pupil-ipd/status/PupilShift.4242.log", "10:00:03.000 stats: frames=90 shifted=90 restored=360 gaze x[-1.0..1.0] y[0.0..0.0] deg, max shift 0.20 mm; runtime left eye vs head x[-32.77..-32.77] z[0.00..0.00] mm; cant 3.0 deg, runtime IPD 63.0 mm, rendered IPD 63.0 mm\n");
            Make("pupil-ipd/status/PupilShift.old.log", "not a pid log");
            File.SetLastWriteTimeUtc(Path.Combine(folder, PupilShiftStatus.LogName), DateTime.UtcNow.AddMinutes(-5));
            File.SetLastWriteTimeUtc(Path.Combine(folder, "PupilShift.old.log"), DateTime.UtcNow.AddMinutes(1));
            Require(Path.GetFullPath(PupilShiftStatus.LogFile(folder)) == Path.GetFullPath(pidLog) && PupilShiftStatus.Read(folder, false).Last is { CantDeg: 3.0, RuntimeIpdMm: 63.0 }, "the newer PupilShift.<pid>.log is read");
            File.SetLastWriteTimeUtc(pidLog, DateTime.UtcNow.AddMinutes(-10));
            Require(Path.GetFullPath(PupilShiftStatus.LogFile(folder)) == Path.GetFullPath(Path.Combine(folder, PupilShiftStatus.LogName)), "an older pid log is not");
            Require(PupilShiftStatus.LogFile(Path.Combine(root, "pupil-ipd/missing")) == Path.Combine(root, "pupil-ipd/missing", PupilShiftStatus.LogName), "no folder: the usual name");
        });
        Test("Pupil shift's status names Depth boost only when it is on (the layer also runs for 3D audio and the DLSS presets)", () =>
        {
            Make("pupil-off/" + PupilShiftStatus.LayerDll, "layer");
            string Summary(int depth)
            {
                Make("pupil-off/" + PupilShiftStatus.LogName, "10:00:00.100 settings: enabled=0 eye_radius=10.5mm virtual_image=1.50m max_gaze=35deg simulate=0 (0.0, 0.0) toggle=121:5 ipd=64.0mm\n"
                    + "10:00:00.100 depth settings: enabled=" + depth + " max_scale=1.40 near=1.50m up=5.0mm/s down=40.0mm/s saccade_step=4.0mm recover=800ms hold=500ms key=121:6\n");
                return PupilShiftStatus.Read(Path.Combine(root, "pupil-off"), false).Summary;
            }
            Require(Summary(1).EndsWith("Pupil shift is off. Depth boost still runs."), Summary(1));
            Require(Summary(0).EndsWith("Pupil shift is off."), Summary(0));
        });
        Test("Depth boost deploys the pupil shift layer on its own, with its section, its switch and DCS's custom IPD taken over", () =>
        {
            var exe = Make("depth/game/bin/DCS.exe", "fixture"); var runtime = Make("depth/runtime.json", "{\"runtime\":{\"library_path\":\"runtime.dll\"}}"); Make("depth/runtime.dll", "fixture");
            var dll = Make("depth/components/pupilshift/XR_APILAYER_DCSVR_pupil_shift.dll", "layer");
            // Depth boost's dual camera brings the engine module, in its Perception-only mode without Engine Optimizations.
            var depthEngine = Path.GetDirectoryName(Make("depth/components/dcsqvcull/DcsQvCull.dll", "loader"))!;
            Make("depth/components/dcsqvcull/DcsQvCullPayload.dll", "payload"); Make("depth/components/dcsqvcull/DcsQvCull.lua", "-- hook");
            var planner = new DeploymentPlanner(new(null, null, null, PupilShiftDll: dll, EngineDirectory: depthEngine));
            var custom = Make("depth/sg/DCS/Config/options.lua", "options = {\n\t[\"VR\"] = {\n\t\t[\"custom_IPD\"] = \"64\",\n\t\t[\"custom_IPD_enable\"] = true,\n\t\t[\"enable\"] = true,\n\t},\n}\n");
            var inventory = new InventorySnapshot { DcsExecutable = exe, OptionsPath = custom, PimaxRuntime = runtime };
            string Ini(ApplyPlan plan) => Encoding.UTF8.GetString(plan.Files.Single(f => f.Path.EndsWith("PupilShift.ini")).Content).ReplaceLineEndings("\n");
            IReadOnlyList<LuaValueChange> Lua(ApplyPlan plan) => plan.Files.SingleOrDefault(f => f.Path.EndsWith("options.lua"))?.LuaChanges ?? [];
            // Off by default.
            Require(!new VrProfile().DepthBoost && !new VrProfile { QuadViews = QuadProvider.PimaxNative, Gaze = GazeMode.EyeTracked }.UsesPerceptionLayer, "off by default");
            var on = new VrProfile { QuadViews = QuadProvider.PimaxNative, Gaze = GazeMode.EyeTracked, DepthBoost = true, DepthBoostMode = DepthBoostMode.Enhanced, DepthBoostMax = 1.3, DepthBoostNearM = 1.2, EyeDistance = EyeDistanceSource.DcsCustom };
            var plan = planner.Build(on, inventory, Path.Combine(root, "depth/managed"));
            Require(plan.LaunchEnvironment["XR_ENABLE_API_LAYERS"].Split(';')[0] == "XR_APILAYER_DCSVR_pupil_shift", "deployed first without Pupil shift");
            var ini = Ini(plan);
            Require(ini.Contains("[PupilShift]\nEnabled=0\n") && ini.Contains("[DepthBoost]\nEnabled=1\n") && ini.Contains("MaxScale=1.3\n") && ini.Contains("NearM=1.2\n")
                && ini.Contains("Mode=enhanced\n") && ini.Contains("FarStartM=3\n") && ini.Contains("FarFullM=50\n")
                && ini.Contains("Toggle=121:6\n") && ini.Contains("Toggle=121:5\n") && ini.Contains("UpMmPerS=5\n") && ini.Contains("DownMmPerS=40\n"), "both sections, each with its switch");
            Require(ini.Contains("Ipd=64\n") && Lua(plan).Any(c => c.Path == "VR.custom_IPD_enable" && c.InstalledRaw == "false"), "custom IPD taken over for Depth boost alone");
            // The dual camera's engine module comes with Depth boost alone, in its Perception-only mode.
            var moduleIni = plan.Files.SingleOrDefault(f => f.Path.EndsWith("DcsQvCull.ini"));
            Require(moduleIni is not null && plan.Files.Any(f => f.Path.EndsWith(Path.Combine("Hooks", "DcsQvCull.lua"))), "the engine module and its hook for Depth boost alone");
            var moduleText = Encoding.Unicode.GetString(moduleIni!.Content.AsSpan(2)).ReplaceLineEndings("\n"); // UTF-16 with its BOM
            Require(moduleText.Contains("PerceptionOnly=1\n") && moduleText.Contains("CockpitTrueIpd=1\n"), "Perception-only, dual camera on");
            // Developer mode belongs to Engine Optimizations: its paths are not written for Depth boost alone.
            var dev = on with { EngineDevMode = true, EngineDevPayloadPath = @"D:\dev\payload.dll", EngineDevIniPath = @"D:\dev\dev.ini" };
            var devText = ConfigurationWriters.DcsQvCull(dev).ReplaceLineEndings("\n");
            Require(devText.Contains("PayloadPath=\n") && devText.Contains("IniPath=\n"), "no developer paths without Engine Optimizations");
            Require(ConfigurationWriters.DcsQvCull(dev with { EngineOptimizations = true }).Contains(@"PayloadPath=D:\dev\payload.dll"), "developer paths with them");
            Require(plan.LaunchEnvironment["DCSVR_DEPTH_HOTKEY"] == "0:0" && plan.LaunchEnvironment["DCSVR_PUPIL_HOTKEY"] == "0:0", "no panel without frame generation");
            // Both on: one layer, both enabled. Pupil shift alone keeps its old ini (Depth boost off).
            var both = Ini(planner.Build(on with { PupilShift = true }, inventory, Path.Combine(root, "depth/managed-both")));
            Require(both.Contains("[PupilShift]\nEnabled=1\n") && both.Contains("[DepthBoost]\nEnabled=1\n"), "both");
            var pupilOnly = Ini(planner.Build(on with { PupilShift = true, DepthBoost = false }, inventory, Path.Combine(root, "depth/managed-pupil")));
            Require(pupilOnly.Contains("[PupilShift]\nEnabled=1\n") && pupilOnly.Contains("[DepthBoost]\nEnabled=0\n"), "Pupil shift alone");
            // Without an eye-tracked gaze, or off: no layer, DCS keeps its IPD; the profile says why.
            foreach (var off in new[] { on with { Gaze = GazeMode.Fixed }, on with { QuadViews = QuadProvider.None }, on with { DepthBoost = false }, on with { Desktop = true } }.Select(p => p with { EvenLightsCity = false, EvenLightsStars = false, EvenLightsSun = false }))
            {
                var offPlan = planner.Build(off, inventory, Path.Combine(root, "depth/managed-off"));
                Require(!offPlan.Files.Any(f => f.Path.Contains("pupilshift")) && !Lua(offPlan).Any(c => c.Path.StartsWith("VR.custom_IPD")), "not deployed");
                Require(!offPlan.Files.Any(f => f.Path.EndsWith("DcsQvCull.ini")), "no engine module without Depth boost (or Engine Optimizations)");
            }
            Require(ProfileValidation.Validate(on with { Gaze = GazeMode.Fixed }).Any(i => i.Code == "depth-gaze" && i.Severity == IssueSeverity.Warning));
            Require(ProfileValidation.Validate(on with { DepthBoostMax = 2.5 }).Any(i => i.Code == "depth-max" && i.Severity == IssueSeverity.Error));
            Require(ProfileValidation.Validate(on with { DepthBoostMax = 0.9 }).Any(i => i.Code == "depth-max"));
            Require(ProfileValidation.Validate(on with { DepthBoostNearM = 0.2 }).Any(i => i.Code == "depth-near" && i.Severity == IssueSeverity.Error));
            Require(!ProfileValidation.Validate(on).Any(i => i.Code.StartsWith("depth") || i.Code == "hotkey-conflict"), "the defaults are valid, and Alt+Shift+F10 is not a DCS default");
            // The switch: its own key, apart from Pupil shift's and the others.
            Require(ProfileValidation.Validate(on with { PupilShift = true, DepthBoostToggleKey = NeuralHotkeys.PupilDefault }).Any(i => i.Code == "hotkey-conflict"));
            Require(!ProfileValidation.Validate(on with { PupilShift = false, DepthBoostToggleKey = NeuralHotkeys.PupilDefault }).Any(i => i.Code == "hotkey-conflict"));
            Require(ProfileValidation.Validate(on with { EngineOptimizations = true, DepthBoostToggleKey = NeuralHotkeys.EngineDefault }).Any(i => i.Code == "hotkey-conflict"));
            Require(ProfileValidation.Validate(on with { EngineOptimizations = true, DepthBoostToggleKey = "120:3" }).Any(i => i.Code == "depth-hotkey"));
            Require(ConfigurationWriters.PupilShift(on with { DepthBoostToggleKey = "Off" }).ReplaceLineEndings("\n").Split("[DepthBoost]")[1].Contains("Toggle=0:0\n"), "switch off");
            // A profile saved before Depth boost existed reads as off.
            Require(System.Text.Json.JsonSerializer.Deserialize<VrProfile>("{\"PupilShift\":true}") is { DepthBoost: false, DepthBoostMax: 1.4, DepthBoostNearM: 1.5, DepthBoostToggleKey: NeuralHotkeys.DepthBoostDefault, DepthBoostMinAglM: 0 });
            // The low-altitude gate: off by default (MinAglM=0, no height export); a height turns on the engine's export too.
            Require(on.UsesDepthBoost && !on.UsesAltitudeGate && ConfigurationWriters.PupilShift(on).ReplaceLineEndings("\n").Split("[DepthBoost]")[1].Contains("\nMinAglM=0\n")
                && !ConfigurationWriters.DcsQvCull(on).Contains("AltitudeExport"), "gate off by default (the module's default: no key)");
            var gated = on with { DepthBoostMinAglM = 150 };
            Require(gated.UsesAltitudeGate && ConfigurationWriters.PupilShift(gated).ReplaceLineEndings("\n").Split("[DepthBoost]")[1].Contains("\nMinAglM=150\n")
                && ConfigurationWriters.DcsQvCull(gated).ReplaceLineEndings("\n").Contains("\nAltitudeExport=1\n"), "gate at 150 m: the layer's threshold and the engine's height");
            Require(!(gated with { DepthBoost = false }).UsesAltitudeGate && !ConfigurationWriters.DcsQvCull(gated with { DepthBoost = false }).Contains("AltitudeExport"), "no Depth boost, no height asked of DCS");
            Require(ProfileValidation.Validate(on with { DepthBoostMinAglM = -1 }).Any(i => i.Code == "depth-agl" && i.Severity == IssueSeverity.Error)
                && ProfileValidation.Validate(on with { DepthBoostMinAglM = double.NaN }).Any(i => i.Code == "depth-agl") && !ProfileValidation.Validate(gated).Any(i => i.Code == "depth-agl"), "range 0-3000 m");
            Require(!JsonData.Serialize(on).Contains("depthBoostMinAglM", StringComparison.OrdinalIgnoreCase) && JsonData.Deserialize<VrProfile>(JsonData.Serialize(gated))!.DepthBoostMinAglM == 150, "written only when set");
        });
        Test("Depth boost modes: Realistic by default (x1 to 150 m, x1.25 from 400 m), Enhanced on request; the engine measures the scene depth with Engine Optimizations", () =>
        {
            var realistic = new VrProfile { QuadViews = QuadProvider.PimaxNative, Gaze = GazeMode.EyeTracked, DepthBoost = true };
            Require(realistic is { DepthBoostMode: DepthBoostMode.Realistic, DepthBoostRealisticMax: 1.25, DepthBoostFarStartM: 150, DepthBoostFarFullM: 400, DepthBoostActiveMax: 1.25 }, "Realistic is the default");
            var ini = ConfigurationWriters.PupilShift(realistic).ReplaceLineEndings("\n");
            Require(ini.Contains("Mode=realistic\nMaxScale=1.25\nFarStartM=150\nFarFullM=400\n"), "Realistic in the layer's ini");
            var enhanced = realistic with { DepthBoostMode = DepthBoostMode.Enhanced };
            Require(ConfigurationWriters.PupilShift(enhanced).ReplaceLineEndings("\n").Contains("Mode=enhanced\nMaxScale=1.4\nFarStartM=3\nFarFullM=50\n"), "Enhanced: its own strength and the fixed 3-50 m curve");
            Require(ConfigurationWriters.PupilShift(realistic with { DepthBoostFarStartM = 200, DepthBoostFarFullM = 600, DepthBoostRealisticMax = 1.3 }).ReplaceLineEndings("\n")
                .Contains("MaxScale=1.3\nFarStartM=200\nFarFullM=600\n"), "Realistic's own distances and strength");
            // Validation per mode: Realistic up to x1.5, Enhanced up to x2; the other mode's strength is not checked.
            Require(!ProfileValidation.Validate(realistic).Any(i => i.Code.StartsWith("depth-") && i.Severity == IssueSeverity.Error), "the defaults are valid");
            Require(ProfileValidation.Validate(realistic with { DepthBoostRealisticMax = 1.6 }).Any(i => i.Code == "depth-realistic-max" && i.Severity == IssueSeverity.Error), "Realistic above x1.5");
            Require(!ProfileValidation.Validate(realistic with { DepthBoostMax = 2.5 }).Any(i => i.Code == "depth-max"), "Enhanced's strength is not checked in Realistic");
            Require(!ProfileValidation.Validate(enhanced with { DepthBoostMax = 1.8 }).Any(i => i.Code.StartsWith("depth-") && i.Severity == IssueSeverity.Error), "Enhanced x1.8");
            Require(!ProfileValidation.Validate(enhanced with { DepthBoostRealisticMax = 3, DepthBoostFarStartM = 1 }).Any(i => i.Code is "depth-realistic-max" or "depth-far"), "Realistic's values are not checked in Enhanced");
            Require(ProfileValidation.Validate(realistic with { DepthBoostFarStartM = 40 }).Any(i => i.Code == "depth-far"), "Realistic starts at 50 m or more");
            Require(ProfileValidation.Validate(realistic with { DepthBoostFarFullM = 160 }).Any(i => i.Code == "depth-far"), "the full strength at least 1.2 times the start");
            Require(ProfileValidation.Validate(realistic with { DepthBoostFarFullM = 5000 }).Any(i => i.Code == "depth-far"), "at most 3000 m");
            Require(ProfileValidation.Validate(realistic with { DepthBoostMode = (DepthBoostMode)7 }).Any(i => i.Code == "depth-mode"), "an unknown mode");
            // Profiles: a saved Depth boost profile without a mode reads as Realistic; the mode round-trips as text.
            Require(System.Text.Json.JsonSerializer.Deserialize<VrProfile>("{\"DepthBoost\":true,\"DepthBoostMax\":1.6}") is { DepthBoostMode: DepthBoostMode.Realistic, DepthBoostMax: 1.6, DepthBoostActiveMax: 1.25 }, "old profile");
            var options = new System.Text.Json.JsonSerializerOptions { Converters = { new System.Text.Json.Serialization.JsonStringEnumConverter(allowIntegerValues: false) } };
            var json = System.Text.Json.JsonSerializer.Serialize(enhanced, options);
            Require(json.Contains("\"DepthBoostMode\":\"Enhanced\"") && System.Text.Json.JsonSerializer.Deserialize<VrProfile>(json, options)!.DepthBoostMode == DepthBoostMode.Enhanced, "mode as text");
            // The engine module samples the depth buffer only for Depth boost with Engine Optimizations ([Perception] FixationDepth).
            Require(ConfigurationWriters.DcsQvCull(realistic with { EngineOptimizations = true }).ReplaceLineEndings("\n").Contains("[Perception]\n") &&
                ConfigurationWriters.DcsQvCull(realistic with { EngineOptimizations = true }).ReplaceLineEndings("\n").Contains("FixationDepth=1\n"), "FixationDepth=1 with Depth boost");
            Require(ConfigurationWriters.DcsQvCull(realistic with { EngineOptimizations = true, DepthBoost = false }).ReplaceLineEndings("\n").Contains("FixationDepth=0\n"), "off without Depth boost");
            Require(ConfigurationWriters.DcsQvCull(realistic with { EngineOptimizations = true, Gaze = GazeMode.Fixed }).ReplaceLineEndings("\n").Contains("FixationDepth=0\n"), "off when Depth boost cannot run");
            // The dual camera: Depth boost always has the engine module, with Engine Optimizations or in its Perception-only mode.
            Require(realistic.UsesDepthBoost && realistic.UsesFixationDepth && realistic.UsesEngineModule && !(realistic with { DepthBoost = false, EvenLightsCity = false, EvenLightsStars = false, EvenLightsSun = false }).UsesEngineModule, "Depth boost installs the module");
            var perceptionOnly = ConfigurationWriters.DcsQvCull(realistic with { EngineOptimizations = false }).ReplaceLineEndings("\n");
            Require(perceptionOnly.Contains("PerceptionOnly=1\n") && perceptionOnly.Contains("FixationDepth=1\n") && perceptionOnly.Contains("CockpitTrueIpd=1\n")
                && perceptionOnly.Contains("CockpitTrueIpdOwnship=2\n") && !perceptionOnly.Contains("CockpitTrueIpdOverlayPath") && !perceptionOnly.Contains("CockpitTrueIpdToggle"), "Perception-only with the dual camera (overlay path cpu and no pause key: the module's defaults)");
            var withEngine = ConfigurationWriters.DcsQvCull(realistic with { EngineOptimizations = true, OwnAircraftTrueDepth = false }).ReplaceLineEndings("\n");
            Require(withEngine.Contains("PerceptionOnly=0\n") && withEngine.Contains("CockpitTrueIpd=1\n") && withEngine.Contains("CockpitTrueIpdOwnship=0\n"), "with the engine; own aircraft off");
            Require(withEngine.Contains("PerceptionOnly=0\n") && withEngine.Contains("CockpitTrueIpd=1\n") && withEngine.Contains("CockpitTrueIpdOwnship=0\n"), "with the engine; own aircraft off");
            // Small exact lever R3: the ownship scan's one read per item, written on with the own aircraft (also Perception-only), live.
            Require(perceptionOnly.Contains("CockpitTrueIpdOwnshipOneRead=1\n") && withEngine.Contains("CockpitTrueIpdOwnshipOneRead=0\n")
                && ConfigurationWriters.DcsQvCull(realistic with { EngineOptimizations = true }).ReplaceLineEndings("\n").Contains("CockpitTrueIpdOwnshipOneRead=1\n")
                && LiveSettings.IsLiveKey(LiveSettings.EngineFile, "Perception.CockpitTrueIpdOwnshipOneRead", "0", "1"), "CockpitTrueIpdOwnshipOneRead=1 with the own aircraft at the true eye, 0 without; live");
            Require(ConfigurationWriters.DcsQvCull(realistic with { EngineOptimizations = true, DepthBoost = false }).ReplaceLineEndings("\n").Contains("CockpitTrueIpd=0\n"), "no dual camera without Depth boost");
        });
        Test("Depth boost with the dual camera: always gradual, no transition switch; the engine's depth grid stays", () =>
        {
            var on = new VrProfile { QuadViews = QuadProvider.PimaxNative, Gaze = GazeMode.EyeTracked, DepthBoost = true, EngineOptimizations = true };
            // Profiles saved with the removed transition choice and its key still load (the keys are dropped, in any casing).
            var predictive = JsonData.Deserialize<VrProfile>(JsonData.Serialize(on).TrimEnd().TrimEnd('}') + ",\"depthBoostTransition\":\"Predictive\",\"depthBoostTransitionKey\":\"121:6\"}");
            Require(predictive == on, "an old profile with the transition keys loads as the same profile");
            Require(JsonData.Deserialize<VrProfile>("{\"depthBoost\":true,\"DepthBoostTransition\":\"Gradual\",\"DEPTHBOOSTTRANSITIONKEY\":\"120:6\"}").DepthBoost, "any casing");
            // The dual camera only moves the scale smoothly: a profile saved with Predictive and its key writes neither.
            foreach (var profile in new[] { on, predictive })
            {
                var ini = ConfigurationWriters.PupilShift(profile).ReplaceLineEndings("\n");
                Require(ini.Contains("Transition=gradual\n") && ini.Contains("TransitionToggle=0:0\n"), "gradual, no switch");
            }
            Require(!ProfileValidation.Validate(predictive).Any(i => i.Code.StartsWith("depth-transition") || i.Code == "hotkey-conflict"), "the old key is not checked");
            // The grid served only the predictive transition: not captured any more; the scene depth at the gaze stays.
            var engineIni = ConfigurationWriters.DcsQvCull(on with { EngineOptimizations = false }).ReplaceLineEndings("\n");
            Require(!engineIni.Contains("DepthGrid") && engineIni.Contains("FixationDepth=1\n"), "no grid (the module's default 0), the fixation depth");
            Require(!JsonData.Serialize(predictive).Contains("depthBoostTransition", StringComparison.OrdinalIgnoreCase), "and saves without them");
        });
        Test("Visual realism: all off writes the ini as before; each mode, the key and [VrFx] write their keys; the module for a visual feature alone", () =>
        {
            // Even lights (on by default, a test of its own) is off here, its lines left out.
            var vr = new VrProfile { QuadViews = QuadProvider.PimaxNative, Gaze = GazeMode.EyeTracked, EvenLightsCity = false, EvenLightsStars = false, EvenLightsSun = false };
            string Ini(VrProfile p) => WithoutEvenLights(ConfigurationWriters.DcsQvCull(p)).ReplaceLineEndings("\n");
            // Everything off (or unable to run): [Color] exactly as before Visual realism, no new section, and no value leaks in.
            foreach (var off in new[] { new VrProfile(), vr with { EngineOptimizations = true }, vr with { DepthBoost = true }, vr with { GazeDof = true, Gaze = GazeMode.Fixed, Runtime = RuntimeKind.VirtualDesktop },
                vr with { Desktop = true, EngineOptimizations = true, ColorMode = ColorMode.Enhanced, GVision = true, ColorModeKey = "120:6" } })
            {
                var ini = Ini(off);
                Require(ini.Contains("\n\n[Color]\nModeKey=0:0\n\n[Perception]\n") &&!ini.Contains("[ColorFix]") && !ini.Contains("[ColorEnhanced]") && !ini.Contains("[VrFx]"), "all off: [Color] as before");
                Require(!off.UsesVisualRealism && ConfigurationWriters.DcsQvCull(off) == ConfigurationWriters.DcsQvCull(off with
                {
                    ColorFixExposureEv = 1, ColorFixSaturation = 1.2, ColorEnhancedWarmth = 0.9,
                    NightVision = false, NightVisionStrength = 0.1, Glare = false, GlareRadius = 9, GazeDofStrength = 1, GazeDofSettleMs = 300, GVisionStrength = 0.4,
                    GVisionMode = GVisionMode.Full, GVisionUseGaze = false
                }), "values of features that are off change nothing");
            }
            Require(!new VrProfile { EvenLightsCity = false, EvenLightsStars = false, EvenLightsSun = false }.UsesEngineModule && !(vr with { GazeDof = true, Gaze = GazeMode.Fixed, Runtime = RuntimeKind.VirtualDesktop }).UsesEngineModule, "nothing installed while everything is off");
            // A fixed focus on the Pimax runtime: the layer reads the OpenXR eye gaze, so eye-focus blur runs and publishes it.
            Require((vr with { GazeDof = true, Gaze = GazeMode.Fixed }).UsesGazeDof && ConfigurationWriters.PupilShift(vr with { GazeDof = true, Gaze = GazeMode.Fixed }).Contains("QuadViewsFixedFocus=1")
                && !ConfigurationWriters.PupilShift(vr with { GazeDof = true }).Contains("QuadViewsFixedFocus"), "eye-focus blur with the layer's own gaze under a fixed focus");
            // Fix: Mode=1 and both modes' values (the module's defaults); the tuning curve, developer probes and [VrFx] are not written.
            var fix = Ini(vr with { ColorMode = ColorMode.Fix });
            Require(fix.Contains("\n[Color]\nMode=1\nModeKey=0:0\nCheckBoundCache=1\n\n; Color modes"), "Fix: [Color] (and small exact 2's tone-map check cache)");
            Require(fix.Contains("\n[ColorFix]\nExposureEV=0\nNightEV=0\nSaturation=1\nWarmth=0\nAdaptBright=0\nAdaptDark=0\n\n[ColorEnhanced]\nExposureEV=0\nNightEV=0\nSaturation=1.15\nWarmth=0.35\nAdaptBright=0.4\nAdaptDark=1.5\n"
                + "NightVision=1\nNightVisionStrength=0.8\nNightVisionBlue=0.4\nNightVisionBlur=0.25\nNightVisionScotopic=0.005\nNightVisionPhotopic=5\nGlare=1\nGlareStrength=0.35\nGlareThresholdEV=3.5\nGlareRadius=5\nGlareStreak=0.3\n\n[Perception]\n"), "Fix: each mode's defaults");
            foreach (var key in new[] { "Slope=", "Toe=", "Shoulder=", "WhiteClip=", "HueKeep=", "HueShadow=", "ChromaNorm=", "WhiteStart=", "GamutKeepSat=", "DarkDesat=", "Dither=", "MeterFocus=", "SrgbMatch=", "EqualizeEc=", "NightFloor=", "NightGate=", "GlareDebug=", "\nTiming=", "ToneProbeViews=", "ToneProbeHdr=" })
                Require(!fix.Contains(key), "never written: " + key);
            Require(!fix.Contains("[VrFx]") && fix.Contains("PerceptionOnly=1\n"), "Fix alone: Perception-only module, no [VrFx]");
            // Enhanced with its own values, written with invariant decimals whatever the PC's language.
            var previous = System.Globalization.CultureInfo.CurrentCulture;
            System.Globalization.CultureInfo.CurrentCulture = new System.Globalization.CultureInfo("it-IT");
            try
            {
                var enhanced = Ini(vr with { ColorMode = ColorMode.Enhanced, EngineOptimizations = true, ColorEnhancedExposureEv = -0.5, ColorEnhancedSaturation = 1.25, NightVision = false, GlareStrength = 0.55, NightVisionScotopic = 0.0125 });
                Require(enhanced.Contains("[Color]\nMode=2\n") && enhanced.Contains("PerceptionOnly=0\n") && enhanced.Contains("[ColorEnhanced]\nExposureEV=-0.5\nNightEV=0\nSaturation=1.25\n")
                    && enhanced.Contains("NightVision=0\n") && enhanced.Contains("NightVisionScotopic=0.0125\n") && enhanced.Contains("GlareStrength=0.55\n") && !enhanced.Contains(",5"), "Enhanced: its values, invariant decimals");
            }
            finally { System.Globalization.CultureInfo.CurrentCulture = previous; }
            // Off with the key: Mode=0, the key, and both modes' values (the key reaches either in flight).
            var keyed = Ini(vr with { ColorModeKey = "120:6" });
            Require(keyed.Contains("[Color]\nMode=0\nModeKey=120:6\n") && keyed.Contains("[ColorFix]\n") && keyed.Contains("[ColorEnhanced]\n"), "Off with the key");
            Require(Ini(vr with { ColorMode = ColorMode.Fix, ColorModeKey = "Off" }).Contains("ModeKey=0:0\n"), "key off");
            // [VrFx]: Gaze DoF only with Depth boost's gaze; G vision on its own; every key written.
            var dof = Ini(vr with { DepthBoost = true, GazeDof = true, GazeDofStrength = 0.7, GazeDofPupilMm = 4 });
            Require(dof.Contains("\n[VrFx]\nGazeDof=1\nGazeDofStrength=0.7\nGazeDofMaxArcmin=6\nGazeDofSaccadeRelease=1\nGazeDofSettleMs=120\nGazeDofFadeInMs=250\nGazeDofToleranceD=0.3\nGazeDofFoveaGuardDeg=2\nGazeDofPupilMm=4\n"
                + "GVision=0\nGVisionStrength=1\nGVisionUseGaze=1\nGVisionRedout=1\nGVisionTolerance=7.5\nGVisionMode=0\n\n[Perception]\n") && !dof.Contains("[ColorFix]") && !dof.Contains("\nMode=0\nModeKey"), "Gaze DoF");
            var g = vr with { GVision = true, GVisionMode = GVisionMode.Complement };
            var gIni = Ini(g);
            Require(g.UsesEngineModule && gIni.Contains("PerceptionOnly=1\n") && gIni.Contains("GazeDof=0\n") && gIni.Contains("GVision=1\n") && gIni.Contains("GVisionMode=1\n")
                && gIni.Contains("\n[Color]\nModeKey=0:0\nCheckBoundCache=1\n\n; Gaze DoF"), "G vision alone");
            // The module (loader, payload, ini and Lua hook) is deployed for a visual feature alone, in its Perception-only mode.
            var exe = Make("visual/game/bin/DCS.exe", "fixture"); var runtime = Make("visual/runtime.json", "{\"runtime\":{\"library_path\":\"runtime.dll\"}}"); Make("visual/runtime.dll", "fixture");
            var engine = Path.GetDirectoryName(Make("visual/components/dcsqvcull/DcsQvCull.dll", "loader"))!;
            Make("visual/components/dcsqvcull/DcsQvCullPayload.dll", "payload"); Make("visual/components/dcsqvcull/DcsQvCull.lua", "-- hook");
            var layerDll = Make("visual/components/pupilshift/XR_APILAYER_DCSVR_pupil_shift.dll", "layer");
            var planner = new DeploymentPlanner(new(null, null, null, PupilShiftDll: layerDll, EngineDirectory: engine));
            var inventory = new InventorySnapshot { DcsExecutable = exe, OptionsPath = Make("visual/sg/DCS/Config/options.lua", "options = {\n\t[\"VR\"] = {\n\t\t[\"enable\"] = true,\n\t},\n}\n"), PimaxRuntime = runtime };
            foreach (var (on, index) in new[] { vr with { ColorMode = ColorMode.Enhanced }, vr with { ColorModeKey = "120:6" }, g }.Select((p, i) => (p, i)))
            {
                var plan = planner.Build(on, inventory, Path.Combine(root, "visual/managed-" + index));
                var module = plan.Files.SingleOrDefault(f => f.Path.EndsWith("DcsQvCull.ini"));
                Require(module is not null && plan.Files.Any(f => f.Path.EndsWith(Path.Combine("Hooks", "DcsQvCull.lua"))) && plan.Files.Any(f => f.Path.EndsWith("DcsQvCullPayload.dll")), "the module for a visual feature alone");
                Require(Encoding.Unicode.GetString(module!.Content.AsSpan(2)).ReplaceLineEndings("\n").Contains("PerceptionOnly=1\n"), "in its Perception-only mode");
            }
            foreach (var off in new[] { vr, vr with { Desktop = true, ColorMode = ColorMode.Fix, GVision = true } })
                Require(!planner.Build(off, inventory, Path.Combine(root, "visual/managed-off")).Files.Any(f => f.Path.EndsWith("DcsQvCull.ini")), "no module while nothing visual runs");
        });
        Test("Visual realism: the pupil shift layer publishes the gaze for eye-focus blur and G vision, without Depth boost and without taking DCS's IPD", () =>
        {
            var vr = new VrProfile { QuadViews = QuadProvider.PimaxNative, Gaze = GazeMode.EyeTracked };
            string Pupil(VrProfile p) => ConfigurationWriters.PupilShift(p).ReplaceLineEndings("\n");
            // No gaze needed: the layer's file exactly as before, for every profile that deploys the layer.
            foreach (var p in new[] { vr with { PupilShift = true }, vr with { DepthBoost = true }, vr with { DepthBoost = true, GVision = true, GVisionUseGaze = false }, vr with { PupilShift = true, GazeDof = true, Gaze = GazeMode.Fixed, Runtime = RuntimeKind.VirtualDesktop } })
                Require(!p.UsesGazePublish && !Pupil(p).Contains("PublishGaze") && Pupil(p) == Pupil(p with { GazeDof = false, GVision = false }), "no PublishGaze line while no gaze is needed");
            foreach (var p in new[] { vr with { GazeDof = true }, vr with { GVision = true }, vr with { DepthBoost = true, GazeDof = true }, vr with { PupilShift = true, GVision = true } })
                Require(p.UsesGazePublish && p.UsesPerceptionLayer && Pupil(p).Contains("SimulateGazeYDeg=0\n\n; The gaze for the engine module's eye-focus blur and G vision, also without Depth boost.\nPublishGaze=1\n\n; Depth boost"), "PublishGaze=1");
            Require(!(vr with { GVision = true, GVisionUseGaze = false }).UsesPerceptionLayer && !(vr with { GazeDof = true, Gaze = GazeMode.Fixed, Runtime = RuntimeKind.VirtualDesktop }).UsesPerceptionLayer
                && !(vr with { GVision = true, QuadViews = QuadProvider.None, Runtime = RuntimeKind.VirtualDesktop }).UsesGazePublish && !(vr with { GazeDof = true, Desktop = true }).UsesPerceptionLayer, "no layer when no gaze is needed or there is none");
            Require(ConfigurationWriters.DcsQvCull(vr with { GazeDof = true }).ReplaceLineEndings("\n").Contains("[VrFx]\nGazeDof=1\n"), "GazeDof=1 without Depth boost");
            // Eye-focus blur alone: the engine module and the layer (Pupil shift and Depth boost off, PublishGaze on); DCS's
            // custom IPD stays DCS's, since the layer moves nothing.
            var exe = Make("publish/game/bin/DCS.exe", "fixture"); var runtime = Make("publish/runtime.json", "{\"runtime\":{\"library_path\":\"runtime.dll\"}}"); Make("publish/runtime.dll", "fixture");
            var engine = Path.GetDirectoryName(Make("publish/components/dcsqvcull/DcsQvCull.dll", "loader"))!;
            Make("publish/components/dcsqvcull/DcsQvCullPayload.dll", "payload"); Make("publish/components/dcsqvcull/DcsQvCull.lua", "-- hook");
            var planner = new DeploymentPlanner(new(null, null, null, PupilShiftDll: Make("publish/components/pupilshift/XR_APILAYER_DCSVR_pupil_shift.dll", "layer"), EngineDirectory: engine));
            var custom = Make("publish/sg/DCS/Config/options.lua", "options = {\n\t[\"VR\"] = {\n\t\t[\"custom_IPD\"] = \"64\",\n\t\t[\"custom_IPD_enable\"] = true,\n\t\t[\"enable\"] = true,\n\t},\n}\n");
            var inventory = new InventorySnapshot { DcsExecutable = exe, OptionsPath = custom, PimaxRuntime = runtime };
            var on = vr with { GazeDof = true, EyeDistance = EyeDistanceSource.DcsCustom };
            var plan = planner.Build(on, inventory, Path.Combine(root, "publish/managed"));
            var layerIni = Encoding.UTF8.GetString(plan.Files.Single(f => f.Path.EndsWith("PupilShift.ini")).Content).ReplaceLineEndings("\n");
            Require(plan.LaunchEnvironment["XR_ENABLE_API_LAYERS"].Split(';')[0] == "XR_APILAYER_DCSVR_pupil_shift" && plan.Files.Any(f => f.Path.EndsWith("DcsQvCull.ini")), "layer and module deployed");
            Require(layerIni.Contains("[PupilShift]\nEnabled=0\n") && layerIni.Contains("PublishGaze=1\n") && layerIni.Contains("[DepthBoost]\nEnabled=0\n") && layerIni.Contains("Ipd=0\n"), "the layer only publishes the gaze");
            Require(!(plan.Files.SingleOrDefault(f => f.Path.EndsWith("options.lua"))?.LuaChanges ?? []).Any(c => c.Path.StartsWith("VR.custom_IPD")), "DCS's custom IPD left alone");
            var withPupil = planner.Build(on with { PupilShift = true }, inventory, Path.Combine(root, "publish/managed-pupil"));
            Require((withPupil.Files.Single(f => f.Path.EndsWith("options.lua")).LuaChanges ?? []).Any(c => c.Path == "VR.custom_IPD_enable" && c.InstalledRaw == "false"), "with Pupil shift the layer still takes over DCS's IPD");
            Require(!planner.Build(vr with { GVision = true, GVisionUseGaze = false }, inventory, Path.Combine(root, "publish/managed-g")).Files.Any(f => f.Path.Contains("pupilshift")), "G vision straight ahead needs no layer");
        });
        Test("Visual realism: an older profile loads unchanged, the settings round-trip, and out-of-range values are refused", () =>
        {
            // A profile saved before Visual realism: everything off, the module's defaults, the same ini.
            var old = JsonData.Deserialize<VrProfile>("{\"engineOptimizations\":true,\"focusDlssPreset\":11}");
            Require(old is { ColorMode: ColorMode.Off, ColorModeKey: "Off", NightVision: true, Glare: true, GazeDof: false, GVision: false, GVisionMode: GVisionMode.Auto, ColorEnhancedSaturation: 1.15, GazeDofSettleMs: 120, GVisionTolerance: 7.5 }, "old profile: off, module defaults");
            Require(ConfigurationWriters.DcsQvCull(old) == ConfigurationWriters.DcsQvCull(new VrProfile { EngineOptimizations = true, FocusDlssPreset = 11 }), "old profile: the same ini");
            var set = new VrProfile { ColorMode = ColorMode.Enhanced, ColorModeKey = "120:6", GVision = true, GVisionMode = GVisionMode.Full, GazeDof = true, GlareRadius = 7 };
            var json = JsonData.Serialize(set);
            Require(json.Contains("\"colorMode\": \"Enhanced\"") && json.Contains("\"gVisionMode\": \"Full\"") && JsonData.Deserialize<VrProfile>(json) == set, "round trip, enums as text");
            var vr = new VrProfile { QuadViews = QuadProvider.PimaxNative, Gaze = GazeMode.EyeTracked };
            bool Refused(VrProfile p, string code) => ProfileValidation.Validate(p).Any(i => i.Code == code && i.Severity == IssueSeverity.Error);
            Require(!ProfileValidation.Validate(vr with { ColorMode = ColorMode.Enhanced, GVision = true, DepthBoost = true, GazeDof = true }).Any(i => i.Code.StartsWith("visual-") || i.Code.StartsWith("color-") || i.Code == "hotkey-conflict"), "the defaults are valid");
            Require(Refused(vr with { ColorFixSaturation = 2 }, "visual-colorFixSaturation") && Refused(vr with { ColorEnhancedExposureEv = -3 }, "visual-colorEnhancedExposureEv")
                && Refused(vr with { ColorEnhancedAdaptDark = 31 }, "visual-colorEnhancedAdaptDark") && Refused(vr with { NightVisionStrength = double.NaN }, "visual-nightVisionStrength")
                && Refused(vr with { GlareRadius = 0.5 }, "visual-glareRadius") && Refused(vr with { GlareThresholdEv = 9 }, "visual-glareThresholdEv")
                && Refused(vr with { GazeDofSettleMs = 600 }, "visual-gazeDofSettleMs") && Refused(vr with { GazeDofFadeInMs = 20 }, "visual-gazeDofFadeInMs")
                && Refused(vr with { GVisionTolerance = 11 }, "visual-gVisionTolerance") && Refused(vr with { ColorMode = (ColorMode)5 }, "visual-colorMode")
                && Refused(vr with { GVisionMode = (GVisionMode)3 }, "visual-gVisionMode"), "out of range");
            Require(Refused(vr with { NightVisionScotopic = 0.1, NightVisionPhotopic = 0.3 }, "visual-nightVisionPhotopic") && !Refused(vr with { NightVisionScotopic = 0.1, NightVisionPhotopic = 0.4 }, "visual-nightVisionPhotopic"), "daylight at least 4 times night");
            Require(Refused(vr with { GazeDofPupilMm = 1 }, "visual-gazeDofPupilMm") && Refused(vr with { GazeDofPupilMm = 9 }, "visual-gazeDofPupilMm")
                && !Refused(vr with { GazeDofPupilMm = 0 }, "visual-gazeDofPupilMm") && !Refused(vr with { GazeDofPupilMm = 6.5 }, "visual-gazeDofPupilMm"), "pupil 0 (automatic) or 2-8 mm");
            // Gaze DoF without Depth boost's gaze: said, not refused.
            Require(ProfileValidation.Validate(vr with { GazeDof = true, Gaze = GazeMode.Fixed, Runtime = RuntimeKind.VirtualDesktop }).Any(i => i.Code == "visual-gaze" && i.Severity == IssueSeverity.Warning)
                && ProfileValidation.Validate(vr with { GazeDof = true, QuadViews = QuadProvider.None, Runtime = RuntimeKind.VirtualDesktop }).Any(i => i.Code == "visual-gaze")
                && !ProfileValidation.Validate(vr with { GazeDof = true, Gaze = GazeMode.Fixed }).Any(i => i.Code == "visual-gaze")
                && !ProfileValidation.Validate(vr with { GazeDof = true }).Any(i => i.Code == "visual-gaze"), "Gaze DoF needs an eye-tracked focus, not Depth boost");
            // The color mode key: a key of its own, never the engine module's.
            Require(ProfileValidation.Validate(vr with { ColorModeKey = "121:6", DepthBoost = true }).Any(i => i.Code == "hotkey-conflict" && i.Message.StartsWith("The color mode key")), "not Depth boost's key");
            Require(Refused(vr with { ColorModeKey = "123:3", EngineOptimizations = true }, "color-hotkey") && Refused(vr with { ColorModeKey = "nonsense" }, "color-hotkey"), "reserved or unreadable keys");
            Require(!ProfileValidation.Validate(vr with { ColorModeKey = "120:6" }).Any(i => i.Code.StartsWith("color-hotkey") || i.Code == "hotkey-conflict"), "Alt+Shift+F9 is free");
        });
        Test("The Pupil shift page reads Depth boost's transition: selected, the switch, the predict: line's steps, fallback", () =>
        {
            var folder = Path.Combine(root, "depth-transition-status"); Directory.CreateDirectory(folder);
            File.WriteAllText(Path.Combine(folder, PupilShiftStatus.LayerDll), "layer");
            var log = Path.Combine(folder, PupilShiftStatus.LogName);
            const string settings = "10:00:00.100 depth settings: enabled=1 mode=realistic max_scale=1.25 far=150..400m near=1.50m up=5.0mm/s down=40.0mm/s saccade_step=4.0mm recover=800ms hold=500ms pvr=1 key=121:6 transition=gradual transition_key=120:6 predict min=8.0deg max_step=12.0mm disparity=0.40deg lead=0.50frames poll=500Hz";
            const string depth = "10:00:02.000 depth: on source=depth vergence=vergence fixation=far distance 500.00 m [480.00..520.00] scale 1.200 [1.000..1.200] target 1.250; frames=45 near=0 far=45 unknown=0 no_gaze=0 boosted=40 saccades=1 rejected=4; scene mode=realistic fresh=40 stale=2 moved=1 absent=0 shares near 0.02 far 0.97 ring 0.10/0.85 far_median 500.0 m edge=0 ambiguous=3 vetoes=0 depth_over_vergence=0 changes=1 landing_steps=0; pvr valid=45 invalid=0 eye_invalid=0 convergence 0.00 m; IPD base 64.0 mm, render 76.8 mm";
            const string predict = "10:00:02.000 predict: transition=predictive in effect samples=500 rate 500 Hz saccades=3 dropped=0 predicted=3 steps=2 mean_step 8.44 mm confirmed=1 contradicted=1 expired=0 skipped short=1 no_grid=0 edge=0 ambiguous=0 outside=0 late=0 same=0; gain 1.02; grid fresh=45 stale=0";
            File.WriteAllText(log, settings + "\n" + depth + "\n");
            Require(PupilShiftStatus.Read(folder, true).Depth is { Transition: "gradual", TransitionHotkey: "120:6", Predictive: null }, "gradual from the settings line");
            File.WriteAllText(log, settings + "\n10:00:01.000 hotkey: transition predictive\n" + depth + "\n" + predict + "\n" + predict + "\n");
            var status = PupilShiftStatus.Read(folder, true).Depth;
            Require(status is { Transition: "predictive", PredictiveSteps: 4, PredictiveConfirmed: 2, PredictiveContradicted: 2, PredictiveSaccades: 6,
                Predictive: { InEffect: true, Steps: 2, MeanStepMm: 8.44, Short: 1, Confirmed: 1 } }, "the switch selected predictive; its steps counted");
            File.WriteAllText(log, settings.Replace("transition=gradual", "transition=predictive") + "\n" + depth + "\n" +
                "10:00:02.000 predict: transition=predictive fallback gradual: no usable Pimax PVR client (per-eye gaze) samples=0 rate 0 Hz saccades=0 dropped=0 predicted=0 steps=0 mean_step 0.00 mm confirmed=0 contradicted=0 expired=0 skipped short=0 no_grid=0 edge=0 ambiguous=0 outside=0 late=0 same=0; gain 1.00; grid fresh=0 stale=0\n");
            Require(PupilShiftStatus.Read(folder, true).Depth is { Transition: "predictive", Predictive: { InEffect: false, Reason: "no usable Pimax PVR client (per-eye gaze)" } }, "fallback and why");
            // An older log without the transition: none shown.
            File.WriteAllText(log, "10:00:00.100 depth settings: enabled=1 max_scale=1.40 near=1.50m up=5.0mm/s down=40.0mm/s saccade_step=4.0mm recover=800ms hold=500ms key=121:6\n" + depth + "\n");
            Require(PupilShiftStatus.Read(folder, true).Depth is { Transition: null, Hotkey: "121:6" }, "older log");
        });
        Test("The Pupil shift page reads Depth boost from the layer's log: working, probing, no depth, switched off, Pupil shift off", () =>
        {
            var folder = Path.Combine(root, "depth-status"); Directory.CreateDirectory(folder);
            File.WriteAllText(Path.Combine(folder, PupilShiftStatus.LayerDll), "layer");
            var log = Path.Combine(folder, PupilShiftStatus.LogName);
            string Depth(string state, string source, string fixation, double scale, double max, int near, int far, int boosted) => string.Create(System.Globalization.CultureInfo.InvariantCulture,
                $"depth: {state} source={source} fixation={fixation} distance 25.00 m [0.70..999.00] scale {scale:0.000} [1.000..{max:0.000}] target {max:0.000}; frames=90 near={near} far={far} unknown=0 no_gaze=0 boosted={boosted} saccades=2 rejected=9; IPD base 64.0 mm, render {64 * scale:0.0} mm");
            File.WriteAllText(log, string.Join("\n",
                "10:00:00.000 XR_APILAYER_DCSVR_pupil_shift loaded",
                "10:00:00.100 settings: enabled=0 eye_radius=10.5mm virtual_image=1.50m max_gaze=35deg simulate=0 (0.0, 0.0) toggle=121:5 ipd=64.0mm",
                "10:00:00.100 depth settings: enabled=1 max_scale=1.40 near=1.50m up=5.0mm/s down=40.0mm/s saccade_step=4.0mm recover=800ms hold=500ms key=121:6",
                "10:00:01.000 end_frame: restored 4 projection views",
                "10:00:02.000 stats: frames=90 shifted=0 (pupil shift disabled); runtime left eye vs head x[-32.75..-32.75] mm; cant 6.0 deg, runtime IPD 65.5 mm, rendered IPD 64.0 mm",
                Depth("on", "probing", "near", 1, 1, 90, 0, 0),
                "10:00:03.000 stats: frames=90 shifted=0 (pupil shift disabled); runtime left eye vs head x[-32.75..-32.75] mm; cant 6.0 deg, runtime IPD 65.5 mm, rendered IPD 70.0 mm",
                Depth("on", "vergence", "far", 1.25, 1.25, 0, 90, 80)) + "\n");
            var status = PupilShiftStatus.Read(folder, false);
            Require(status.State == "disabled" && status.Hotkey == "121:5", "Pupil shift off, the layer runs for Depth boost");
            Require(status.Depth is { State: "working", SessionMaxScale: 1.25, Seconds: 2, Hotkey: "121:6" } d && Math.Abs(d.SecondsBoosted - 80.0 / 90) < 1e-9 && d.SecondsNear == 1 && d.Last is { RenderIpdMm: 80.0, Source: "vergence", Fixation: "far" }, "working");
            File.AppendAllText(log, Depth("off (switch)", "vergence", "far", 1, 1.25, 0, 90, 0) + "\n");
            Require(PupilShiftStatus.Read(folder, true).Depth?.State == "off", "switched off");
            File.WriteAllText(log, "10:00:00.100 depth settings: enabled=1 max_scale=1.40 near=1.50m up=5.0mm/s down=40.0mm/s saccade_step=4.0mm recover=800ms hold=500ms key=121:6\n" + Depth("on", "constant", "near", 1, 1, 90, 0, 0) + "\n");
            Require(PupilShiftStatus.Read(folder, true).Depth?.State == "no-depth", "one shared gaze: no depth");
            File.WriteAllText(log, "10:00:00.100 depth settings: enabled=1 max_scale=1.40 near=1.50m up=5.0mm/s down=40.0mm/s saccade_step=4.0mm recover=800ms hold=500ms key=121:6\n" + Depth("on", "probing", "far", 1, 1, 0, 90, 0) + "\n");
            Require(PupilShiftStatus.Read(folder, true).Depth?.State == "probing", "waiting for both distances");
            // The path the layer names (pupil_shift_layer.cpp "depth: path ..."): waiting for the engine's dual camera holds ×1,
            // and says why; the dual camera stopped by its key, a health check or the option says that instead; back on: working.
            const string settingsLine = "10:00:00.100 depth settings: enabled=1 max_scale=1.40 near=1.50m up=5.0mm/s down=40.0mm/s saccade_step=4.0mm recover=800ms hold=500ms key=121:6\n";
            const string waitingPath = "10:00:00.200 depth: path waiting for the engine's dual camera: x1 (slides back at DualCameraMmPerS)\n";
            const string dualPath = "10:00:01.000 depth: engine dual camera acknowledged: one world scale, changed at most 20 mm/s\n10:00:01.000 depth: path dual camera (the engine keeps the cockpit at the true eye distance)\n";
            File.WriteAllText(log, settingsLine + waitingPath + Depth("on", "vergence", "far", 1, 1, 0, 90, 0) + "\n");
            Require(PupilShiftStatus.Read(folder, true).Depth is { State: "no-engine", Path: "waiting" } waiting
                && waiting.Summary == "Depth boost is waiting for DCS Control's module in DCS to start. Until then depth is normal.", "waiting for the engine");
            File.WriteAllText(log, settingsLine + waitingPath + dualPath + Depth("on", "vergence", "far", 1.25, 1.25, 0, 90, 80) + "\n");
            Require(PupilShiftStatus.Read(folder, true).Depth is { State: "working", Path: "dual", EngineEvent: "acknowledged" }, "the dual camera: working");
            File.AppendAllText(log, "10:00:05.000 depth: engine dual camera stopped (pause key, health or option off): x1 at once, the engine draws the cockpit at the boosted eye\n"
                + waitingPath + Depth("on", "vergence", "far", 1, 1.25, 0, 90, 0) + "\n");
            Require(PupilShiftStatus.Read(folder, true).Depth is { State: "engine-stopped", EngineEvent: "stopped" } stopped && stopped.Summary == "Depth boost is paused, so depth is normal. Its in-flight key, a safety check or the setting turned it off.", "stopped by the engine");
            File.AppendAllText(log, dualPath + Depth("on", "vergence", "far", 1.2, 1.25, 0, 90, 80) + "\n");
            Require(PupilShiftStatus.Read(folder, true).Depth?.State == "working", "acknowledged again: working");
            File.WriteAllText(log, settingsLine + "10:00:00.200 depth: path legacy (Legacy=1: gaze-driven, the cockpit returns to x1 in saccades)\n" + Depth("on", "vergence", "far", 1.25, 1.25, 0, 90, 80) + "\n");
            Require(PupilShiftStatus.Read(folder, true).Depth is { State: "working", Path: "legacy" }, "legacy path: not waiting");
            // Pupil shift alone: no Depth boost section on the page.
            File.WriteAllText(log, "10:00:00.100 settings: enabled=1 eye_radius=10.5mm virtual_image=1.50m max_gaze=35deg simulate=0 (0.0, 0.0) toggle=121:5 ipd=0.0mm\n10:00:00.100 depth settings: enabled=0 max_scale=1.40 near=1.50m up=5.0mm/s down=40.0mm/s saccade_step=4.0mm recover=800ms hold=500ms key=121:6\n");
            Require(PupilShiftStatus.Read(folder, true) is { Depth: null, Hotkey: "121:5", State: "waiting" }, "Depth boost not on in the layer: no section");
        });
        Test("The Pupil shift page reads Depth boost's scene depth line: source, vergence, mode, edges, vetoes; Realistic without the scene depth", () =>
        {
            var folder = Path.Combine(root, "depth-scene-status"); Directory.CreateDirectory(folder);
            File.WriteAllText(Path.Combine(folder, PupilShiftStatus.LayerDll), "layer");
            var log = Path.Combine(folder, PupilShiftStatus.LogName);
            const string settings = "10:00:00.100 depth settings: enabled=1 mode=realistic max_scale=1.25 far=150..400m near=1.50m up=5.0mm/s down=40.0mm/s saccade_step=4.0mm recover=800ms hold=500ms pvr=1 key=121:6";
            string Line(string source, string vergence, string mode, double scale, int fresh, int edge, int vetoes) => string.Create(System.Globalization.CultureInfo.InvariantCulture,
                $"10:00:02.000 depth: on source={source} vergence={vergence} fixation=far distance 500.00 m [480.00..520.00] scale {scale:0.000} [1.000..{scale:0.000}] target 1.250; frames=90 near=0 far=90 unknown=0 no_gaze=0 boosted=80 saccades=1 rejected=4; scene mode={mode} fresh={fresh} stale=2 moved=1 absent=0 shares near 0.02 far 0.97 ring 0.10/0.85 far_median 500.0 m edge={edge} ambiguous=3 vetoes={vetoes} depth_over_vergence=0 changes=1 landing_steps=0; pvr valid=88 invalid=2 eye_invalid=1 convergence 0.00 m; IPD base 64.0 mm, render {64 * scale:0.0} mm");
            File.WriteAllText(log, settings + "\n" + Line("depth", "vergence", "realistic", 1.2, 88, 5, 2) + "\n");
            var status = PupilShiftStatus.Read(folder, true);
            Require(status.Depth is { State: "working", Last: { Source: "depth", Vergence: "vergence", Mode: "realistic", SceneFresh: 88, EdgeFrames: 5, Vetoes: 2, RenderIpdMm: 76.8 } } d
                && d.Summary.Contains("scene depth"), status.Depth?.State + " " + status.Depth?.Summary);
            // Realistic on the vergence alone (no engine module): normal depth, and the page says why.
            File.WriteAllText(log, settings + "\n" + Line("vergence", "vergence", "realistic", 1.0, 0, 0, 0) + "\n");
            Require(PupilShiftStatus.Read(folder, true).Depth is { State: "no-scene" } ns && ns.Summary.Contains("Engine Optimizations"), "Realistic without the scene depth");
            // Enhanced on the vergence alone works as before.
            File.WriteAllText(log, settings + "\n" + Line("vergence", "vergence", "enhanced", 1.3, 0, 0, 0) + "\n");
            Require(PupilShiftStatus.Read(folder, true).Depth?.State == "working", "Enhanced on vergence");
            // Neither source: the vergence's state decides (one shared gaze, or still probing).
            File.WriteAllText(log, settings + "\n" + Line("none", "constant", "enhanced", 1.0, 0, 0, 0) + "\n");
            Require(PupilShiftStatus.Read(folder, true).Depth?.State == "no-depth", "no source, one shared gaze");
            File.WriteAllText(log, settings + "\n" + Line("none", "probing", "enhanced", 1.0, 0, 0, 0) + "\n");
            Require(PupilShiftStatus.Read(folder, true).Depth?.State == "probing", "no source, probing");
            // After the flight the whole flight counts: the scene depth boosted, so it worked.
            File.WriteAllText(log, settings + "\n" + Line("depth", "probing", "realistic", 1.25, 90, 0, 0) + "\n" + Line("none", "probing", "realistic", 1.0, 0, 0, 0) + "\n");
            Require(PupilShiftStatus.Read(folder, false).Depth is { State: "working", SessionMaxScale: 1.25 }, "worked after the flight");
        });
        Test("The Pupil shift page reads the layer's log: working, no gaze, switched off, not installed", () =>
        {
            var folder = Path.Combine(root, "pupil-status"); Directory.CreateDirectory(folder);
            Require(PupilShiftStatus.Read(folder, false).State == "not-installed" && PupilShiftStatus.Read(null, true).State == "not-installed");
            File.WriteAllText(Path.Combine(folder, PupilShiftStatus.LayerDll), "layer");
            Require(PupilShiftStatus.Read(folder, false).State == "waiting");
            var log = Path.Combine(folder, PupilShiftStatus.LogName);
            File.WriteAllText(log, string.Join("\n",
                "10:00:00.000 XR_APILAYER_DCSVR_pupil_shift loaded",
                "10:00:00.100 settings: enabled=1 eye_radius=10.5mm virtual_image=1.50m max_gaze=35deg simulate=0 (0.0, 0.0) toggle=121:5",
                "10:00:01.000 end_frame: restored 4 projection views",
                "10:00:02.000 stats: frames=90 shifted=90 restored=360 gaze x[-12.4..18.0] y[-6.0..4.1] deg, max shift 3.21 mm; runtime left eye vs head x[-31.20..-31.20] z[0.00..0.00] mm",
                "10:00:03.000 stats: frames=90 shifted=90 restored=360 gaze x[-20.0..5.0] y[-2.0..9.5] deg, max shift 3.80 mm; runtime left eye vs head x[-31.20..-31.20] z[0.00..0.00] mm") + "\n");
            var working = PupilShiftStatus.Read(folder, false);
            Require(working.State == "working" && working.SessionGazeX == new PupilRange(-20, 18) && working.SessionGazeY == new PupilRange(-6, 9.5) && working.SessionMaxShiftMm == 3.8, "session ranges");
            Require(working.SecondsWithGaze == 2 && working.Seconds == 2 && working.RestoredViews == 360 && working.Hotkey == "121:5" && working.Warnings.Count == 0 && !working.Live);
            File.AppendAllText(log, "10:00:04.000 stats: frames=90 shifted=0 (no gaze source); runtime left eye vs head x[-31.20..-31.20] mm\n");
            Require(PupilShiftStatus.Read(folder, true).State == "no-gaze" && PupilShiftStatus.Read(folder, false) is { State: "working", Live: false }, "live: the last second; after the flight: the whole flight");
            // The bundled Quad Views says there is no real gaze (its fixed focus): no pupil moves, the gaze source ends the line.
            File.AppendAllText(log, "10:00:04.500 stats: frames=90 shifted=0 (no valid gaze); runtime left eye vs head x[-31.20..-31.20] mm; cant 6.0 deg, runtime IPD 65.5 mm, rendered IPD 64.0 mm; gaze source=none (qv 0, focus 0, simulated 0, none 90; qv invalid 90, saccade 0)\n");
            Require(PupilShiftStatus.Read(folder, true) is { State: "no-gaze", Last: { Shifted: 0, RenderedIpdMm: 64.0 } }, "Quad Views without a valid gaze: no gaze, rendered IPD read before the gaze source");
            File.AppendAllText(log, "10:00:05.000 stats: frames=90 shifted=0 (correction off); runtime left eye vs head x[-31.20..-31.20] mm\n");
            Require(PupilShiftStatus.Read(folder, true).State == "off");
            // A runtime that already moves the eye with the gaze would get the correction twice.
            File.AppendAllText(log, "10:00:06.000 stats: frames=90 shifted=90 restored=360 gaze x[-1.0..1.0] y[0.0..0.0] deg, max shift 0.20 mm; runtime left eye vs head x[-33.00..-30.00] z[0.00..0.00] mm\n");
            Require(PupilShiftStatus.Read(folder, false).Warnings.Any(w => w == "Your headset software already corrects for pupil movement. Turn Pupil shift off, and please send a diagnostic package."));
        });
        Test("0.7: frame generation's cockpit exports and Far depth with Engine Optimizations off install the module in Perception-only mode", () =>
        {
            var fg = new VrProfile { FrameGen = FrameGeneration.Nvidia, QuadViews = QuadProvider.QuadViewsFoveated };
            var ini = ConfigurationWriters.DcsQvCull(fg).ReplaceLineEndings("\n");
            Require(fg.UsesEngineModule && !fg.EngineModuleRequired && ini.Contains("PerceptionOnly=1\n") && ini.Contains("\nCockpitMaskExport=1\n") && ini.Contains("\nCockpitDepthExport=1\n") && ini.Contains("\nCockpitMotionExport=1\n")
                && ini.Contains("\nSymbologyExport=1\n; Without Sharp HUD") && ini.Contains("\nSymbologyHelmetOnly=1\n") && ini.Contains("\nFarDepthExport=0\n") && ini.Contains("\nCockpitTrueIpd=0\n"),
                "frame generation alone: the three exports and the helmet's symbology (GitHub #64), nothing else");
            var far = ConfigurationWriters.DcsQvCull(fg with { FrameGen = FrameGeneration.Off, FarDepth = true }).ReplaceLineEndings("\n");
            Require((fg with { FrameGen = FrameGeneration.Off, FarDepth = true }).UsesEngineModule && far.Contains("PerceptionOnly=1\n") && far.Contains("\nFarDepthExport=1\n") && far.Contains("\nCockpitMaskExport=0\n"), "Far depth alone: its export only");
            Require(!(fg with { Desktop = true }).UsesEngineModule && !new VrProfile { EvenLightsCity = false, EvenLightsStars = false, EvenLightsSun = false }.UsesEngineModule && !(fg with { FrameGen = FrameGeneration.Off, EvenLightsCity = false, EvenLightsStars = false, EvenLightsSun = false }).UsesEngineModule, "not for a desktop flight or with everything off");
            // The exports and their switch apply at the next start (not live keys); the engine parts stay out of live mode with the engine off.
            Require(!LiveSettings.IsLiveKey(LiveSettings.EngineFile, "Perception.CockpitMaskExport", "0", "1") && !LiveSettings.IsLiveKey(LiveSettings.EngineFile, "Perception.SymbologyExport", "0", "1")
                && !LiveSettings.IsLiveKey(LiveSettings.EngineFile, "Perception.FarDepthExport", "0", "1") && !LiveSettings.IsLiveKey(LiveSettings.EngineFile, "General.PerceptionOnly", "0", "1"), "exports: at the next start");
        });
        Test("Far depth is off by default and switches the engine's depth export and Quad Views' pass together", () =>
        {
            var off = new VrProfile { QuadViews = QuadProvider.QuadViewsFoveated, EngineOptimizations = true };
            Require(!off.FarDepth && !off.UsesFarDepth, "off by default");
            Require(ConfigurationWriters.DcsQvCull(off).ReplaceLineEndings("\n").Contains("FarDepthExport=0\n") && ConfigurationWriters.QuadViews(off).ReplaceLineEndings("\n").Contains("dcsvr_far_depth=0\n"), "both off");
            var on = off with { FarDepth = true, FarDepthPreset = FarDepthPreset.Strong };
            // The HUD found in the HDR image (F-16: HUD after DLSS) and the image before the overlays: the module's defaults (hdr, 1).
            Require(!ConfigurationWriters.DcsQvCull(on).Contains("FarDepthCoverageMode") && !ConfigurationWriters.DcsQvCull(on).Contains("FarDepthPreOverlay"), "the HUD found in the HDR image (F-16: HUD after DLSS)");
            Require(ConfigurationWriters.DcsQvCull(on).ReplaceLineEndings("\n").Contains("FarDepthExport=1\n") &&ConfigurationWriters.QuadViews(on).ReplaceLineEndings("\n").Contains("dcsvr_far_depth=1\ndcsvr_far_depth_preset=strong\n") && !ConfigurationWriters.QuadViews(on).Contains("allow_unmasked", StringComparison.Ordinal), "both on, with the preset and the HUD kept out");
            // 0.7: with the engine off the module runs for it in its Perception-only mode (it exports the depth there too).
            var po = on with { EngineOptimizations = false };
            var poIni = ConfigurationWriters.DcsQvCull(po).ReplaceLineEndings("\n");
            Require(po.UsesFarDepth && po.UsesEngineModule && poIni.Contains("PerceptionOnly=1\n") && poIni.Contains("\nFarDepthExport=1\n") && ConfigurationWriters.QuadViews(po).ReplaceLineEndings("\n").Contains("dcsvr_far_depth=1\n")
                && !ProfileValidation.Validate(po).Any(i => i.Code == "far-depth-needs"), "Engine Optimizations off: Far depth runs, the module in Perception-only mode");
            Require(!(on with { QuadViews = QuadProvider.PimaxNative }).UsesFarDepth && ProfileValidation.Validate(on with { QuadViews = QuadProvider.PimaxNative }).Any(i => i.Code == "far-depth-needs"), "needs the bundled Quad Views");
            Require(ConfigurationWriters.QuadViews(on).ReplaceLineEndings("\n").Contains("dcsvr_far_depth_toggle=119:6\n") && ConfigurationWriters.QuadViews(off).ReplaceLineEndings("\n").Contains("dcsvr_far_depth_toggle=0:0\n"), "its in-flight switch, Alt+Shift+F8");
            Require(ProfileValidation.Validate(on with { FarDepthToggleKey = NeuralHotkeys.EngineDefault }).Any(i => i.Code == "hotkey-conflict"), "the switch needs a key of its own");
            // The module's test suite starts on Ctrl+Alt+F11 with Shift held too, and from any in-flight key.
            Require(ProfileValidation.Validate(on with { FarDepthToggleKey = "122:7" }).Any(i => i.Code == "far-depth-hotkey" && i.Severity == IssueSeverity.Error), "Ctrl+Alt+Shift+F11 is the suite's");
            Require(ProfileValidation.Validate(on with { NeuralRendering = true, NeuralToggleKey = "122:3" }).Any(i => i.Code == "neural-hotkey" && i.Severity == IssueSeverity.Error), "the DLSS 5 key too");
            Require(!ProfileValidation.Validate(on with { NeuralRendering = true, NeuralToggleKey = "122:3", EngineOptimizations = false }).Any(i => i.Code == "neural-hotkey" && i.Message.Contains("reserved by Engine Optimizations")), "only while the module runs");
            // options.lua outside Saved Games\DCS*\Config: a warning, since DCS never reads it there.
            Require(ProfileValidation.IsSavedGamesOptions(@"C:\Games\Saved Games\DCS.openbeta\Config\options.lua") && !ProfileValidation.IsSavedGamesOptions(@"D:\options.lua") && !ProfileValidation.IsSavedGamesOptions(@"D:\backup\options.lua"), "Saved Games location");
            Require(ProfileValidation.Validate(new VrProfile(), new InventorySnapshot { OptionsPath = @"D:\backup\options.lua" }).Any(i => i.Code == "options-location" && i.Severity == IssueSeverity.Warning), "warned");
        });
        Test("Checks warn that Far depth does not work while DCS uses MSAA (GitHub #53)", () =>
        {
            var on = new VrProfile { QuadViews = QuadProvider.QuadViewsFoveated, EngineOptimizations = true, FarDepth = true };
            Require(on.UsesFarDepth, "Far depth runs");
            // The settings read from options.lua the way the inventory reads them (graphics.AA, graphics.MSAA).
            InventorySnapshot Lua(string graphics)
            {
                var lua = new LuaOptions("options = {\n\t[\"graphics\"] = {\n" + graphics + "\t},\n}\n"); var settings = new Dictionary<string, string>();
                foreach (var key in new[] { "graphics.AA", "graphics.MSAA", "graphics.Upscaling" })
                    if (lua.Get(key.Split('.')) is { } raw) settings[key] = raw;
                return new() { OptionsPath = @"C:\Games\Saved Games\DCS\Config\options.lua", DcsSettings = settings };
            }
            bool Warned(VrProfile p, InventorySnapshot inv) => ProfileValidation.Validate(p, inv).Any(i => i.Code == "dcs-msaa" && i.Severity == IssueSeverity.Warning && i.Message.Contains("MSAA"));
            var msaa = Lua("\t\t[\"AA\"] = \"MSAA\",\n\t\t[\"MSAA\"] = 2,\n\t\t[\"Upscaling\"] = \"OFF\",\n");
            Require(ProfileValidation.DcsUsesMsaa(msaa) == true && Warned(on, msaa), "AA = MSAA with MSAA 2 (the #53 options.lua): warned");
            Require(Warned(on, Lua("\t\t[\"MSAA\"] = 1,\n")), "the older layout without AA: MSAA above 0 warned");
            foreach (var (graphics, why) in new[] { ("\t\t[\"AA\"] = \"DLAA\",\n\t\t[\"MSAA\"] = 2,\n", "DLAA (MSAA count left over)"), ("\t\t[\"AA\"] = \"MSAA\",\n\t\t[\"MSAA\"] = 0,\n", "MSAA 0"),
                ("\t\t[\"AA\"] = \"OFF\",\n\t\t[\"MSAA\"] = 2,\n\t\t[\"Upscaling\"] = \"DLSS\",\n", "DLSS"), ("\t\t[\"MSAA\"] = 0,\n", "older layout, MSAA 0"), ("", "options.lua does not say") })
                Require(!Warned(on, Lua(graphics)), "no warning: " + why);
            Require(ProfileValidation.DcsUsesMsaa(Lua("")) is null, "unknown when options.lua does not say");
            Require(!Warned(on with { FarDepth = false }, msaa) && !Warned(on with { Desktop = true }, msaa) && !Warned(on with { QuadViews = QuadProvider.PimaxNative }, msaa), "Far depth off (or not running): no warning");
            // One warning for every affected part of the profile (the engine's MSAA limits), none for a profile without them.
            string Msg(VrProfile p) => ProfileValidation.MsaaWarning(p) ?? "";
            var bare = on with { FarDepth = false };
            Require(ProfileValidation.MsaaWarning(bare) is null && ProfileValidation.MsaaWarning(new VrProfile()) is null, "nothing affected: no text");
            Require(Msg(on) == "Far depth doesn't work with MSAA. In DCS, set Anti-aliasing to DLAA, DLSS or off.", "Far depth alone: " + Msg(on));
            var color = bare with { ColorMode = ColorMode.Enhanced };
            Require(color.UsesColorMode && Msg(color) == "Color modes don't work with MSAA. In DCS, set Anti-aliasing to DLAA, DLSS or off." && Warned(color, msaa), "color modes alone: " + Msg(color));
            var gv = bare with { GVision = true };
            Require(gv.UsesGVision && Msg(gv).StartsWith("G vision doesn't work with MSAA.", StringComparison.Ordinal), "G vision: " + Msg(gv));
            var three = on with { ColorMode = ColorMode.Fix, GVision = true };
            Require(Msg(three).StartsWith("Far depth, color modes and G vision don't work with MSAA.", StringComparison.Ordinal), "several in one sentence: " + Msg(three));
            var boost = ProfilePresets.All.Select(p => p with { Desktop = false, DepthBoost = true, FarDepth = false, ColorMode = ColorMode.Off, ColorModeKey = "0:0", GazeDof = false, GVision = false }).FirstOrDefault(p => p.UsesDepthBoost);
            if (boost is not null)
            {
                Require(Msg(boost) == "With MSAA, Depth boost lights the world outside from your real eye position, so its shading can be slightly off. In DCS, set Anti-aliasing to DLAA, DLSS or off." && Warned(boost, msaa), "Depth boost alone (partial): " + Msg(boost));
                var dof = boost with { GazeDof = true };
                if (dof.UsesGazeDof) Require(Msg(dof).StartsWith("Eye-focus blur doesn't work with MSAA. With MSAA, Depth boost", StringComparison.Ordinal), "Eye-focus blur and Depth boost: " + Msg(dof));
                Require(!Warned(boost, Lua("\t\t[\"AA\"] = \"DLAA\",\n")), "Depth boost without MSAA: no warning");
            }
            else Require(false, "a preset with Depth boost able to run");
            Require(ProfileValidation.Validate(three, msaa).Count(i => i.Code == "dcs-msaa") == 1, "one warning, not one per feature");
            // The symbols of the generated frames: their light is read in the same tone-map draw, which MSAA refuses.
            var symbols = bare with { FrameGen = FrameGeneration.Nvidia };
            Require(symbols.UsesHelmetSymbology && Msg(symbols) == "Helmet symbols don't work with MSAA. In DCS, set Anti-aliasing to DLAA, DLSS or off." && Warned(symbols, msaa), "Helmet symbols alone: " + Msg(symbols));
            var hud = symbols with { FrameGenHudSymbology = true };
            Require(Msg(hud).StartsWith("Helmet symbols and Sharp HUD don't work with MSAA.", StringComparison.Ordinal), "with Sharp HUD: " + Msg(hud));
            Require(Msg(hud with { FrameGenHelmetSymbols = HelmetSymbols.Off }).StartsWith("Sharp HUD doesn't work with MSAA.", StringComparison.Ordinal), "Sharp HUD alone: " + Msg(hud with { FrameGenHelmetSymbols = HelmetSymbols.Off }));
            Require(Msg(symbols with { FarDepth = true }).StartsWith("Far depth and Helmet symbols don't work with MSAA.", StringComparison.Ordinal), "beside another: " + Msg(symbols with { FarDepth = true }));
            foreach (var none in new[] { symbols with { FrameGenHelmetSymbols = HelmetSymbols.Off }, symbols with { FrameGenHelmetSymbologyOff = true }, hud with { FrameGen = FrameGeneration.Off }, hud with { Desktop = true } })
                Require(ProfileValidation.MsaaWarning(none) is null, "neither runs: " + Msg(none));
            // DCS's Color Grading stops what works in that draw too (GitHub #117), Far depth not.
            InventorySnapshot Preset(string? value) => new() { OptionsPath = msaa.OptionsPath, DcsSettings = value is null ? new Dictionary<string, string>() : new Dictionary<string, string> { [ControlService.ColorGradingSetting] = value } };
            string? Grading(VrProfile p, string? value) => ProfileValidation.Validate(p, Preset(value)).SingleOrDefault(i => i.Code == "dcs-color-grading")?.Message;
            Require(Grading(three, "3") == "Color modes and G vision don't work with DCS's Color Grading. Use \"Turn off Color Grading\" under Color, or turn it off in DCS.", "named: " + Grading(three, "3"));
            Require(Grading(hud, "3")?.StartsWith("Helmet symbols and Sharp HUD don't", StringComparison.Ordinal) == true, "the symbols: " + Grading(hud, "3"));
            Require(Grading(three, "0") is null && Grading(three, null) is null && Grading(on, "3") is null && Grading(three with { ColorGradingOff = true }, "3") is null && Grading(three with { Desktop = true }, "3") is null, "no preset, nothing affected, or turned off for the flight: no warning");
            // Said above the two options as well.
            Require(File.ReadAllText(Path.Combine(workspace, "src/DcsVr.App/ui/catalog.js")).Contains("Helmet symbols and Sharp HUD need Color Grading and MSAA off in DCS.", StringComparison.Ordinal), "the page says what both need");
        });
        Test("Far depth and Periphery stability run only with the bundled Quad Views provider, never an alternative one", () =>
        {
            var bundled = new VrProfile { QuadViews = QuadProvider.QuadViewsFoveated, FarDepth = true, PeripheryStability = true, EngineOptimizations = true };
            Require(bundled.UsesBundledQuadViews && bundled.UsesFarDepth && bundled.UsesPeripheryStability);
            var other = bundled with { QuadViewsLayerDirectory = "D:/Other Quad Views" };
            Require(!other.UsesBundledQuadViews && !other.UsesFarDepth && !other.UsesPeripheryStability, "An alternative provider has neither pass");
            Require(ProfileValidation.Validate(other).Any(i => i.Message.Contains("Far depth", StringComparison.Ordinal)), "and the checks say so");
        });
        Test("Pupil shift status: reading the log as it grows gives exactly what parsing the whole log gives", () =>
        {
            var folder = Path.Combine(root, "pupil-follow"); Directory.CreateDirectory(folder); File.WriteAllText(Path.Combine(folder, PupilShiftStatus.LayerDll), "layer");
            var log = Path.Combine(folder, PupilShiftStatus.LogName);
            var text = PupilLogSample(3000, 7);
            string Json(PupilShiftStatus s) => JsonData.Serialize(s with { LogTime = null });
            // Written in uneven pieces, cut inside lines and inside "\r\n": after each piece the follower's status is the whole file's.
            File.WriteAllText(log, ""); var rnd = new Random(3); var at = 0; var checks = 0;
            while (at < text.Length)
            {
                var piece = Math.Min(text.Length - at, rnd.Next(1, 9000));
                File.AppendAllText(log, text.Substring(at, piece)); at += piece;
                if (rnd.Next(4) != 0 && at < text.Length) continue;
                var whole = PupilShiftStatus.Parse(File.ReadAllText(log), false, log, null);
                Require(Json(PupilShiftStatus.Read(folder, false)) == Json(whole), $"after {at} of {text.Length} characters");
                checks++;
            }
            Require(checks > 5 && PupilShiftStatus.Read(folder, false) is { Seconds: > 1000, Depth: { Seconds: > 500 } }, "a long flight was read");
            // A new session rewrites the log (shorter, or as long with other lines): read from its start again.
            var next = PupilLogSample(40, 11); File.WriteAllText(log, next);
            Require(Json(PupilShiftStatus.Read(folder, false)) == Json(PupilShiftStatus.Parse(next, false, log, null)), "a new, shorter log");
            var same = PupilLogSample(80, 12).PadRight(next.Length, ' ')[..next.Length]; File.WriteAllText(log, same);
            Require(Json(PupilShiftStatus.Read(folder, false)) == Json(PupilShiftStatus.Parse(same, false, log, null)), "a log of the same length with other lines");
            // A byte order mark at the start is not text, as StreamReader has it.
            File.WriteAllText(log, next, new UTF8Encoding(true));
            Require(Json(PupilShiftStatus.Read(folder, false)) == Json(PupilShiftStatus.Parse(next, false, log, null)), "with a BOM");
        });
    }
}
