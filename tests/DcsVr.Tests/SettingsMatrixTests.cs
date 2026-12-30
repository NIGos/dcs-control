using System.Diagnostics;
using System.Globalization;
using System.Reflection;
using System.Text;
using System.Text.Json;
using DcsVr.Core;

namespace DcsVr.Tests;

/// <summary>The settings matrix: every built-in preset on every route (Pimax eye-tracked with the bundled Quad Views, Pimax
/// native Quad Views, Pimax without eye tracking, Sboys, Quest 3 VD, Optimizations only), each profile option changed one at a
/// time (every switch flipped, every choice, each number at its smallest, largest and default value and one refused value,
/// the keys and paths), and pairs of switches. For each combination: validation and ResolveFeatures never throw and settle;
/// a plan builds exactly when validation has no error; every file written parses, holds only known keys, once each, in
/// invariant culture; what a route cannot run is off in its files, and Checks warns where it says it does not run; the
/// profile survives save and load; and (one fake PC per route) Live mode writes the values a full apply writes.
/// Deterministic sampling keeps it short: each option on every route (the preset rotating) and on every preset (the route
/// rotating); the run prints what it covered.</summary>
static partial class SettingsMatrixTests
{
    const string Lua = "options = {\n\t[\"graphics\"] = {\n\t\t[\"maxFPS\"] = 120,\n\t\t[\"ColorGradingLUT\"] = 3,\n\t\t[\"sync\"] = true,\n\t\t[\"Upscaling\"] = \"TAA\",\n\t\t[\"width\"] = 2560,\n\t\t[\"height\"] = 1440,\n\t\t[\"fullScreen\"] = true,\n\t\t[\"aspect\"] = 1.7777777777778,\n\t},\n\t[\"miscellaneous\"] = {\n\t\t[\"launcher\"] = true,\n\t},\n\t[\"sound\"] = {\n\t\t[\"main_layout\"] = \"auto\",\n\t},\n\t[\"VR\"] = {\n\t\t[\"enable\"] = false,\n\t\t[\"openxr_quadView\"] = false,\n\t\t[\"custom_IPD_enable\"] = true,\n\t\t[\"custom_IPD\"] = 63.5,\n\t},\n}\n";

    sealed record Pc(ControlService Service, InventorySnapshot Inventory, string Base, string NeuralDll, string AltQuadViews);

    /// <summary>The routes of How you fly (and Sboys). There is no separate monitor route: Optimizations only is it.</summary>
    static readonly (string Name, Func<VrProfile, VrProfile> Apply)[] Routes =
    [
        ("Pimax eye-tracked, bundled Quad Views", p => p with { Desktop = false, Runtime = RuntimeKind.Pimax, QuadViews = QuadProvider.QuadViewsFoveated, Gaze = GazeMode.EyeTracked }),
        ("Pimax native Quad Views", p => p with { Desktop = false, Runtime = RuntimeKind.Pimax, QuadViews = QuadProvider.PimaxNative, Gaze = GazeMode.EyeTracked }),
        ("Pimax without eye tracking", p => p with { Desktop = false, Runtime = RuntimeKind.Pimax, Gaze = GazeMode.Fixed }),
        ("Sboys", p => p with { Desktop = false, Runtime = RuntimeKind.SboysSteamVr, QuadViews = p.QuadViews == QuadProvider.None ? QuadProvider.None : QuadProvider.QuadViewsFoveated }),
        ("Quest 3 VD", p => HeadsetRoute.WithQuest3Focus(p with { Desktop = false, Runtime = RuntimeKind.VirtualDesktop, QuadViews = p.QuadViews == QuadProvider.None ? QuadProvider.None : QuadProvider.QuadViewsFoveated })),
        ("Quest Pro VD", p => HeadsetRoute.WithQuestProFocus(p with { Desktop = false, Runtime = RuntimeKind.VirtualDesktop, HeadsetRefreshHz = 90, QuadViews = p.QuadViews == QuadProvider.None ? QuadProvider.None : QuadProvider.QuadViewsFoveated })),
        ("Optimizations only", p => p with { Desktop = true }),
        ("SteamVR headset", p => HeadsetRoute.WithSteamVrHeadsetFocus(p with { Desktop = false, Runtime = RuntimeKind.SboysSteamVr, QuadViews = p.QuadViews == QuadProvider.None ? QuadProvider.None : QuadProvider.QuadViewsFoveated })),
        ("Meta Link", p => HeadsetRoute.WithMetaLinkFocus(p with { Desktop = false, Runtime = RuntimeKind.VirtualDesktop, HeadsetRefreshHz = 90, QuadViews = p.QuadViews == QuadProvider.None ? QuadProvider.None : QuadProvider.QuadViewsFoveated })),
    ];

    /// <summary>"Option needs X" warnings: (option on, what makes it run, the code Checks shows when it does not run).</summary>
    static readonly (string Option, Func<VrProfile, bool> On, Func<VrProfile, bool> Runs, string Code)[] NeedsWarnings =
    [
        ("pupilShift", p => p.PupilShift, p => p.UsesPupilShift, "pupil-gaze"),
        ("peripheryStability", p => p.PeripheryStability, p => p.UsesPeripheryStability, "periphery-stability-provider"),
        ("farDepth", p => p.FarDepth, p => p.UsesFarDepth, "far-depth-needs"),
        ("depthBoost", p => p.DepthBoost, p => p.UsesDepthBoost, "depth-gaze"),
        ("frameGenFoveated", p => p.FrameGenFoveated && p.FrameGen != FrameGeneration.Off, p => p.UsesFoveatedFrameGen, "foveated-fg-needs"),
        ("peripheryDlssPreset", p => p.PeripheryDlssPreset != PeripheryDlssPreset.Off, p => p.UsesPeripheryDlssPreset, "periphery-preset-needs"),
        ("gazeDof", p => p.GazeDof, p => p.UsesGazeDof, "visual-gaze"),
    ];

    public static void Register(Action<string, Action> test, Action<bool, string> require, Action<string> skip, string workspace, string root)
    {
        Pc? pc = null;
        Pc Fixture() => pc ??= MakePc(workspace, Path.Combine(root, "settings-matrix"), "matrix");
        foreach (var part in Enumerable.Range(0, MatrixParts))
            test($"Settings matrix: every preset, route and option (one at a time, pairs of switches, numbers at their limits) validates, plans and writes valid files (part {part + 1} of {MatrixParts})", () => Matrix(require, workspace, Fixture(), part));
        test("Settings matrix: Live mode writes what a full apply of the same draft writes, on every route", () => Live(require, workspace, root));
        test("Route claims: on every route a usable setting does something and a greyed-out one says why", () => RoutesOffer(require, skip, workspace, root));
        foreach (var part in Enumerable.Range(0, LiveParts))
            test($"Route claims: on every route the Live tags are what Live mode does (part {part + 1} of {LiveParts})", () => RoutesLive(require, skip, workspace, root, part));
        test("Route claims: in flight, what waits stays listed for the next launch", () => TrayInFlight(require, skip, workspace, root));
        // Found by the matrix: a DLSS 5 runtime file deleted or moved since it was chosen (and no saved copy) made the plan
        // throw a bare "Could not find a part of the path" instead of refusing it like every other missing component.
        test("Settings matrix: a DLSS 5 runtime file that is gone is refused with a message, not an I/O error", () =>
        {
            var f = Fixture();
            foreach (var gone in new[] { Path.Combine(f.Base, "nowhere", "nvngx_dlssnr.dll"), Path.Combine(f.Base, "dlss5", "gone", "..", "missing", "nvngx_dlssnr.dll") })
                foreach (var quad in new[] { QuadProvider.None, QuadProvider.QuadViewsFoveated })
                {
                    var p = ProfileValidation.ResolveFeatures(new VrProfile { QuadViews = quad, NeuralRendering = true, NeuralRuntimePath = gone, FrameGen = FrameGeneration.Nvidia });
                    try { f.Service.Preview(p, f.Inventory); throw new Exception("planned with a missing DLSS 5 runtime"); }
                    catch (InvalidDataException e) { require(e.Message.Contains("nvngx_dlssnr.dll", StringComparison.Ordinal), e.Message); }
                }
        });
    }

    // ---- The fake PC ------------------------------------------------------------------------------------------------

    static string Make(string root, string relative, string text) { var path = PathPolicy.UnderRoot(root, relative); AtomicFile.WriteText(path, text); return path; }

    static Pc MakePc(string workspace, string root, string name, bool live = false)
    {
        var dist = Path.Combine(root, name, "dist");
        void Component(string relative, string content) { var path = Make(root, name + "/dist/components/" + relative, content); AtomicFile.WriteText(path + ".sha256", Hashing.FileSha256(path)); }
        Component("cheeky-focus/dxgi.dll", "MZ matrix focus loader (fixture, never loaded)");
        Component("cheeky-focus/CheekyFoveatedDLSS/CheekyFoveatedDLSSHost.dll", "MZ focus host (fixture)");
        Component("cheeky-focus/CheekyFoveatedDLSS/CheekyFoveatedDLSSRuntime.dll", "MZ focus runtime (fixture)" + (live ? " DCS Control live reload NrGameExposure" : ""));
        Component("CheekyOpenXRLayer.dll", "MZ cheeky layer (fixture)"); Component("ofxr/XR_APILAYER_XRFrameBridge_diagnostic.dll", "MZ ofxr fork (fixture)" + (live ? $" {LiveSettings.FgModeMarker} {LiveSettings.FgNativeMarker} {LiveSettings.FgLiveContractMarker}{LiveSettings.FgLiveContract} " + string.Concat("edge_lead".Select(c => c + "\0")) : ""));
        Component("dcsqvcull/DcsQvCull.dll", "MZ engine loader (fixture)"); Component("dcsqvcull/DcsQvCull.lua", "-- engine hook (fixture)");
        Component("dcsqvcull/" + "dcs_cpu_opt.dll", "MZ cpu opt (fixture)");
        { var payload = Make(root, name + "/dist/components/dcsqvcull/DcsQvCullPayload.dll", ""); File.WriteAllBytes(payload, [.. PayloadWithHrtf(), .. live ? Encoding.Unicode.GetBytes("EdgeRepairLightMotion toggle_dlss.flag LampLight CockpitSpaceFamily") : []]); AtomicFile.WriteText(payload + ".sha256", Hashing.FileSha256(payload)); }
        Component("pupilshift/XR_APILAYER_DCSVR_pupil_shift.dll", "MZ pupil shift (fixture)");
        // Quad Views: the bundled provider's own manifest and settings.cfg, a fixture library (never loaded).
        var quadSource = Path.Combine(workspace, "external/quadviews/bin/x64/Release");
        var manifest = File.Exists(Path.Combine(quadSource, "openxr-api-layer.json")) ? File.ReadAllText(Path.Combine(quadSource, "openxr-api-layer.json"))
            : "{\"file_format_version\":\"1.0.0\",\"api_layer\":{\"name\":\"XR_APILAYER_MBUCCHIA_quad_views_foveated\",\"library_path\":\".\\\\XR_APILAYER_MBUCCHIA_quad_views_foveated.dll\",\"api_version\":\"1.0\",\"implementation_version\":\"1\",\"description\":\"fixture\",\"disable_environment\":\"DISABLE_XR_APILAYER_MBUCCHIA_quad_views_foveated\"}}";
        var settings = File.Exists(Path.Combine(quadSource, "settings.cfg")) ? File.ReadAllText(Path.Combine(quadSource, "settings.cfg")) : "[exe:DCS]\n";
        Component("quadviews/XR_APILAYER_MBUCCHIA_quad_views_foveated.dll", "MZ quad views (fixture) dcsvr_head_focus");
        Component("quadviews/openxr-api-layer.json", manifest); Component("quadviews/settings.cfg", settings);
        // An alternative Quad Views provider folder (Developer options).
        var alt = Path.Combine(root, name, "alt-quadviews");
        Make(root, name + "/alt-quadviews/XR_APILAYER_MBUCCHIA_quad_views_foveated.dll", "MZ alt quad views (fixture)");
        Make(root, name + "/alt-quadviews/openxr-api-layer.json", manifest);
        Make(root, name + "/alt-quadviews/settings.cfg", settings);
        var exe = Make(root, name + "/game/bin/DCS.exe", "Never execute this fixture"); Make(root, name + "/game/bin/edCore.dll", "MZ DCS's own library (fixture)");
        var options = Make(root, name + "/sg/DCS/Config/options.lua", Lua);
        string Runtime(string folder) { Make(root, name + "/" + folder + "/runtime.dll", "Never load this fixture"); return Make(root, name + "/" + folder + "/runtime.json", "{\"runtime\":{\"library_path\":\"runtime.dll\"}}"); }
        // DLSS 5's runtime: a fixture file the plan accepts as verified (NativeBinary caches each verified hash), since the
        // signed NVIDIA file is never in the repository.
        var neural = Make(root, name + "/dlss5/nvngx_dlssnr.dll", "MZ DLSS 5 runtime (fixture) DLSSNR.Color DLSSNR.MVec");
        SeedVerifiedRuntime(neural);
        var lua = new LuaOptions(Lua); var dcsSettings = new Dictionary<string, string>();
        foreach (var key in new[] { "VR.openxr_quadView", "graphics.Upscaling", "graphics.maxFPS", "graphics.sync", "VR.custom_IPD_enable", "VR.custom_IPD", "sound.main_layout" })
            if (lua.Get(key.Split('.')) is { } raw) dcsSettings[key] = raw;
        var inventory = new InventorySnapshot { DcsExecutable = Path.GetFullPath(exe), OptionsPath = Path.GetFullPath(options), PimaxRuntime = Runtime("pimax"), SteamVrRuntime = Runtime("steamvr"), PicoRuntime = Runtime("pico"), VirtualDesktopRuntime = Runtime("vdxr"), MetaRuntime = Runtime("oculus"), DcsSettings = dcsSettings };
        return new(new ControlService(dist, Path.Combine(root, name, "state")), inventory, Path.Combine(root, name), Path.GetFullPath(neural), alt);
    }

    static void SeedVerifiedRuntime(string path)
    {
        var field = typeof(NativeBinary).GetField("VerifiedRuntimes", BindingFlags.NonPublic | BindingFlags.Static)
            ?? throw new Exception("NativeBinary.VerifiedRuntimes is gone: the matrix cannot plan DLSS 5 without a signed runtime");
        var cache = field.GetValue(null)!;
        var sha = Hashing.FileSha256(path);
        cache.GetType().GetMethod("TryAdd")!.Invoke(cache, [(sha, true), null]);
        cache.GetType().GetMethod("TryAdd")!.Invoke(cache, [(sha, false), null]);
    }

    /// <summary>A minimal PE32+ image with the RCDATA resource HRTF_DEFAULT (the generic set of a release's engine payload),
    /// followed by the flat-packing contract text.</summary>
    static byte[] PayloadWithHrtf()
    {
        var data = Encoding.ASCII.GetBytes("DHRT (fixture set)"); const string name = "HRTF_DEFAULT"; const int type = 10;
        var image = new byte[0x400];
        void U16(int o, int v) => System.Buffers.Binary.BinaryPrimitives.WriteUInt16LittleEndian(image.AsSpan(o), (ushort)v);
        void U32(int o, uint v) => System.Buffers.Binary.BinaryPrimitives.WriteUInt32LittleEndian(image.AsSpan(o), v);
        U16(0, 0x5a4d); U32(0x3c, 0x40); U32(0x40, 0x4550);
        U16(0x44, 0x8664); U16(0x46, 1); U16(0x54, 240);
        const int opt = 0x58; U16(opt, 0x20b);
        U32(opt + 112 + 16, 0x1000); U32(opt + 112 + 20, 0x200);
        var sh = opt + 240; Encoding.ASCII.GetBytes(".rsrc").CopyTo(image, sh);
        U32(sh + 8, 0x200); U32(sh + 12, 0x1000); U32(sh + 16, 0x200); U32(sh + 20, 0x200);
        const int r = 0x200;
        U16(r + 14, 1); U32(r + 16, (uint)type); U32(r + 20, 0x80000000u | 0x18);
        U16(r + 0x18 + 12, 1); U32(r + 0x18 + 16, 0x80000000u | 0x70); U32(r + 0x18 + 20, 0x80000000u | 0x30);
        U16(r + 0x30 + 14, 1); U32(r + 0x30 + 16, 0x409); U32(r + 0x30 + 20, 0x48);
        U32(r + 0x48, 0x1000 + 0xb0); U32(r + 0x48 + 4, (uint)data.Length);
        U16(r + 0x70, name.Length); Encoding.Unicode.GetBytes(name).CopyTo(image, r + 0x72);
        data.CopyTo(image, r + 0xb0);
        // A payload of this version takes BillboardPack=272 (vb_spread.h kFlatContract): Live writes it as a full apply does.
        return [.. image, .. Encoding.ASCII.GetBytes(LiveSettings.FlatPackMarker + "1")];
    }

    // ---- The options --------------------------------------------------------------------------------------------------

    static VrProfile Set(VrProfile p, PropertyInfo prop, object? value) { object o = p with { }; prop.SetValue(o, value); return (VrProfile)o; }

    static VrProfile AllOn(VrProfile p)
    {
        object o = p with { };
        foreach (var prop in typeof(VrProfile).GetProperties().Where(x => (x.PropertyType == typeof(bool) || x.PropertyType == typeof(bool?)) && x.SetMethod is { IsPublic: true } && x.Name != nameof(VrProfile.Desktop)))
            prop.SetValue(o, true);
        return (VrProfile)o;
    }

    static readonly double[] Grid = [-1000, -100, -20, -10, -5, -4, -3, -2, -1.5, -1, -0.6, -0.5, -0.25, -0.1, 0, 0.0004, 0.0005, 0.001, 0.005, 0.01, 0.05, 0.1, 0.12, 0.15,
        0.19, 0.2, 0.25, 0.3, 0.45, 0.5, 0.6, 0.75, 0.9, 1, 1.1, 1.2, 1.25, 1.5, 2, 2.5, 3, 4, 5, 6, 7.5, 8, 10, 11, 12, 13, 15, 20, 24, 30, 40, 45, 48, 50, 54, 57, 60, 64, 66, 70, 72, 75,
        80, 90, 100, 120, 150, 200, 240, 250, 300, 400, 480, 500, 640, 1000, 1080, 1920, 2000, 3000, 5000, 8640, 10000, 15360, 20000];

    /// <summary>Each option changed alone: (label, change). Every settable profile property is varied; a property of a type
    /// the matrix does not know fails the test, so a new option cannot be left out unnoticed.</summary>
    static List<(string Label, Func<VrProfile, VrProfile> Change)> Variants(Pc pc, List<string> notes)
    {
        var variants = new List<(string, Func<VrProfile, VrProfile>)> { ("as is", p => p) };
        var props = typeof(VrProfile).GetProperties(BindingFlags.Public | BindingFlags.Instance).Where(x => x.SetMethod is { IsPublic: true }
            && x.GetCustomAttribute<System.Text.Json.Serialization.JsonIgnoreAttribute>() is not { Condition: System.Text.Json.Serialization.JsonIgnoreCondition.Always }).ToArray(); // values taken from Pimax Play at launch are no settings
        // Where each number is accepted: on profiles that check every range (all switches on, DLSS 5 with its file,
        // Enhanced colour, a manual eye distance, both Depth boost modes), the grid values no base refuses.
        var probe = AllOn(new VrProfile { FrameGen = FrameGeneration.Nvidia, QuadViews = QuadProvider.QuadViewsFoveated, Gaze = GazeMode.EyeTracked, Runtime = RuntimeKind.Pimax,
            ColorMode = ColorMode.Enhanced, EyeDistance = EyeDistanceSource.Manual, NeuralRuntimePath = pc.NeuralDll, EngineDevPayloadPath = @"C:\dev\payload.dll", EngineDevIniPath = @"C:\dev\payload.ini", ColorModeKey = "118:6" });
        VrProfile[] probes = [probe, probe with { DepthBoostMode = DepthBoostMode.Enhanced }];
        var known = probes.Select(b => ProfileValidation.Validate(b).Where(i => i.Severity == IssueSeverity.Error).Select(i => i.Code).ToHashSet()).ToArray();
        bool Accepted(PropertyInfo prop, object value) => probes.Select((b, i) => !ProfileValidation.Validate(Set(b, prop, value)).Any(x => x.Severity == IssueSeverity.Error && !known[i].Contains(x.Code))).All(a => a);
        var keyDefaults = props.Where(x => x.PropertyType == typeof(string) && x.Name.EndsWith("Key", StringComparison.Ordinal)).Select(x => (string)x.GetValue(new VrProfile())!).Append("118:6").Distinct().ToArray();
        var unbounded = new List<string>();
        foreach (var prop in props)
        {
            var name = prop.Name; var type = prop.PropertyType; var current = prop.GetValue(new VrProfile());
            if (name is nameof(VrProfile.Id) or nameof(VrProfile.Name))
            {
                variants.Add((name + " too long", p => Set(p, prop, new string('a', 130))));
                variants.Add((name + " empty", p => Set(p, prop, "")));
            }
            else if (name == nameof(VrProfile.SchemaVersion)) variants.Add(("schemaVersion 2", p => p with { SchemaVersion = 2 }));
            else if (type == typeof(bool)) variants.Add((name + " flipped", p => Set(p, prop, !(bool)prop.GetValue(p)!)));
            else if (type == typeof(bool?)) foreach (var v in new bool?[] { null, true, false }) variants.Add(($"{name}={v?.ToString() ?? "null"}", p => Set(p, prop, v)));
            else if (type.IsEnum) foreach (var v in Enum.GetValues(type)) variants.Add(($"{name}={v}", p => Set(p, prop, v)));
            else if (type == typeof(int) || type == typeof(double))
            {
                var accepted = Grid.Where(g => type == typeof(double) || g == Math.Floor(g)).Where(g => Accepted(prop, type == typeof(int) ? (object)(int)g : g)).ToArray();
                var refused = Grid.Where(g => (type == typeof(double) || g == Math.Floor(g)) && !accepted.Contains(g)).ToArray();
                object Value(double v) => type == typeof(int) ? (object)(int)v : v;
                var values = new List<double> { Convert.ToDouble(current, CultureInfo.InvariantCulture) };
                if (accepted.Length > 0) { values.Add(accepted.Min()); values.Add(accepted.Max()); }
                if (accepted.Length <= 6) values.AddRange(accepted);
                // One refused value on each side (a hand-edited profile): refused, never a crash.
                if (refused.Where(r => accepted.Length > 0 && r < accepted.Min()).DefaultIfEmpty(double.NaN).Max() is var below && !double.IsNaN(below)) values.Add(below);
                if (refused.Where(r => accepted.Length > 0 && r > accepted.Max()).DefaultIfEmpty(double.NaN).Min() is var above && !double.IsNaN(above)) values.Add(above);
                if (type == typeof(double)) values.Add(double.NaN);
                if (accepted.Length == Grid.Length || (type == typeof(int) && accepted.Length == Grid.Count(g => g == Math.Floor(g)))) unbounded.Add(name);
                foreach (var v in values.Distinct()) variants.Add(($"{name}={v.ToString(CultureInfo.InvariantCulture)}", p => Set(p, prop, Value(v))));
            }
            else if (type == typeof(string) && name.EndsWith("Key", StringComparison.Ordinal))
                foreach (var v in keyDefaults.Append("Off").Append("not a key").Distinct()) variants.Add(($"{name}={v}", p => Set(p, prop, v)));
            else if (name == nameof(VrProfile.NeuralRuntimePath)) { variants.Add((name + "=null", p => p with { NeuralRuntimePath = null })); variants.Add((name + "=missing", p => p with { NeuralRuntimePath = Path.Combine(pc.Base, "nowhere", "nvngx_dlssnr.dll") })); }
            else if (name == nameof(VrProfile.RuntimeManifestPath)) { variants.Add((name + "=steamvr", p => p with { RuntimeManifestPath = pc.Inventory.SteamVrRuntime })); variants.Add((name + "=missing", p => p with { RuntimeManifestPath = Path.Combine(pc.Base, "nowhere", "runtime.json") })); variants.Add((name + "=null", p => p with { RuntimeManifestPath = null })); }
            else if (name == nameof(VrProfile.QuadViewsLayerDirectory)) variants.Add((name + "=alternative (developer)", p => p with { DeveloperOptions = true, QuadViewsLayerDirectory = pc.AltQuadViews }));
            else if (name is nameof(VrProfile.EngineDevPayloadPath) or nameof(VrProfile.EngineDevIniPath))
            {
                var ext = name == nameof(VrProfile.EngineDevPayloadPath) ? ".dll" : ".ini";
                foreach (var v in new string?[] { null, @"C:\dev\payload" + ext, "relative" + ext, @"C:\dev\a;b" + ext, @"\\server\share\p" + ext })
                    variants.Add(($"{name}={v ?? "null"} (developer)", p => Set(p with { DeveloperOptions = true, EngineOptimizations = true, EngineDevMode = true }, prop, v)));
            }
            else if (name == nameof(VrProfile.BinauralHrtf)) foreach (var v in new[] { "default", "Default ", "MySet", "bad/name" }) variants.Add(($"{name}={v}", p => p with { BinauralAudio = true, BinauralHrtf = v }));
            else if (name == nameof(VrProfile.CockpitSpaceFamily)) foreach (var v in Binaural.CockpitFamilies.Select(f => f.Id).Append("spaceship").Append(" ")) variants.Add(($"{name}={v}", p => p with { BinauralAudio = true, CockpitSpaceFamily = v }));
            else if (name == nameof(VrProfile.BinauralExcludeContexts)) foreach (var v in new string?[] { null, "1,3", "9", "a" }) variants.Add(($"{name}={v ?? "null"}", p => p with { BinauralAudio = true, BinauralExcludeContexts = v }));
            else if (type == typeof(IReadOnlyList<string>))
                foreach (var (label, v) in new (string, string[])[] { ("empty", []), ("one", ["notepad"]), ("DCS", ["DCS"]), ("wildcard", ["*"]), ("blank", [" "]) })
                    variants.Add(($"{name}={label}", p => Set(p with { CpuBoost = true, FreeVram = true }, prop, v)));
            else throw new Exception($"The settings matrix does not vary {name} ({type.Name}): add it to SettingsMatrixTests.Variants");
        }
        notes.Add("numbers no profile check bounds (written as given or clamped by the writer): " + (unbounded.Count == 0 ? "none" : string.Join(", ", unbounded)));
        return variants;
    }

    // ---- Expected round trip ------------------------------------------------------------------------------------------

    /// <summary>What loading a saved profile gives back (JsonData's converter): the developer-only settings at their safe
    /// values without Developer options, Periphery K as E, the old close list moved.</summary>
    static VrProfile Loaded(VrProfile p)
    {
        if (p.PeripheryDlssPreset is PeripheryDlssPreset.K) p = p with { PeripheryDlssPreset = PeripheryDlssPreset.E };
        return JsonData.MigrateCloseApps(p.ForPilots(), hasFreeVram: true);
    }

    // ---- Files --------------------------------------------------------------------------------------------------------

    static readonly Dictionary<string, string> WriterOf = new(StringComparer.OrdinalIgnoreCase)
    {
        ["DcsQvCull.ini"] = "DcsQvCull", ["PupilShift.ini"] = "PupilShift", ["CheekyFoveatedDLSS.ini"] = "Cheeky", ["ofxr_bridge.ini"] = "Ofxr", ["settings.cfg"] = "QuadViews",
    };
    static readonly HashSet<string> CpuOptKeys = ["DcsCpuOpt\tEnabled", "DcsCpuOpt\tZlibInflateOpt", "DcsCpuOpt\tTerrainLookupOpt", "DcsCpuOpt\tTransportRouteOpt", "DcsCpuOpt\tLowPowerPacer", "DcsCpuOpt\tSoundCull"];
    static readonly System.Text.RegularExpressions.Regex LocalNumber = new(@"^[-−]?\d+,\d+$|^[-−]?\d{1,3}(\u00a0|\u202f)\d{3}(,\d+)?$|−", System.Text.RegularExpressions.RegexOptions.Compiled);

    /// <summary>Checks an INI text: sections and keys once each (GetPrivateProfileString reads only the first), only known
    /// keys, values without NaN, infinity or a localised number. Returns section.key -> value.</summary>
    static Dictionary<string, string> CheckIni(string what, string writer, string text, HashSet<string> known, Action<string> problem, Dictionary<string, string>? into = null)
    {
        var values = into ?? new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase);
        var sections = new HashSet<string>(StringComparer.OrdinalIgnoreCase); var keys = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        var section = "";
        foreach (var raw in text.ReplaceLineEndings("\n").Split('\n'))
        {
            var line = raw.Trim();
            if (line.Length == 0 || line[0] is ';' or '#') continue;
            if (line[0] == '[')
            {
                if (line[^1] != ']') { problem($"{what}: {writer} malformed section line '{line}'"); continue; }
                section = line[1..^1];
                if (!sections.Add(section)) problem($"{what}: {writer} section [{section}] written twice (only the first is read)");
                continue;
            }
            var eq = line.IndexOf('=');
            if (eq <= 0) { problem($"{what}: {writer} [{section}] line without key=value: '{line}'"); continue; }
            var key = line[..eq].Trim(); var value = line[(eq + 1)..].Trim();
            if (!keys.Add(section + "\t" + key)) problem($"{what}: {writer} [{section}] {key} written twice");
            var id = writer + "\t" + section + "\t" + key;
            if (writer == "CpuOpt" ? !CpuOptKeys.Contains(section + "\t" + key) : !known.Contains(id)) problem($"{what}: {writer} [{section}] {key} is not in scripts/written-keys.txt (check-written-keys.ps1 never checks it)");
            if (value.Contains("NaN", StringComparison.OrdinalIgnoreCase) || value.Contains("Infinity", StringComparison.OrdinalIgnoreCase) || value.Contains('∞'))
                problem($"{what}: {writer} [{section}] {key}={value} is not a finite number");
            else if (LocalNumber.IsMatch(value) && !key.Contains("Contexts", StringComparison.OrdinalIgnoreCase) && !key.EndsWith("Path", StringComparison.OrdinalIgnoreCase))
                problem($"{what}: {writer} [{section}] {key}={value} is not in invariant culture");
            values[section + "." + key] = value;
        }
        return values;
    }

    static readonly PropertyInfo[] Doubles = typeof(VrProfile).GetProperties().Where(x => x.PropertyType == typeof(double) && x.SetMethod is { IsPublic: true }).ToArray();
    static readonly CultureInfo[] Cultures = [CultureInfo.GetCultureInfo("it-IT"), CultureInfo.GetCultureInfo("sv-SE"), CultureInfo.GetCultureInfo("ar-SA")];

    /// <summary>The five writers' output for a profile.</summary>
    static string[] Writers(VrProfile p) =>
        [ConfigurationWriters.Cheeky(p), ConfigurationWriters.DcsQvCull(p, "C:/cache", emulatedListsMatter: true, null, 0.9), ConfigurationWriters.Ofxr(p, "C:/bin"), ConfigurationWriters.PupilShift(p, 64.5), ConfigurationWriters.QuadViews(p)];

    // ---- The matrix ---------------------------------------------------------------------------------------------------

    /// <summary>The combinations are dealt out in turn to this many tests, which run side by side: as one test the matrix
    /// held up the end of the run.</summary>
    const int MatrixParts = 3;

    static void Matrix(Action<bool, string> require, string workspace, Pc pc, int part)
    {
        var clock = Stopwatch.StartNew();
        var known = File.ReadAllLines(Path.Combine(workspace, "scripts/written-keys.txt")).Where(l => l.Length > 0 && l[0] != '#').ToHashSet(StringComparer.Ordinal);
        var notes = new List<string>(); var dump = Environment.GetEnvironmentVariable("DCSVR_WRITTEN_FILES"); List<string>? written = dump is null ? null : [];
        // Compared with an older build: the routes and options it lacks are left out, so both sample the same combinations.
        var without = (Environment.GetEnvironmentVariable("DCSVR_WRITTEN_WITHOUT") ?? "").Split(';', StringSplitOptions.RemoveEmptyEntries);
        var routes = Routes.Where(x => !without.Contains(x.Name)).ToArray();
        var variants = Variants(pc, notes).Where(x => !without.Any(w => x.Label.StartsWith(w + " ", StringComparison.Ordinal))).ToList();
        var presets = ProfilePresets.All.Select(p => p with { NeuralRuntimePath = p.NeuralRendering ? pc.NeuralDll : p.NeuralRuntimePath }).ToArray();
        var problems = new List<string>();
        void Problem(string text) { if (problems.Count < 5000) problems.Add(text); }
        // Deterministic sample: every option on every route (the preset rotating) and on every preset (the route rotating),
        // every preset on every route as it is, and 400 pairs of switches and choices.
        var combos = new SortedSet<(int Preset, int Route, int Variant, int Second)>();
        for (var v = 0; v < variants.Count; v++)
        {
            for (var r = 0; r < routes.Length; r++) combos.Add(((v + r) % presets.Length, r, v, -1));
            for (var p = 0; p < presets.Length; p++) combos.Add((p, (v + p) % routes.Length, v, -1));
        }
        for (var p = 0; p < presets.Length; p++) for (var r = 0; r < routes.Length; r++) combos.Add((p, r, 0, -1));
        var switches = Enumerable.Range(0, variants.Count).Where(i => variants[i].Label.EndsWith(" flipped", StringComparison.Ordinal) || (variants[i].Label.Contains('=') && !variants[i].Label.Contains("Key=") && !char.IsDigit(variants[i].Label[variants[i].Label.IndexOf('=') + 1]) && variants[i].Label[variants[i].Label.IndexOf('=') + 1] != '-')).ToArray();
        var random = new Random(20261129);
        for (var i = 0; i < 400; i++) combos.Add((random.Next(presets.Length), random.Next(routes.Length), switches[random.Next(switches.Length)], switches[random.Next(switches.Length)]));
        int planned = 0, refused = 0, warned = 0, readiness = 0; var lateRefusals = new SortedSet<string>(StringComparer.Ordinal); var unplanned = 0;
        var invariant = CultureInfo.InvariantCulture; var saved = CultureInfo.CurrentCulture;
        var managed = pc.Service.ManagedRoot;
        var mine = combos.Where((_, i) => i % MatrixParts == part).ToArray();
        foreach (var (presetIndex, routeIndex, variantIndex, second) in mine)
        {
            var (label, change) = variants[variantIndex];
            if (second >= 0) label += " + " + variants[second].Label;
            var what = $"{presets[presetIndex].Id} / {routes[routeIndex].Name} / {label}";
            VrProfile raw;
            try { raw = change(routes[routeIndex].Apply(presets[presetIndex])); if (second >= 0) raw = variants[second].Change(raw); }
            catch (Exception e) { Problem($"{what}: building the profile threw {e.GetType().Name}: {e.Message}"); continue; }
            VrProfile r;
            try
            {
                ProfileValidation.Validate(raw);
                r = ProfileValidation.ResolveFeatures(raw);
                if (ProfileValidation.ResolveFeatures(r) != r) Problem($"{what}: ResolveFeatures is not settled after one pass");
            }
            catch (Exception e) { Problem($"{what}: validation threw {e.GetType().Name}: {e.Message}"); continue; }
            // Saved and loaded: the settings come back as saved (or as the load rules make them), and a second round trip
            // changes nothing.
            // A number that is not finite cannot come from a file or the interface (JSON has no NaN): not saved.
            var finite = Doubles.All(x => double.IsFinite((double)x.GetValue(r)!));
            if (finite) try
            {
                var back = JsonData.Deserialize<VrProfile>(JsonData.Serialize(r));
                if (back != Loaded(r)) Problem($"{what}: save and load changes the profile: {Diff(Loaded(r), back)}");
                else if (JsonData.Deserialize<VrProfile>(JsonData.Serialize(back)) != back) Problem($"{what}: a second save and load changes the profile");
                var node = JsonData.Deserialize<VrProfile>(JsonData.ProfileNode(r).ToJsonString());
                if (node != Loaded(r)) Problem($"{what}: the full profile node does not load back as saved: {Diff(Loaded(r), node)}");
            }
            catch (Exception e) when (e is JsonException or InvalidDataException or NotSupportedException or ArgumentException) { Problem($"{what}: save and load threw {e.GetType().Name}: {e.Message}"); }
            var launch = r.ForLaunch();
            // Invariant culture: the writers give the same text under an Italian, a Swedish (U+2212 minus) and an Arabic Windows.
            string[] reference;
            try { CultureInfo.CurrentCulture = invariant; reference = Writers(launch); }
            catch (Exception e) { Problem($"{what}: a writer threw {e.GetType().Name}: {e.Message}"); CultureInfo.CurrentCulture = saved; continue; }
            if (variantIndex % 5 == 0 || second % 5 == 0)
                foreach (var culture in Cultures)
                {
                    CultureInfo.CurrentCulture = culture;
                    try { var local = Writers(launch); for (var i = 0; i < local.Length; i++) if (local[i] != reference[i]) Problem($"{what}: writer {i} depends on the Windows culture ({culture.Name}): {FirstDifference(reference[i], local[i])}"); }
                    finally { CultureInfo.CurrentCulture = saved; }
                }
            CultureInfo.CurrentCulture = saved;
            // Checks: an option that cannot run on this route says so, and only then.
            var issues = ProfileValidation.Validate(r, pc.Inventory);
            var errors = issues.Where(i => i.Severity == IssueSeverity.Error).ToArray();
            foreach (var (option, on, runs, code) in NeedsWarnings)
            {
                var shown = issues.Any(i => i.Code == code);
                var expected = on(launch) && !launch.Desktop && !runs(launch);
                if (shown != expected) Problem($"{what}: {option} {(expected ? "does not run but Checks does not say so" : "runs (or is off) but Checks warns")} ({code})");
                if (shown) warned++;
            }
            if (!finite) continue;
            // Planned: every option on every route, every pair, every preset as it is; on the other presets every second option.
            if (second < 0 && variantIndex != 0 && presetIndex != (variantIndex + routeIndex) % presets.Length && variantIndex % 2 == 1) { unplanned++; continue; }
            // The plan: built exactly when there is no error, never another exception.
            ApplyPlan plan;
            try { plan = pc.Service.Preview(r, pc.Inventory); }
            catch (InvalidDataException e)
            {
                refused++;
                // Not caught by validation: Checks must still name it (its Files and components or runtime line), or a
                // launch fails with nothing on the Checks page.
                if (errors.Length == 0)
                {
                    lateRefusals.Add(e.Message.Split('\n')[0]);
                    var report = Readiness.Check(r, pc.Inventory, pc.Service);
                    if (!report.Checks.Any(c => c.State == CheckState.Error && c.Id is "deployment" or "runtime"))
                        Problem($"{what}: no validation error and no Checks error, but the plan is refused: {e.Message}");
                }
                continue;
            }
            catch (Exception e) { Problem($"{what}: the plan threw {e.GetType().Name}: {e.Message}"); continue; }
            planned++;
            if (errors.Length > 0) { Problem($"{what}: validation errors ({string.Join(", ", errors.Select(i => i.Code))}) but the plan builds"); continue; }
            if (readiness < 48 && (variantIndex == 0 || variantIndex % 97 == 0))
            {
                readiness++;
                try
                {
                    var report = Readiness.Check(r, pc.Inventory, pc.Service);
                    foreach (var issue in issues.Where(i => i.Severity != IssueSeverity.Info && !report.Checks.Any(c => c.Id == i.Code))) Problem($"{what}: Checks leave out {issue.Code}");
                }
                catch (Exception e) { Problem($"{what}: Checks threw {e.GetType().Name}: {e.Message}"); }
            }
            CheckPlan(what, r, launch, plan, pc, managed, known, Problem);
            written?.Add(what + "\t" + Written(plan, pc.Base) + "\t" + Said(r, issues, pc, variantIndex == 0));
        }
        clock.Stop();
        if (written is not null) File.WriteAllLines($"{dump}.{part + 1}", written);
        Console.WriteLine($"Settings matrix: {variants.Count} options x {presets.Length} presets x {routes.Length} routes sampled to {combos.Count} combinations ({combos.Count(c => c.Second >= 0)} pairs), {mine.Length} of them in part {part + 1} of {MatrixParts}: "
            + $"{planned} planned, {unplanned} checked without a plan, {refused} refused by validation, {warned} not-running warnings, {readiness} Checks runs, {clock.Elapsed.TotalSeconds:0.0} s");
        if (part == 0) foreach (var note in notes) Console.WriteLine("Settings matrix: " + note);
        foreach (var late in lateRefusals) Console.WriteLine("Settings matrix: refused by the plan only (Checks shows it): " + late);
        require(problems.Count == 0, problems.Count + " problem(s), by kind:\n" + string.Join("\n", problems.GroupBy(x => x[(x.IndexOf(": ", StringComparison.Ordinal) + 2)..]).Select(g => $"[{g.Count()}x] {g.First()}").Take(80)));
    }

    static int _plain;
    /// <summary>The fixture's folder and the checkout it is in as "~", however a text spells them (\\, \\\\ or /).</summary>
    static string Plain(string text, string home)
    {
        foreach (var folder in new[] { home, Path.GetFullPath(Path.Combine(home, "..", "..", "..")), AppContext.BaseDirectory.TrimEnd('\\'), Environment.CurrentDirectory })
            foreach (var spelled in new[] { folder.Replace("\\", "\\\\"), folder.Replace('\\', '/'), folder }) text = text.Replace(spelled, "~", StringComparison.OrdinalIgnoreCase);
        return System.Text.RegularExpressions.Regex.Replace(text, @"~(\\{1,2}|/)[0-9a-f]{32}(?=[\\/])", "~");  // each run's own folder
    }

    /// <summary>One hash over what the app says about the profile: its validation, the frame-rate checks and, for a preset as
    /// it is, the whole Checks page.</summary>
    static string Said(VrProfile profile, IEnumerable<ValidationIssue> issues, Pc pc, bool report)
    {
        var checks = report ? Readiness.Check(profile, pc.Inventory, pc.Service).Checks : FramePacing.Checks(profile, pc.Inventory);
        var said = string.Join("\n", issues.Select(i => $"{i.Code}|{i.Severity}|{i.Message}").Concat(checks.Select(c => $"{c.Id}|{c.State}|{c.Title}|{c.Detail}|{c.Guide}")));
        return Convert.ToHexString(System.Security.Cryptography.SHA256.HashData(Encoding.UTF8.GetBytes(Plain(said, pc.Base))))[..16];
    }

    /// <summary>One hash over everything a plan writes and sets (paths, bytes, environment), with the fixture's own folder left
    /// out: two builds of the app write the same files when their lists (DCSVR_WRITTEN_FILES, one a part: .1, .2, .3) are the same.</summary>
    static string Written(ApplyPlan plan, string home)
    {
        // UTF-16 files (OFXR's settings) are read as such, or their paths would not be found; the byte count and BOM stay in the text.
        static string Decoded(byte[] bytes) => bytes.Length > 3 && bytes[0] == 0xFF && bytes[1] == 0xFE || bytes.Length > 3 && bytes[1] == 0 && bytes[3] == 0
            ? "utf-16:" + Encoding.Unicode.GetString(bytes) : Encoding.Latin1.GetString(bytes);
        var all = new StringBuilder();
        foreach (var file in plan.Files.OrderBy(f => f.Path, StringComparer.OrdinalIgnoreCase)) all.Append(Plain(file.Path, home)).Append('\n').Append(Plain(Decoded(file.Content), home)).Append('\0');
        foreach (var (name, value) in plan.LaunchEnvironment.OrderBy(e => e.Key, StringComparer.Ordinal)) all.Append(name).Append('=').Append(Plain(value ?? "", home)).Append('\n');
        if (Environment.GetEnvironmentVariable("DCSVR_WRITTEN_PLAIN") is { Length: > 0 } plain && _plain++ % 400 == 0) File.WriteAllText($"{plain}-{_plain - 1}.txt", all.ToString());
        return Convert.ToHexString(System.Security.Cryptography.SHA256.HashData(Encoding.UTF8.GetBytes(all.ToString())));
    }

    static void CheckPlan(string what, VrProfile r, VrProfile launch, ApplyPlan plan, Pc pc, string managed, HashSet<string> known, Action<string> problem)
    {
        var byName = plan.Files.GroupBy(f => Path.GetFileName(f.Path), StringComparer.OrdinalIgnoreCase).ToDictionary(g => g.Key, g => g.ToArray(), StringComparer.OrdinalIgnoreCase);
        Dictionary<string, string>? Ini(string file)
        {
            if (!byName.TryGetValue(file, out var entries)) return null;
            if (entries.Length > 1) problem($"{what}: {file} planned {entries.Length} times");
            var text = IniFile.Decode(entries[0].Content);
            if (file.Equals("settings.cfg", StringComparison.OrdinalIgnoreCase))
            {
                // The provider's own settings.cfg, then ours: only our part is checked (it comes last and wins).
                var ours = ConfigurationWriters.QuadViews(launch);
                if (!text.EndsWith(ours, StringComparison.Ordinal)) { problem($"{what}: settings.cfg does not end with the profile's Quad Views settings"); return null; }
                text = ours;
            }
            return CheckIni(what, WriterOf.GetValueOrDefault(file) ?? "CpuOpt", text, known, problem);
        }
        var cheeky = Ini("CheekyFoveatedDLSS.ini"); var engine = Ini("DcsQvCull.ini"); var ofxr = Ini("ofxr_bridge.ini"); var pupil = Ini("PupilShift.ini"); var quad = Ini("settings.cfg"); Ini("DcsCpuOpt.ini");
        // Every JSON file parses; every layer named for the launch has its manifest in the profile's layer folder, and
        // every manifest there is named.
        var manifests = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase);
        foreach (var file in plan.Files.Where(f => f.Path.EndsWith(".json", StringComparison.OrdinalIgnoreCase)))
            try
            {
                using var doc = JsonDocument.Parse(file.Content);
                if (doc.RootElement.TryGetProperty("api_layer", out var layer)) manifests[layer.GetProperty("name").GetString()!] = file.Path;
            }
            catch (JsonException e) { problem($"{what}: {Path.GetFileName(file.Path)} is not valid JSON: {e.Message}"); }
        var env = plan.LaunchEnvironment;
        var enabled = env.TryGetValue("XR_ENABLE_API_LAYERS", out var list) ? list.Split(';', StringSplitOptions.RemoveEmptyEntries) : [];
        if (!enabled.ToHashSet(StringComparer.OrdinalIgnoreCase).SetEquals(manifests.Keys)) problem($"{what}: layers enabled ({string.Join(";", enabled)}) are not the manifests planned ({string.Join(";", manifests.Keys)})");
        if (enabled.Length != enabled.Distinct(StringComparer.OrdinalIgnoreCase).Count()) problem($"{what}: a layer is enabled twice");
        // options.lua: still a valid options table, each recorded change as installed.
        foreach (var file in plan.Files.Where(f => f.LuaChanges is not null))
            try
            {
                var lua = new LuaOptions(Encoding.UTF8.GetString(file.Content));
                foreach (var c in file.LuaChanges!) if (LuaOptions.NormalizeLiteral(lua.Get(c.Path.Split('.'))) != LuaOptions.NormalizeLiteral(c.InstalledRaw)) problem($"{what}: options.lua {c.Path} is not the recorded value");
                if (launch.Desktop && file.LuaChanges!.Any(c => c.Path is not ("miscellaneous.launcher" or "sound.main_layout"))) problem($"{what}: Optimizations only changes DCS's VR or graphics settings: {string.Join(", ", file.LuaChanges!.Select(c => c.Path))}");
            }
            catch (InvalidDataException e) { problem($"{what}: options.lua does not parse after the plan: {e.Message}"); }
        // Files present exactly when what reads them runs.
        void Present(string file, bool expected) { if (byName.ContainsKey(file) != expected) problem($"{what}: {file} {(expected ? "missing" : "written although nothing reads it")}"); }
        Present("CheekyFoveatedDLSS.ini", launch.UsesCheeky);
        Present("settings.cfg", launch.UsesBundledQuadViews);
        Present("ofxr_bridge.ini", launch.FrameGen != FrameGeneration.Off || launch.UsesHeadsetPanel || launch.UsesHeadTurnCompensation);
        Present("PupilShift.ini", launch.UsesPerceptionLayer);
        Present("DcsQvCull.ini", launch.UsesEngineModule);
        Present("DcsCpuOpt.ini", launch.UsesCpuOpt && launch.UsesEngineModule);
        // A route that cannot run an option: it is off in the files.
        if (launch.Desktop)
        {
            if (manifests.Count > 0 || byName.ContainsKey("dxgi.dll")) problem($"{what}: Optimizations only installs OpenXR layers or Cheeky");
            foreach (var key in env.Keys.Where(k => k.StartsWith("XR_", StringComparison.Ordinal))) problem($"{what}: Optimizations only sets {key}");
        }
        if (r.Runtime == RuntimeKind.VirtualDesktop && (r.Gaze != GazeMode.Fixed && !r.QuestPro && !r.MetaLink || r.FoveaSource != FoveaSource.Profile)) problem($"{what}: Quest 3 VD keeps an eye-tracked focus or Pimax Play's values");
        if (r.SteamVrHeadset && (r.Runtime != RuntimeKind.SboysSteamVr || r.FoveaSource != FoveaSource.Profile) || r.MetaLink && (r.Runtime != RuntimeKind.VirtualDesktop || r.QuestPro)) problem($"{what}: a route's mark is kept off its route, or with another headset's values");
        if (r.Runtime != RuntimeKind.Pimax && r.QuadViews == QuadProvider.PimaxNative) problem($"{what}: Pimax native Quad Views kept on another route");
        if (quad is not null)
        {
            Expect(quad, "exe:DCS.force_no_eye_tracking", launch.Gaze == GazeMode.Fixed ? "1" : "0");
            Expect(quad, "exe:DCS.dcsvr_two_layers", launch.UsesFoveatedFrameGen ? "2" : "0");
            Expect(quad, "exe:DCS.dcsvr_far_depth", launch.UsesFarDepth ? "1" : "0");
            Expect(quad, "exe:DCS.turbo_mode", launch.UsesQuadTurbo ? "1" : "0");
            if (quad.GetValueOrDefault("exe:DCS.dcsvr_edge_rim") != (launch.HeadTurnCompensation && launch.FrameGen == FrameGeneration.Off ? "2" : null)) problem($"{what}: Quad Views' soft edge does not follow Fast head-turn compensation without frame generation");
            if (engine is not null) Expect(engine, "Perception.FarDepthExport", quad.GetValueOrDefault("exe:DCS.dcsvr_far_depth") ?? "");
        }
        if (ofxr is not null)
        {
            Expect(ofxr, "ofxr.enabled", launch.FrameGen == FrameGeneration.Off ? "0" : "1");
            Expect(ofxr, "ofxr.foveated_layers", launch.UsesFoveatedFrameGen ? "1" : "0");
            Expect(ofxr, "ofxr.hud_symbology", launch.UsesSymbologyLayer ? "1" : "0");
            if (ofxr.GetValueOrDefault("ofxr.edge_lead") != (launch.HeadTurnCompensation ? "1" : null)
                || ofxr.GetValueOrDefault("ofxr.edge_rim") != (launch.HeadTurnCompensation && (launch.UsesFoveatedFrameGen || quad?.ContainsKey("exe:DCS.dcsvr_edge_rim") == true) ? "2" : null))
                problem($"{what}: OFXR's Fast head-turn compensation keys do not follow the option");
            var helmet = launch.UsesSymbologyLayer ? launch.FrameGenHelmetSymbols : HelmetSymbols.Off;
            if (ofxr.GetValueOrDefault("ofxr.hud_helmet_whole") != (helmet == HelmetSymbols.Off ? null : helmet == HelmetSymbols.Best ? "1" : "0")
                || ofxr.GetValueOrDefault("ofxr.hud_helmet_pair_relative") != (helmet == HelmetSymbols.Off ? null : "1"))
                problem($"{what}: incorrect helmet options for {helmet}");
            if (quad is null && launch.UsesFoveatedFrameGen) problem($"{what}: foveated frame generation without the bundled Quad Views' half");
        }
        if (pupil is not null)
        {
            Expect(pupil, "PupilShift.Enabled", launch.UsesPupilShift ? "1" : "0");
            Expect(pupil, "DepthBoost.Enabled", launch.UsesDepthBoost ? "1" : "0");
        }
        if (engine is not null)
        {
            Expect(engine, "General.PerceptionOnly", launch.EngineOptimizations ? "0" : "1");
            Expect(engine, "Perception.CockpitTrueIpd", launch.UsesDepthBoost ? "1" : "0");
            Expect(engine, "Perception.SymbologyExport", launch.UsesSymbologyLayer ? "1" : "0");
            Expect(engine, "Views.LampLight", launch.UsesEvenLights && launch.EvenLightsCity ? "1" : "0");
            Expect(engine, "Color.StarSize", launch.UsesEvenLights && launch.EvenLightsStars ? "1" : "0");
            Expect(engine, "Views.SunGlare", launch.UsesEvenLights && launch.EvenLightsSun ? "1" : "0");
            // GitHub #64: the helmet's symbols alone with frame generation in VR and Sharp HUD off.
            if (engine.GetValueOrDefault("Perception.SymbologyHelmetOnly") != (launch.UsesHelmetSymbology ? "1" : null)) problem($"{what}: SymbologyHelmetOnly does not follow frame generation without Sharp HUD");
            if (launch.UsesDepthBoost && pupil is null) problem($"{what}: Depth boost's engine half without the pupil shift layer");
            if (engine.ContainsKey("Views.ThreeViews")) problem($"{what}: the parked Three views key is written");
        }
        if (cheeky is not null)
        {
            Expect(cheeky, "CheekyFoveatedDLSS.Enabled", launch.UsesFoveatedDlss ? "1" : "0");
            Expect(cheeky, "CheekyFoveatedDLSS.NrEnabled", launch.NeuralRendering ? "1" : "0");
            if (env.GetValueOrDefault("DCSVR_QUAD_FOCUS") != (launch.UsesQuadFocus ? "1" : "0")) problem($"{what}: DCSVR_QUAD_FOCUS does not follow the focus adapter");
        }
        if (launch.UsesCheeky && launch.QuadViews != QuadProvider.None && !launch.UsesQuadFocus) problem($"{what}: Cheeky with Quad Views but without the focus adapter");
        void Expect(Dictionary<string, string> ini, string key, string value)
        {
            if (!ini.TryGetValue(key, out var actual)) problem($"{what}: {key} missing");
            else if (actual != value) problem($"{what}: {key}={actual}, expected {value}");
        }
    }

    static string Diff(VrProfile expected, VrProfile actual)
    {
        var a = JsonData.ProfileNode(expected); var b = JsonData.ProfileNode(actual);
        return string.Join(", ", a.Select(kv => kv.Key).Union(b.Select(kv => kv.Key)).Where(k => !System.Text.Json.Nodes.JsonNode.DeepEquals(a[k], b[k])).Select(k => $"{k}: {a[k]?.ToJsonString() ?? "absent"} -> {b[k]?.ToJsonString() ?? "absent"}").Take(6));
    }

    static string FirstDifference(string a, string b)
    {
        var la = a.Split('\n'); var lb = b.Split('\n');
        for (var i = 0; i < Math.Min(la.Length, lb.Length); i++) if (la[i] != lb[i]) return $"'{la[i].Trim()}' vs '{lb[i].Trim()}'";
        return "length differs";
    }

    // ---- Live mode ----------------------------------------------------------------------------------------------------

    static void Live(Action<bool, string> require, string workspace, string root)
    {
        var clock = Stopwatch.StartNew();
        var problems = new List<string>(); var applied = 0; var waited = 0; var written = 0;
        for (var routeIndex = 0; routeIndex < Routes.Length; routeIndex++)
        {
            var pc = MakePc(workspace, Path.Combine(root, "settings-matrix-live"), "route" + routeIndex, live: true);
            // Every component that reads a live file: frame generation, the engine module, the pupil shift layer, Visual
            // realism, 3D audio and (with Quad Views) DLSS 5 on the focus area.
            var basis = ProfileValidation.ResolveFeatures(Routes[routeIndex].Apply(ProfilePresets.All[5] with
            {
                Id = "matrix-live", NeuralRuntimePath = pc.NeuralDll, EngineOptimizations = true, PupilShift = true, DepthBoost = true, ColorMode = ColorMode.Fix, GazeDof = true, GVision = true,
                BinauralAudio = true, PeripheryStability = true, FarDepth = true, FoveaSource = FoveaSource.Profile, RefreshFromHeadset = false,
            }));
            if (basis.QuadViews == QuadProvider.None) basis = basis with { QuadViews = QuadProvider.QuadViewsFoveated };
            basis = ProfileValidation.ResolveFeatures(basis);
            var sync = pc.Service.SyncApplied(basis, pc.Inventory);
            if (sync.Kind != LaunchSyncKind.Applied) { problems.Add($"{Routes[routeIndex].Name}: the base profile does not apply: {sync.Message}"); continue; }
            // Each live setting on two of the six routes (rotating), so every route sees a third of them.
            foreach (var field in LiveSettings.Fields.Where((_, i) => (i + routeIndex) % 3 == 0))
            {
                var prop = typeof(VrProfile).GetProperty(char.ToUpperInvariant(field.Name[0]) + field.Name[1..]);
                if (prop is null) { problems.Add($"live field {field.Name} is not a profile property"); continue; }
                var draft = LiveChange(basis, prop);
                if (draft is null || draft == basis) continue;
                var what = $"{Routes[routeIndex].Name} / {field.Name}";
                if (ProfileValidation.Validate(draft, pc.Inventory).Any(i => i.Severity == IssueSeverity.Error)) continue;
                LiveApplyResult result;
                try { result = pc.Service.ApplyLive(draft, pc.Inventory); }
                catch (Exception e) { problems.Add($"{what}: ApplyLive threw {e.GetType().Name}: {e.Message}"); continue; }
                applied += result.Applied.Count(a => a == field.Name); waited += result.Waiting.Count(a => a == field.Name); written += result.Written.Count;
                // What a full apply of the same draft writes: the files Live mode wrote hold its values (Cheeky's INI the
                // values DCS Control owns), and so do the files of every setting reported as in effect.
                var full = pc.Service.Preview(draft, pc.Inventory);
                var files = result.Written.Concat(result.Applied.SelectMany(a => LiveSettings.Find(a)?.In ?? [])
                    .Select(f => full.Files.FirstOrDefault(x => Path.GetFileName(x.Path).Equals(f, StringComparison.OrdinalIgnoreCase))?.Path).OfType<string>()).Distinct(StringComparer.OrdinalIgnoreCase);
                foreach (var path in files)
                {
                    var planned = full.Files.FirstOrDefault(f => Path.GetFullPath(f.Path).Equals(Path.GetFullPath(path), StringComparison.OrdinalIgnoreCase));
                    if (planned is null) { problems.Add($"{what}: Live mode wrote {Path.GetFileName(path)}, which a full apply does not write"); continue; }
                    var want = IniFile.Parse(IniFile.Decode(planned.Content)); var have = IniFile.Parse(IniFile.Decode(File.ReadAllBytes(path)));
                    var keys = LiveSettings.SelfWritten(Path.GetFileName(path)) ? (IEnumerable<string>)(planned.IniValues ?? want).Keys : want.Keys.Union(have.Keys, StringComparer.OrdinalIgnoreCase);
                    // The soft edge of Fast head-turn compensation comes with the next start (LiveSettings.PartlyFields).
                    if (field.Name == "headTurnCompensation" && LiveSettings.PartlyFields(basis).Contains(field.Name)) keys = keys.Where(k => !k.EndsWith("edge_rim", StringComparison.Ordinal));
                    var differ = keys.Where(k => want.GetValueOrDefault(k) != have.GetValueOrDefault(k)).Take(5).ToArray();
                    if (differ.Length > 0) problems.Add($"{what}: {Path.GetFileName(path)} after Live mode differs from a full apply: " + string.Join(", ", differ.Select(k => $"{k}={have.GetValueOrDefault(k) ?? "absent"} (apply: {want.GetValueOrDefault(k) ?? "absent"})")));
                }

            }
            try { pc.Service.RestoreOriginals(); } catch (Exception e) { problems.Add($"{Routes[routeIndex].Name}: Back to stock DCS threw {e.Message}"); }
        }
        clock.Stop();
        Console.WriteLine($"Settings matrix Live: {LiveSettings.Fields.Count} live settings x {Routes.Length} routes: {applied} applied live, {waited} wait for the launch, {written} file writes, {clock.Elapsed.TotalSeconds:0.0} s");
        require(applied >= 40, $"Live mode applied only {applied} changes: the comparison would be empty");
        require(problems.Count == 0, problems.Count + " problem(s):\n" + string.Join("\n", problems.Distinct().Take(60)));
    }

    /// <summary>The base profile with one live setting changed to another accepted value.</summary>
    static VrProfile? LiveChange(VrProfile basis, PropertyInfo prop)
    {
        var type = prop.PropertyType; var value = prop.GetValue(basis);
        object? next = value switch
        {
            bool b => !b,
            int i => prop.Name switch { nameof(VrProfile.FocusDlssPreset) => i == 11 ? 12 : 11, nameof(VrProfile.NvidiaFlowScale) => i == 50 ? 75 : 50, nameof(VrProfile.PanelGamut) => i == 1 ? 2 : 1, _ => i + (i >= 2 ? -1 : 1) },
            double d => Math.Round(d * 0.9 + (d == 0 ? 0.1 : 0), 6),
            Enum e => Enum.GetValues(type).Cast<object>().Where(x => !x.Equals(e)).FirstOrDefault(x => !(type == typeof(PeripheryDlssPreset) && ((PeripheryDlssPreset)x is PeripheryDlssPreset.K or PeripheryDlssPreset.M or PeripheryDlssPreset.Off))),
            string s when prop.Name.EndsWith("Key", StringComparison.Ordinal) => s == "116:6" ? "115:6" : "116:6",
            string s when prop.Name == nameof(VrProfile.CockpitSpaceFamily) => s == "framed" ? "bubble" : "framed",
            _ => null,
        };
        if (next is null) return null;
        object o = basis with { };
        prop.SetValue(o, next);
        return (VrProfile)o;
    }
}
