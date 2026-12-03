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
        LayerFact Layer(string name) => new("HKLM", Path.Combine(root, "vectorxr-layers", name + ".json"), true, name, null, true);
        const string Lua = "options = { VR = {enable=false, openxr_quadView = true}, graphics = { Upscaling = \"DLSS\", maxFPS=89, }, }";

        test("Keep VectorXR head rotation: off sets VectorXR's disable variable for DCS, on leaves it out of the environment and launch.json", () =>
        {
            var exe = Make("vectorxr-plan/bin/DCS.exe", "fixture"); var options = Make("vectorxr-plan/options.lua", Lua);
            var runtime = Make("vectorxr-plan/runtime.json", "{\"runtime\":{\"library_path\":\"runtime.dll\"}}"); Make("vectorxr-plan/runtime.dll", "fixture");
            var inventory = new InventorySnapshot { DcsExecutable = exe, OptionsPath = options, PimaxRuntime = runtime, Layers = [Layer(VectorXr.LayerName)] };
            Dictionary<string, string> Launch(ApplyPlan plan)
            {
                var file = plan.Files.Single(f => Path.GetFileName(f.Path) == "launch.json");
                using var json = JsonDocument.Parse(file.Source.Read());
                return json.RootElement.GetProperty("environment").EnumerateObject().ToDictionary(p => p.Name, p => p.Value.GetString()!);
            }
            ApplyPlan Build(VrProfile p, string folder) => new DeploymentPlanner(new(null, null, null)).Build(p, inventory, Path.Combine(root, "vectorxr-plan", folder));
            var off = Build(new VrProfile { QuadViews = QuadProvider.None }, "off");
            Require(off.LaunchEnvironment[VectorXr.DisableVariable] == "1" && Launch(off)[VectorXr.DisableVariable] == "1", "off: VectorXR stays off in DCS, as before");
            var on = Build(new VrProfile { QuadViews = QuadProvider.None, KeepVectorXrHeadRotation = true }, "on");
            Require(!on.LaunchEnvironment.ContainsKey(VectorXr.DisableVariable) && !Launch(on).ContainsKey(VectorXr.DisableVariable), "on: no disable variable, so the loader loads it");
            // Nothing else changes: the same environment apart from that one variable.
            Require(off.LaunchEnvironment.Where(e => e.Key != VectorXr.DisableVariable).OrderBy(e => e.Key).SequenceEqual(on.LaunchEnvironment.OrderBy(e => e.Key)), "on: the rest of the environment is the same");
            // Optimizations only never set it, with the option or without.
            var desktop = Build(new VrProfile { Desktop = true, KeepVectorXrHeadRotation = true }, "desktop");
            Require(!desktop.LaunchEnvironment.ContainsKey(VectorXr.DisableVariable) && !new VrProfile { Desktop = true, KeepVectorXrHeadRotation = true }.KeepsVectorXr, "Optimizations only: the pilot's own layers");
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
                Require(off.Single() is { Id: "vectorxr", State: CheckState.Pass } o && o.Detail.Contains("keeps it off") && o.Detail.Contains("Keep VectorXR head rotation"), "off: one pass line, as before, with the way to keep it");
                Require(Run(bundled, new InventorySnapshot(), Fixture("stacked.json")).Length == 0, "off and not installed: nothing");
                Require(Run(bundled with { Desktop = true, KeepVectorXrHeadRotation = true }, installed, Fixture("stacked.json")).Length == 0, "Optimizations only: nothing");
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
    }
}
