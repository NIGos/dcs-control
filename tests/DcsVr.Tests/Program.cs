using System.Diagnostics;
using System.IO.Compression;
using System.Text;
using DcsVr.Core;

if (args.FirstOrDefault() == "--environment-child") { Console.Write(Environment.GetEnvironmentVariable("XR_RUNTIME_JSON") + "|" + Environment.GetEnvironmentVariable("XR_ENABLE_API_LAYERS")); return 0; }
// --require-all: a release run, where a test that cannot run is a failure, not a pass (scripts/test-release.ps1 with
// -NeuralRuntime). Any other argument is the repository root.
var requireAll = args.Contains("--require-all");
var workspace = Path.GetFullPath(args.FirstOrDefault(a => !a.StartsWith("--", StringComparison.Ordinal)) ?? ".");
if (!File.Exists(Path.Combine(workspace, "Directory.Build.props"))) { Console.Error.WriteLine("Run from the repository root, or pass it as the first argument: " + workspace); return 2; }
// Each run gets its own folder (runs may overlap); a failed run's is kept to inspect, but only the newest few: every run
// used to leave one behind (80 GB of them). A run holds run.lock in its folder open, unshared, while it lives: a folder
// whose lock cannot be opened belongs to a run still going and is never pruned, nor is one touched in the last hour.
var testsRoot = Path.Combine(workspace, "artifacts/tests");
const string RunLock = "run.lock";
PruneRuns(testsRoot, 3, DateTime.UtcNow.AddHours(-1));
void PruneRuns(string folder, int keep, DateTime olderThan)
{
    if (!Directory.Exists(folder)) return;
    foreach (var old in new DirectoryInfo(folder).EnumerateDirectories().OrderByDescending(d => d.LastWriteTimeUtc).Skip(keep).Where(d => d.LastWriteTimeUtc < olderThan))
        try
        {
            var lockPath = Path.Combine(old.FullName, RunLock);
            if (File.Exists(lockPath)) using (new FileStream(lockPath, FileMode.Open, FileAccess.ReadWrite, FileShare.None)) { }
            // Some fixtures are read-only files, which Delete(true) refuses.
            foreach (var file in old.EnumerateFiles("*", SearchOption.AllDirectories)) file.Attributes = FileAttributes.Normal;
            old.Delete(true);
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException) { }
}
var root = Path.Combine(testsRoot, Guid.NewGuid().ToString("N")); Directory.CreateDirectory(root);
// Held until the process exits (rooted, never disposed or finalized): concurrent runs see this folder as in use.
System.Runtime.InteropServices.GCHandle.Alloc(new FileStream(Path.Combine(root, RunLock), FileMode.CreateNew, FileAccess.ReadWrite, FileShare.None));
var tests = new List<(string Name, Action Test)>();
Readiness.ActiveRouteProvider = () => new(null, "Test fixture: no running headset route.", TrackingKind.Unknown);
PimaxFovea.SettingsPath = Path.Combine(root, "no-pimax-play/global.json"); // never the build machine's Pimax Play settings
HeadsetRefresh.PimaxLogFolder = Path.Combine(root, "no-pimax-logs"); HeadsetRefresh.PimaxRuntimeFolder = Path.Combine(root, "no-pimax-runtime"); HeadsetRefresh.SteamVrSettings = Path.Combine(root, "no-steamvr.vrsettings");
GpuInfo.Adapters = () => [new("NVIDIA GeForce RTX 4090", "NVIDIA", "32.0.15.0")]; // the verified pipeline's card, never the build machine's
NvidiaSettings.ThreadedOptimizationForDcs = () => new(ThreadedOptimization.Auto, false); // nor its driver settings
NvidiaSettings.MfaaForDcs = () => new(false, false);
NvidiaSettings.DlssPresetForDcs = () => null; // no forced DLSS preset, whatever the build machine's NVIDIA App sets
LaunchSafety.CurrentJob = () => default; // never the job object the test runner itself may run in
DcsProcess.Provider = () => []; // never a DCS running on the build machine; the refusal tests set a fake one
// A test that cannot run here calls Skip(reason) and returns: it is listed with its reason at the end of the run.
var skipped = new List<(string Test, string Reason)>(); var currentTest = "";
void Skip(string reason) { skipped.Add((currentTest, reason)); Console.WriteLine("SKIP " + currentTest + ": " + reason); }
void Test(string name, Action action) => tests.Add((name, action));
void Require(bool value, string message = "Assertion failed") { if (!value) throw new Exception(message); }
// Binaural audio: the SOFA -> .dcshrtf converter (HrtfTests.cs).
DcsVr.Tests.HrtfTests.Register(Test, Require, workspace);
// SOFA import: the reader, the hrtf-convert command and the generic set (SofaTests.cs).
DcsVr.Tests.SofaTests.Register(Test, Require, Skip, workspace, root);
void Throws<T>(Action action) where T : Exception { try { action(); } catch (T) { return; } throw new Exception("Expected " + typeof(T).Name); }
string DeferredOfxr = Path.Combine(workspace, "artifacts/native/ofxr-djules75/XR_APILAYER_XRFrameBridge_diagnostic.dll");
string Make(string relative, string text) { var path = PathPolicy.UnderRoot(root, relative); AtomicFile.WriteText(path, text); return path; }
string Zip(string relative, params (string Name, string Content)[] entries)
{
    var path = PathPolicy.UnderRoot(root, relative); Directory.CreateDirectory(Path.GetDirectoryName(path)!);
    using var zip = ZipFile.Open(path, ZipArchiveMode.Create);
    foreach (var e in entries) { var entry = zip.CreateEntry(e.Name); using var writer = new StreamWriter(entry.Open()); writer.Write(e.Content); }
    return path;
}
Test("Test-folder pruning skips a run still going (its lock held) and folders touched in the last hour", () =>
{
    var runs = Path.Combine(root, "prune-runs");
    string Run(string name, bool withLock, DateTime touched)
    {
        var folder = Path.Combine(runs, name); Directory.CreateDirectory(folder); File.WriteAllText(Path.Combine(folder, "fixture.txt"), "x");
        if (withLock) File.WriteAllText(Path.Combine(folder, RunLock), "");
        Directory.SetLastWriteTimeUtc(folder, touched); return folder;
    }
    var held = Run("held", true, DateTime.UtcNow.AddDays(-2)); var finished = Run("finished", true, DateTime.UtcNow.AddDays(-2));
    var noLock = Run("older-version", false, DateTime.UtcNow.AddDays(-3)); var recent = Run("recent", false, DateTime.UtcNow.AddMinutes(-5));
    using (new FileStream(Path.Combine(held, RunLock), FileMode.Open, FileAccess.ReadWrite, FileShare.None)) PruneRuns(runs, 0, DateTime.UtcNow.AddHours(-1));
    Require(Directory.Exists(held) && Directory.Exists(recent) && !Directory.Exists(finished) && !Directory.Exists(noLock), "Only finished runs older than an hour go");
    Require(File.Exists(Path.Combine(root, RunLock)), "This run holds its own lock");
    Throws<IOException>(() => new FileStream(Path.Combine(root, RunLock), FileMode.Open, FileAccess.ReadWrite, FileShare.None).Dispose());
});
const string Lua = "-- preserve comment\r\noptions = { VR = {enable=false, openxr_quadView = true}, graphics = { Upscaling = \"DLSS\", maxFPS=89, }, [\"other\"] = { [1]=\"a\", }, }";
Test("Lua existing replacement preserves unrelated text", () => { var patched = new LuaOptions(Lua).Set(["VR", "openxr_quadView"], false); Require(patched == Lua.Replace("openxr_quadView = true", "openxr_quadView = false")); });
Test("Lua missing field in table without trailing comma", () => { var p = new LuaOptions(Lua).Set(["VR", "openxr_eyeGaze"], true); Require(new LuaOptions(p).Get("VR", "openxr_eyeGaze") == "true"); Require(p.Contains("\r\n")); });
Test("Lua empty table insertion", () => Require(new LuaOptions(new LuaOptions("options={VR={}}").Set(["VR", "enable"], true)).Get("VR", "enable") == "true"));
Test("Lua strings escape quotes and backslashes", () => { var value = "a\\b\"c\n"; var patched = new LuaOptions(Lua).Set(["graphics", "Upscaling"], value); Require(new LuaOptions(patched).Get("graphics", "Upscaling")!.Contains("\\n")); });
Test("Lua rejects execution", () => Throws<InvalidDataException>(() => new LuaOptions("options = os.execute('test')")));
Test("Lua rejects trailing executable code", () => Throws<InvalidDataException>(() => new LuaOptions("options={}\nos.execute('test')")));
Test("Lua rejects duplicate keys", () => Throws<InvalidDataException>(() => new LuaOptions("options={VR={enable=true,enable=false}}")));
Test("Lua refuses replacing a table", () => Throws<InvalidDataException>(() => new LuaOptions(Lua).Set(["VR"], false)));
Test("Lua BOM and long comments", () => Require(new LuaOptions("\uFEFF--[[hello]]\noptions={VR={enable=true}}").Get("VR", "enable") == "true"));
Test("Lua actual DCS parse and patch without writing", () =>
{
    // Reads this PC's own options.lua: only on request, so the run never depends on the build machine.
    if (Environment.GetEnvironmentVariable("DCSVR_TEST_REAL_OPTIONS") != "1") { Skip("reads the real Saved Games options.lua (set DCSVR_TEST_REAL_OPTIONS=1)"); return; }
    var path = Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.UserProfile), "Saved Games/DCS/Config/options.lua");
    if (!File.Exists(path)) { Skip("no " + path); return; }
    var before = Hashing.FileSha256(path); var text = File.ReadAllText(path); var patch = LuaOptions.Patch(text, new Dictionary<string, object> { ["VR.openxr_quadView"] = false, ["VR.openxr_eyeGaze"] = false, ["VR.enable"] = true });
    Require(new LuaOptions(patch).Get("VR", "openxr_quadView") == "false"); Require(before == Hashing.FileSha256(path));
});
foreach (var unsafePath in new[] { "../outside", "a/../../outside", @"..\outside", @"C:\outside", "file:stream", "CON.txt", "a/NUL", "LPT1.bin", "name.", "name ", "a//b" })
    Test("Reject unsafe path " + unsafePath, () => Throws<InvalidDataException>(() => PathPolicy.UnderRoot(root, unsafePath)));
Test("ZIP extracts ordinary nested files", () => { var z = Zip("normal.zip", ("a/", ""), ("a/test.txt", "hello")); var d = Path.Combine(root, "unzipped"); ComponentCache.ExtractZip(z, d); Require(File.ReadAllText(Path.Combine(d, "a/test.txt")) == "hello"); });
Test("ZIP validates all paths before extraction", () => { var z = Zip("hostile.zip", ("valid.txt", "first"), ("../outside.txt", "bad")); var d = Path.Combine(root, "hostile"); Throws<InvalidDataException>(() => ComponentCache.ExtractZip(z, d)); Require(!Directory.Exists(d)); });
Test("ZIP rejects case-insensitive duplicate paths", () => { var z = Zip("duplicate.zip", ("A.txt", "1"), ("a.txt", "2")); Throws<InvalidDataException>(() => ComponentCache.ExtractZip(z, Path.Combine(root, "duplicate"))); });
Test("ZIP rejects symbolic links", () =>
{
    var z = Zip("symlink.zip", ("link", "target")); using (var a = ZipFile.Open(z, ZipArchiveMode.Update)) a.Entries[0].ExternalAttributes = unchecked((int)0xA0000000);
    Throws<InvalidDataException>(() => ComponentCache.ExtractZip(z, Path.Combine(root, "symlink")));
});
Test("Package digest rejects modified archive", () => { var z = Zip("digest.zip", ("a", "b")); Throws<InvalidDataException>(() => new ComponentCache(Path.Combine(root, "digest-cache")).Import(PackageCatalog.Get("ofxr"), z)); });
foreach (var package in PackageCatalog.All)
    Test("Official package integrity " + package.Id, () => { var archive = Path.Combine(workspace, ".cache/packages", package.ArchiveName); Require(Hashing.FileSha256(archive) == package.Sha256); var d = new ComponentCache(Path.Combine(root, "package-cache")).Import(package, archive); Require(Directory.EnumerateFiles(d, "*", SearchOption.AllDirectories).Any()); });
Test("Profile compatibility rejects Cheeky plus Pimax native Quad Views", () => Require(ProfileValidation.Validate(new() { NeuralRendering = true }).Any(i => i.Code == "quad-cheeky" && i.Severity == IssueSeverity.Error)));
Test("Foveated Super Resolution is stereo only: Quad Views turns it off and never deploys Cheeky for it", () =>
{
    foreach (var provider in new[] { QuadProvider.QuadViewsFoveated, QuadProvider.PimaxNative })
    {
        var p = new VrProfile { QuadViews = provider, FoveatedDlss = true, QuadFocusAdapter = true };
        Require(!p.UsesFoveatedDlss && !p.UsesCheeky && !p.UsesQuadFocus, provider + ": ignored with Quad Views");
        Require(!ProfileValidation.Validate(p).Any(i => i.Code.StartsWith("quad-")), provider + ": no Cheeky error, DLSS is simply off");
        Require(ProfileValidation.ResolveFeatures(p) is { FoveatedDlss: false, QuadFocusAdapter: false } r && r.QuadViews == provider, provider + ": settled to DLSS off, provider kept");
    }
    var dlss5 = ProfileValidation.ResolveFeatures(ProfilePresets.All[5] with { FoveatedDlss = true });
    Require(dlss5 is { FoveatedDlss: false, NeuralRendering: true, UsesQuadFocus: true }, "DLSS 5 with Quad Views keeps the focus adapter without Foveated Super Resolution");
    Require(ConfigurationWriters.Cheeky(ProfilePresets.All[5] with { FoveatedDlss = true }).Split('\n').Any(l => l.Trim() == "Enabled=0"), "A Quad Views profile never writes Enabled=1");
    var stereo = new VrProfile { QuadViews = QuadProvider.None, FoveatedDlss = true };
    Require(stereo.UsesFoveatedDlss && stereo.UsesCheeky && ProfileValidation.ResolveFeatures(stereo).FoveatedDlss && ConfigurationWriters.Cheeky(stereo).Split('\n').Any(l => l.Trim() == "Enabled=1"), "Stereo keeps it");
    var exe = Make("qv-foveated-only/bin/DCS.exe", "fixture"); var options = Make("qv-foveated-only/options.lua", Lua);
    var runtime = Make("qv-foveated-only/runtime.json", "{\"runtime\":{\"library_path\":\"runtime.dll\"}}"); Make("qv-foveated-only/runtime.dll", "fixture");
    var plan = new DeploymentPlanner(new(null, null, null, Path.Combine(workspace, "external/quadviews/bin/x64/Release")))
        .Build(new VrProfile { QuadViews = QuadProvider.QuadViewsFoveated, FoveatedDlss = true, QuadFocusAdapter = true }, new() { DcsExecutable = exe, OptionsPath = options, PimaxRuntime = runtime }, Path.Combine(root, "qv-foveated-only/managed"));
    Require(plan.LaunchEnvironment["DCSVR_QUAD_FOCUS"] == "0" && !plan.Files.Any(f => f.Path.Contains("CheekyFoveatedDLSS", StringComparison.OrdinalIgnoreCase) || f.Path.EndsWith("dxgi.dll", StringComparison.OrdinalIgnoreCase)), "No Cheeky files for Quad Views + Foveated Super Resolution alone");
});
Test("Sboys cannot use native Pimax Quad Views", () => Require(ProfileValidation.Validate(new() { Runtime = RuntimeKind.SboysSteamVr }).Any(i => i.Code == "quad-runtime")));
Test("Unknown profile schema and invalid numbers rejected", () => { var p = new VrProfile { SchemaVersion = 99, FoveaWidth = double.NaN, NeuralIntensity = 2 }; Require(ProfileValidation.Validate(p).Count(i => i.Severity == IssueSeverity.Error) == 3); });
Test("Optical flow checks only with NVIDIA frame generation (their fold is hidden otherwise)", () =>
{
    var bad = new VrProfile { NvidiaFlowScale = 60, FlowPreset = (NvidiaFlowPreset)9 };
    bool Flow(VrProfile p) => ProfileValidation.Validate(p).Any(i => i.Code is "flow-scale" or "flow-preset");
    Require(Flow(bad with { FrameGen = FrameGeneration.Nvidia }), "NVIDIA: checked");
    Require(!Flow(bad with { FrameGen = FrameGeneration.FidelityFx }), "FidelityFX: not checked");
    Require(!Flow(bad with { FrameGen = FrameGeneration.Off }), "Off: not checked");
});
Test("Profile JSON roundtrip", () => Require(JsonData.Deserialize<VrProfile>(JsonData.Serialize(ProfilePresets.All[1])) == ProfilePresets.All[1]));
Test("Advanced DLSS 5 tuning reaches the renderer", () =>
{
    var profile = ProfilePresets.All[5] with { DeveloperOptions = true, NeuralIntensity = .6, NeuralLocalTone = 1.3, NeuralLocalStructure = .8, NeuralSkinStructure = 1.1, NeuralAutomaticMask = true, NeuralUiCorrection = true,
        NeuralColorStrength = 1.2, NeuralTransferStrength = .9, NeuralPaperWhiteScale = 2, NeuralDepth = NeuralDepthMode.Reversed, NeuralMotionScaleX = -1, NeuralMotionScaleY = 1 };
    var ini = ConfigurationWriters.Cheeky(profile);
    foreach (var expected in new[] { "NrIntensity=0.6", "NrLocalToneStrength=1.3", "NrLocalStructureStrength=0.8", "NrSkinStructureStrength=1.1", "NrAutomaticMask=1", "NrUiCorrection=1", "NrColorStrength=1.2", "NrHdrTransferStrength=0.9", "NrPaperWhiteScale=2", "NrDepthConvention=2", "NrMotionScaleXMultiplier=-1", "NrMotionScaleYMultiplier=1" }) Require(ini.Contains(expected), expected);
    Require(JsonData.Deserialize<VrProfile>(JsonData.Serialize(profile)) == profile);
});
Test("Neural tuning validates all runtime ranges", () =>
{
    var p = new VrProfile { NeuralLocalTone=3, NeuralLocalStructure=-1, NeuralSkinStructure=double.NaN, NeuralColorStrength=3, NeuralTransferStrength=-1, NeuralPaperWhiteScale=0, NeuralMotionScaleX=5, NeuralMotionScaleY=-5, NeuralDepth=(NeuralDepthMode)7 };
    Require(ProfileValidation.Validate(p).Count(i => i.Severity == IssueSeverity.Error) == 9);
});
Test("Neural ABI compatibility is explicit", () =>
{
    Require(NativeBinary.SupportsNeuralContract("310,8,0,0") && NativeBinary.SupportsNeuralContract("310.8.0.0") && NativeBinary.SupportsNeuralContract("310,9,16,0"));
    foreach (var version in new string?[] { null, "310.2.1.0", "310.10.0.0", "311.0.0.0", "junk", "310.80.0.0", "310.90.0.0" }) Require(!NativeBinary.SupportsNeuralContract(version));
});
Test("Unknown JSON settings rejected", () => Throws<System.Text.Json.JsonException>(() => JsonData.Deserialize<VrProfile>("{\"fakeSetting\":1}")));
Test("Cheeky uses real settings schema", () => { var schema = File.ReadAllText(Path.Combine(workspace, "external/cheeky/uevr/settings_fields.inc")); foreach (var key in ConfigurationWriters.Cheeky(new()).Split('\n').Where(l => l.Contains('=')).Select(l => l.Split('=')[0].Trim()).Where(k => k != "SchemaVersion")) Require(schema.Contains(key, StringComparison.Ordinal), key); });
Test("The headset panel's corner is written for OFXR, upper right unless chosen (also for a profile saved without it)", () =>
{
    Require(ConfigurationWriters.Ofxr(new() { FrameGen = FrameGeneration.Nvidia }).Contains("panel_position=upper_right"), "the default is where the panel always was");
    foreach (var (corner, name) in new[] { (PanelPosition.UpperLeft, "upper_left"), (PanelPosition.LowerRight, "lower_right"), (PanelPosition.LowerLeft, "lower_left") })
        Require(ConfigurationWriters.Ofxr(new() { FrameGen = FrameGeneration.Nvidia, HeadsetPanelPosition = corner }).Contains("panel_position=" + name), corner.ToString());
    // The FPS counter keeps its own key: off does not move or hide the panel.
    var counterOff = ConfigurationWriters.Ofxr(new() { FrameGen = FrameGeneration.Nvidia, ShowOverlay = false, HeadsetPanelPosition = PanelPosition.LowerLeft });
    Require(counterOff.Contains("\nposition=off") && counterOff.Contains("panel_position=lower_left"));
    var saved = JsonData.Serialize(new VrProfile { HeadsetPanelPosition = PanelPosition.LowerRight });
    Require(saved.Contains("\"headsetPanelPosition\": \"LowerRight\"") || saved.Contains("\"headsetPanelPosition\":\"LowerRight\""), "saved by name");
    Require(JsonData.Deserialize<VrProfile>(saved).HeadsetPanelPosition == PanelPosition.LowerRight && JsonData.Deserialize<VrProfile>("{\"schemaVersion\":1}").HeadsetPanelPosition == PanelPosition.UpperRight);
});
Test("OFXR toggle configuration", () => { var ini = ConfigurationWriters.Ofxr(new() { FrameGen = FrameGeneration.FidelityFx, ShowOverlay = false }); Require(ini.Contains("backend=fidelityfx")); Require(ini.Contains("position=off")); });
Test("Panel color correction is written only with a color mode and only when set", () =>
{
    var fix = new VrProfile { ColorMode = ColorMode.Fix };
    Require(!ConfigurationWriters.DcsQvCull(fix).Contains("PanelGamut"), "off: not written");
    Require(ConfigurationWriters.DcsQvCull(fix with { PanelGamut = 2 }).Contains("\nMode=1\nPanelGamut=2\n"), "half with Fix");
    Require(!ConfigurationWriters.DcsQvCull(new VrProfile { PanelGamut = 1 }).Contains("PanelGamut"), "no color mode: nothing to correct");
    Require(ProfileValidation.Validate(fix with { PanelGamut = 3 }).Any(i => i.Severity == IssueSeverity.Error), "out of range");
});
Test("OFXR per-frame records only on request, with a larger log", () =>
{
    var off = ConfigurationWriters.Ofxr(new() { FrameGen = FrameGeneration.Nvidia });
    var on = ConfigurationWriters.Ofxr(new() { FrameGen = FrameGeneration.Nvidia, DiagnosticFrameRecords = true });
    Require(!off.Contains("frame_records") && off.Contains("max_file_mb=256\n"), "off: unchanged");
    Require(on.Contains("flush_each_event=0\nframe_records=1\n") && on.Contains("max_file_mb=1024\n"), "on");
    Require(off.Contains("\npipelined_deep_hold=1\nasync_arm=0\n") && ConfigurationWriters.Ofxr(new() { FrameGen = FrameGeneration.Nvidia, FrameGenDeepPipeline = false }).Contains("\npipelined_deep_hold=0\n"), "the deep hold follows the smoothness buffer; async arm off");
    Require(off.Contains("\nhud_symbology=0\n"), "HUD symbology off by default");
    var hud = new VrProfile { FrameGen = FrameGeneration.Nvidia, FrameGenHudSymbology = true, DepthBoost = true, QuadViews = QuadProvider.QuadViewsFoveated, Gaze = GazeMode.EyeTracked };
    Require(hud.UsesHudSymbology && ConfigurationWriters.Ofxr(hud).Contains("\nhud_symbology=1\n"), "HUD symbology on with the dual camera");
    // 0.7: without Depth boost too (the module hooks the overlay render point on its own), with the engine on or off.
    foreach (var p in new[] { hud with { DepthBoost = false }, hud with { Gaze = GazeMode.Fixed }, hud with { DepthBoost = false, EngineOptimizations = true }, new VrProfile { FrameGen = FrameGeneration.Nvidia, FrameGenHudSymbology = true } })
    {
        var ini = ConfigurationWriters.DcsQvCull(p).ReplaceLineEndings("\n");
        Require(p.UsesHudSymbology && p.UsesEngineModule && ConfigurationWriters.Ofxr(p).Contains("\nhud_symbology=1\n") && ini.Contains("\nSymbologyExport=1\n") && ini.Contains("\nCockpitMaskExport=1\n")
            && ini.Contains("\nCockpitTrueIpd=" + (p.UsesDepthBoost ? 1 : 0) + "\n"), "Sharp HUD without Depth boost: the export and the mask, the dual camera only with Depth boost");
    }
    Require(!ProfileValidation.Validate(hud with { DepthBoost = false }).Any(i => i.Code == "hud-symbology-needs"), "no Depth boost warning any more");
    Require(!(hud with { FrameGen = FrameGeneration.Off }).UsesHudSymbology && !(hud with { Desktop = true }).UsesHudSymbology, "only with frame generation in VR");
    Require(ConfigurationWriters.Ofxr(new() { FrameGen = FrameGeneration.Nvidia, FrameGenPipelinedDeepHold = true, FrameGenAsyncArm = true }).Contains("\npipelined_deep_hold=1\nasync_arm=1\n"));
    Require(ConfigurationWriters.Ofxr(new() { FrameGen = FrameGeneration.Nvidia }).Contains("\nparallel_eye_synthesis=0") && ConfigurationWriters.Ofxr(new() { FrameGen = FrameGeneration.Nvidia, FrameGenParallelEyes = true }).Contains("\nparallel_eye_synthesis=1")
        && ConfigurationWriters.Ofxr(new() { FrameGenParallelEyes = true }).Contains("\nparallel_eye_synthesis=0") && !new VrProfile().FrameGenParallelEyes, "Both eyes at once: off by default, 1 only with frame generation");
    // OFXR 0104: the generated-frame quality options, each its own key, off by default, 1 only with NVIDIA frame generation.
    (string Key, Func<VrProfile, VrProfile> On)[] quality = [
        ("dcs_motion_sky_occlusion", p => p with { FrameGenSkyOcclusion = true }), ("nvidia_edge_choice", p => p with { FrameGenEdgeChoice = true }),
        ("dcs_motion_mask_band", p => p with { FrameGenMaskBand = true }), ("dcs_motion_hud_guard", p => p with { FrameGenHudGuard = true })];
    var nvidia = new VrProfile { FrameGen = FrameGeneration.Nvidia };
    foreach (var (key, turnOn) in quality)
    {
        Require(ConfigurationWriters.Ofxr(nvidia).Contains("\n" + key + "=0\n") && ConfigurationWriters.Ofxr(turnOn(nvidia)).Contains("\n" + key + "=1\n")
            && ConfigurationWriters.Ofxr(turnOn(nvidia with { FrameGen = FrameGeneration.FidelityFx })).Contains("\n" + key + "=0\n"), key + ": off by default, 1 only with NVIDIA frame generation");
    }
    // Off, they are not in the profile file; on, they are (0.7.0 refuses keys it does not know: the test below checks a whole default profile).
    var qualitySaved = JsonData.Serialize(nvidia);
    Require(!qualitySaved.Contains("frameGenSkyOcclusion") && !qualitySaved.Contains("frameGenEdgeChoice") && !qualitySaved.Contains("frameGenMaskBand") && !qualitySaved.Contains("frameGenHudGuard"), qualitySaved);
    var qualityOn = JsonData.Deserialize<VrProfile>(JsonData.Serialize(nvidia with { FrameGenSkyOcclusion = true, FrameGenEdgeChoice = true, FrameGenMaskBand = true, FrameGenHudGuard = true }));
    Require(qualityOn is { FrameGenSkyOcclusion: true, FrameGenEdgeChoice: true, FrameGenMaskBand: true, FrameGenHudGuard: true }, "the quality options round-trip when on");
    // OFXR 0128: the focus view's own MVs, off by default, 1 only with NVIDIA frame generation, in the profile only when on.
    Require(ConfigurationWriters.Ofxr(nvidia).Contains("\ndcs_motion_focus=0\n") && ConfigurationWriters.Ofxr(nvidia with { FrameGenFocusMotion = true }).Contains("\ndcs_motion_focus=1\n")
        && ConfigurationWriters.Ofxr(nvidia with { FrameGen = FrameGeneration.FidelityFx, FrameGenFocusMotion = true }).Contains("\ndcs_motion_focus=0\n") && !new VrProfile().FrameGenFocusMotion
        && !qualitySaved.Contains("frameGenFocusMotion") && JsonData.Deserialize<VrProfile>(JsonData.Serialize(nvidia with { FrameGenFocusMotion = true }))!.FrameGenFocusMotion, "dcs_motion_focus: off by default, 1 only with NVIDIA frame generation");
    // ... and the consumer turns on the engine's focus-view export it reads (motion contract revision 4), NVIDIA only.
    Require(!ConfigurationWriters.DcsQvCull(nvidia).Contains("CockpitMotionFocus=1") && ConfigurationWriters.DcsQvCull(nvidia with { FrameGenFocusMotion = true }).Contains("\nCockpitMotionFocus=1")
        && !ConfigurationWriters.DcsQvCull(nvidia with { FrameGen = FrameGeneration.FidelityFx, FrameGenFocusMotion = true }).Contains("CockpitMotionFocus=1")
        && !ConfigurationWriters.DcsQvCull(nvidia with { FrameGenFocusMotion = true }).Contains("CockpitMotionDepth=1"), "dcs_motion_focus brings the engine's CockpitMotionFocus, not the depth plane");
    // ... with the proven flag (gate P1 passed live), or OFXR refuses the focus views it pays for.
    Require(IniFile.Parse(ConfigurationWriters.DcsQvCull(nvidia with { FrameGenFocusMotion = true })).TryGetValue("Dev.CockpitMotionFocusAssumeJitterFree", out var proven) && proven == "1"
        && !ConfigurationWriters.DcsQvCull(nvidia).Contains("CockpitMotionFocusAssumeJitterFree") && !ConfigurationWriters.DcsQvCull(nvidia with { FgFocusMotionVectors = true }).Contains("CockpitMotionFocusAssumeJitterFree"),
        "the proven flag comes only with OFXR's focus-motion consumer");
    // OFXR 0130: the aircraft cover, off by default, 1 only with NVIDIA frame generation, in the profile only when on.
    Require(ConfigurationWriters.Ofxr(nvidia).Contains("\ndcs_motion_cover=0\n") && ConfigurationWriters.Ofxr(nvidia with { FrameGenCover = true }).Contains("\ndcs_motion_cover=1\n")
        && ConfigurationWriters.Ofxr(nvidia with { FrameGen = FrameGeneration.FidelityFx, FrameGenCover = true }).Contains("\ndcs_motion_cover=0\n") && !new VrProfile().FrameGenCover
        && !qualitySaved.Contains("frameGenCover") && JsonData.Deserialize<VrProfile>(JsonData.Serialize(nvidia with { FrameGenCover = true }))!.FrameGenCover, "dcs_motion_cover: off by default, 1 only with NVIDIA frame generation");
    // The occlusion fill of the 0.7.1 development builds (OFXR dcs_motion_occlusion_fill) is gone: never written.
    Require(ConfigurationWriters.Ofxr(nvidia).Contains("\ndcs_motion=1\n") && !ConfigurationWriters.Ofxr(nvidia).Contains("occlusion_fill"), "no occlusion fill key");
    // Live mode compares settings one by one: the profile node has those saved only when set, at their defaults.
    var node = JsonData.ProfileNode(nvidia);
    Require(node["frameGenSkyOcclusion"]?.GetValue<bool>() == false && node["developerOptions"]?.GetValue<bool>() == false
        && JsonData.Serialize(JsonData.Deserialize<VrProfile>(node.ToJsonString())) == JsonData.Serialize(nvidia), "every setting in the node, the profile the same");
    Require(ControlService.ChangedSettings(nvidia with { FrameGenEdgeChoice = true, FrameGenHudGuard = true }, nvidia).Order().SequenceEqual(new[] { "frameGenEdgeChoice", "frameGenHudGuard" })
        && ControlService.ChangedSettings(nvidia, nvidia with { FrameGenSkyOcclusion = true }).SequenceEqual(["frameGenSkyOcclusion"]) && ControlService.ChangedSettings(nvidia, nvidia).Count == 0, "set and back off: a change each way");
});
Test("Profiles for 0.7.0: a profile that changed no setting new since 0.7.0 has none of their keys, and 0.7.0's strict reader opens it", () =>
{
    // Every profile setting new since 0.7.0 (3D audio, the Fine-tune options, emulated lists made automatic). 0.7.0
    // refuses keys it does not know: simulated by these options' strict reader with exactly these members taken out.
    string[] newSince070 = ["binauralAudio", "binauralHrtf", "headCircumferenceCm", "binauralLateHeadTracking", "binauralNearField", "binauralMaxObjects",
        "binauralLevelTrimDb", "binauralCpuBudgetPercent", "binauralExcludeContexts", "binauralLogVoices", "audioToggleKey",
        "frameGenSkyOcclusion", "frameGenEdgeChoice", "frameGenMaskBand", "frameGenHudGuard", "frameGenCover"];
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
        BinauralMaxObjects = 16, BinauralLevelTrimDb = -3, BinauralCpuBudgetPercent = 40, BinauralExcludeContexts = "3", BinauralLogVoices = true, AudioToggleKey = "Off", EngineRecordersEmulatedLists = false };
    var written = JsonData.Serialize(changed);
    var writtenKeys = System.Text.Json.Nodes.JsonNode.Parse(written)!.AsObject().Select(k => k.Key).ToHashSet();
    Require(newSince070.Take(11).All(writtenKeys.Contains) && writtenKeys.Contains("engineRecordersEmulatedLists"), "changed: written");
    Require(JsonData.Serialize(JsonData.Deserialize<VrProfile>(written)) == written, "changed: round-trips");
    Require(JsonData.Serialize(new VrProfile { HeadCircumferenceCm = Binaural.HeadCircumferenceDefault, BinauralNearField = true, BinauralHrtf = "DEFAULT" }) == JsonData.Serialize(new VrProfile()), "57 cm, on by default and any case of default: unchanged, not written");
    Require(throws(() => System.Text.Json.JsonSerializer.Deserialize<VrProfile>(written, strict070)), "a profile that changed one does not open in 0.7.0 (the reader is strict)");
    static bool throws(Action a) { try { a(); return false; } catch (System.Text.Json.JsonException) { return true; } }
});
Test("Explicit manifest keeps extension metadata", () =>
{
    var dll = Make("manifest/layer.dll", "fixture"); var path = Make("manifest/manifest.json", "{\"api_layer\":{\"name\":\"layer\",\"library_path\":\"layer.dll\",\"disable_environment\":\"DISABLE\",\"instance_extensions\":[{\"name\":\"XR_VARJO_quad_views\"}]}}");
    var result = ConfigurationWriters.ExplicitManifest(File.ReadAllText(path), path); Require(result.Contains("XR_VARJO_quad_views")); Require(!result.Contains("disable_environment")); Require(result.Contains("layer.dll"));
});
Test("Explicit manifest rejects missing library", () => Throws<InvalidDataException>(() => ConfigurationWriters.ExplicitManifest("{\"api_layer\":{\"library_path\":\"absent.dll\"}}", Path.Combine(root, "x.json"))));
Test("Transaction restores bytes exactly and removes new files", () =>
{
    var old = Make("transaction/original", "old\r\nexact"); var fresh = Path.Combine(root, "transaction/new"); var store = new TransactionStore(Path.Combine(root, "journals/normal"));
    var j = store.Apply(new("fixture", "Test", [new(old, Hashing.FileSha256(old), Encoding.UTF8.GetBytes("new"), "test"), new(fresh, null, [1, 2], "new")], new Dictionary<string, string>(), "fixture"));
    Require(File.ReadAllText(old) == "new"); Require(store.Restore(j.Id).Complete); Require(File.ReadAllText(old) == "old\r\nexact"); Require(!File.Exists(fresh)); Require(store.Restore(j.Id).Complete);
});
Test("Transaction rolls back partial failure", () =>
{
    var first = Make("rollback/first", "old"); var second = Path.Combine(root, "rollback/second"); var store = new TransactionStore(Path.Combine(root, "journals/rollback"));
    Throws<IOException>(() => store.Apply(new("fixture", "Test", [new(first, Hashing.FileSha256(first), [4], "one"), new(second, null, [5], "two")], new Dictionary<string, string>(), "fixture"), i => { if (i == 1) throw new IOException("Injected failure"); }));
    Require(File.ReadAllText(first) == "old"); Require(!File.Exists(second)); Require(store.List()[0].Status == "restored");
});
Test("Transaction protects edits after installation", () =>
{
    var path = Make("conflict/file", "old"); var store = new TransactionStore(Path.Combine(root, "journals/conflict")); var j = store.Apply(new("fixture", "Test", [new(path, Hashing.FileSha256(path), [4], "one")], new Dictionary<string, string>(), "fixture"));
    AtomicFile.WriteText(path, "user-edit"); var r = store.Restore(j.Id); Require(!r.Complete && r.Conflicts.Count == 1); Require(File.ReadAllText(path) == "user-edit");
});
Test("Transaction detects changes since preview", () =>
{
    var path = Make("race/file", "old"); var hash = Hashing.FileSha256(path); AtomicFile.WriteText(path, "edit"); var store = new TransactionStore(Path.Combine(root, "journals/race"));
    Throws<IOException>(() => store.Apply(new("fixture", "Test", [new(path, hash, [4], "one")], new Dictionary<string, string>(), "fixture"))); Require(File.ReadAllText(path) == "edit");
});
Test("Transaction detects altered backup", () =>
{
    var path = Make("corrupt/file", "old"); var store = new TransactionStore(Path.Combine(root, "journals/corrupt")); var j = store.Apply(new("fixture", "Test", [new(path, Hashing.FileSha256(path), [4], "one")], new Dictionary<string, string>(), "fixture"));
    AtomicFile.WriteText(Path.Combine(store.StateDirectory, j.Id, j.Entries[0].BackupFile!), "corrupt"); Throws<InvalidDataException>(() => store.Restore(j.Id)); Require(File.ReadAllBytes(path).SequenceEqual(new byte[] { 4 }));
});
Test("Transaction rejects unsafe restore ID", () => Throws<InvalidDataException>(() => new TransactionStore(root).Restore("../other")));
// ---- Original files: back up once, overwrite afterwards, Back to stock DCS puts everything back ----------------------
ApplyPlan Plan(string profile, params FileMutation[] files) => new(profile, profile, files, new Dictionary<string, string>(), "fixture");
FileMutation Write(string path, string content, string? root = null, IReadOnlyList<string>? logs = null) =>
    new(path, File.Exists(path) ? Hashing.FileSha256(path) : null, Encoding.UTF8.GetBytes(content), "test", RuntimeLogs: logs, Root: root);
Test("Originals: the first write backs up, later applies overwrite anything without conflicts, Back to stock DCS puts back exact bytes", () =>
{
    var replaced = Make("originals/basic/replaced.cfg", "original\r\nexact"); var created = Path.Combine(root, "originals/basic/created.json");
    var store = new OriginalsStore(Path.Combine(root, "originals/basic/state"));
    var first = store.Apply(Plan("one", Write(replaced, "installed"), Write(created, "{}")));
    Require(File.ReadAllText(replaced) == "installed" && File.ReadAllText(created) == "{}" && first.ReplacedForeign.SequenceEqual([replaced]), "Written; the existing file was another program's");
    // A file DCS Control created, edited by the user or left by anything else: the next apply simply overwrites it.
    // (Another program's file changed after DCS Control replaced it has its own test below.)
    AtomicFile.WriteText(created, "edited");
    var second = store.Apply(Plan("two", Write(replaced, "second"), Write(created, "{\"v\":2}")));
    Require(File.ReadAllText(replaced) == "second" && second.ReplacedForeign.Count == 0 && store.Status() is { Count: 2, State: "applied", ProfileId: "two" }, "Overwritten");
    Require(Directory.GetFiles(store.Directory, "*.original").Length == 1, "One backup: the original, taken the first time");
    AtomicFile.WriteText(created, "edited again");
    Require(store.RestoreOriginals().Complete && File.ReadAllText(replaced) == "original\r\nexact" && !File.Exists(created), "Originals back; a created file goes whatever it held");
    Require(store.Status() is { Count: 0, State: "clean", Current: null } && Directory.GetFiles(store.Directory, "*.original").Length == 0, "Nothing left to restore");
    Require(store.RestoreOriginals().Complete, "Restoring twice is harmless");
});
Test("Originals: a re-apply leaves a file that already holds the planned bytes untouched, records it as written, and writes changed ones", () =>
{
    var dll = Path.Combine(root, "originals/same/bin/component.dll"); var ini = Make("originals/same/bin/component.ini", "a=1");
    var store = new OriginalsStore(Path.Combine(root, "originals/same/state"));
    store.Apply(Plan("one", Write(dll, "component v1"), Write(ini, "a=2")));
    var before = store.Read().Current!.Entries.Single(e => e.Path == Path.GetFullPath(dll));
    var old = DateTime.UtcNow.AddHours(-1); File.SetLastWriteTimeUtc(dll, old); File.SetCreationTimeUtc(dll, old);
    var again = store.Apply(Plan("one", Write(dll, "component v1"), Write(ini, "a=3")));
    Require(File.GetLastWriteTimeUtc(dll) == old && File.ReadAllText(dll) == "component v1", "The identical file is not written again");
    Require(File.ReadAllText(ini) == "a=3", "The changed file is written");
    var after = again.Current.Entries.Single(e => e.Path == Path.GetFullPath(dll));
    Require(after.InstalledSha256 == before.InstalledSha256 && after.PreviousSha256 == before.PreviousSha256 && after.Applied, "Recorded exactly as a written file");
    // Changed since (other bytes of the same length, another write time): written again.
    File.WriteAllText(dll, "component v2"); File.SetLastWriteTimeUtc(dll, old.AddMinutes(5)); File.SetCreationTimeUtc(dll, old);
    store.Apply(Plan("one", Write(dll, "component v1"), Write(ini, "a=3")));
    Require(File.ReadAllText(dll) == "component v1", "A changed file is written again");
    Require(store.RestoreOriginals().Complete && !File.Exists(dll) && File.ReadAllText(ini) == "a=1", "Back to stock DCS as before");
});
Test("Hashing: cached hashes follow a change of size or time and never cache a file written just now; a scope reads an unchanged file once", () =>
{
    string Sha(string text) => Hashing.BytesSha256(Encoding.UTF8.GetBytes(text));
    var path = Make("hashing/file.bin", "first content"); var old = DateTime.UtcNow.AddMinutes(-10);
    File.SetLastWriteTimeUtc(path, old); File.SetCreationTimeUtc(path, old);
    Require(Hashing.FileSha256Cached(path) == Sha("first content"));
    File.WriteAllText(path, "other content"); // the same size, written now
    Require(Hashing.FileSha256Cached(path) == Sha("other content"), "Written just now: hashed again");
    File.SetLastWriteTimeUtc(path, old.AddMinutes(1));
    Require(Hashing.FileSha256Cached(path) == Sha("other content"));
    File.WriteAllText(path, "third content"); File.SetLastWriteTimeUtc(path, old.AddMinutes(2));
    Require(Hashing.FileSha256Cached(path) == Sha("third content"), "Another write time: hashed again");
    var bytes = Hashing.ReadAllBytes(path);
    Require(Hashing.ContentSha256(bytes) == Sha("third content") && Hashing.ContentSha256([1, 2, 3]) == Hashing.BytesSha256([1, 2, 3]), "Content hashes");
    using (Hashing.Scope())
    {
        var once = Hashing.FileSha256(path);
        using (Hashing.Scope()) // nested: the outer one's
        using (new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.None))
            Require(Hashing.FileSha256(path) == once, "Within a scope an unchanged file is not read again");
    }
    using (new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.None)) Throws<IOException>(() => Hashing.FileSha256(path));
    // Only passes are remembered: a refused runtime is checked (and refused) again.
    var junk = Encoding.UTF8.GetBytes("MZ not a real runtime");
    Throws<InvalidDataException>(() => NativeBinary.VerifyNeuralRuntime(junk, allowModified: true));
    Throws<InvalidDataException>(() => NativeBinary.VerifyNeuralRuntime(junk, allowModified: true));
});
Test("Originals: another program's file is backed up once, replaced, reported and brought back", () =>
{
    var bin = Path.Combine(root, "originals/foreign/bin"); var dxgi = Make("originals/foreign/bin/dxgi.dll", "ReShade");
    var store = new OriginalsStore(Path.Combine(root, "originals/foreign/state"));
    var applied = store.Apply(Plan("cheeky", Write(dxgi, "cheeky loader", bin)));
    Require(applied.ReplacedForeign.SequenceEqual([dxgi]) && store.Status().Files.Single() is { Action: "restore", Foreign: true }, "Reported as another program's file");
    Require(store.Apply(Plan("cheeky", Write(dxgi, "cheeky loader v2", bin))).ReplacedForeign.Count == 0, "Reported once");
    Require(store.RestoreOriginals().Complete && File.ReadAllText(dxgi) == "ReShade");
});
// A lost record of originals (a reinstalled Windows, a cleaned %LOCALAPPDATA%): DCS Control's own files are still in DCS.
(string Bin, string SavedGames, HashSet<string> Own) LeftoverFixture(string name)
{
    var prefix = "leftovers/" + name;
    var own = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
    string Ours(string relative, string text) { var path = Make(prefix + "/" + relative, text); own.Add(Hashing.FileSha256(path)); return path; }
    Ours("dcs/bin/dxgi.dll", "MZ DCS Control's Cheeky loader " + name);
    Make(prefix + "/dcs/bin/dxgi2.dll", "MZ ReShade " + name);
    Ours("dcs/bin/CheekyFoveatedDLSS/CheekyFoveatedDLSSHost.dll", "host " + name);
    Ours("dcs/bin/CheekyFoveatedDLSS/CheekyFoveatedDLSSRuntime.dll", "runtime " + name);
    Make(prefix + "/dcs/bin/CheekyFoveatedDLSS/CheekyFoveatedDLSS.ini", "[CheekyFoveatedDLSS]\nEnabled=1\n");
    Make(prefix + "/dcs/bin/CheekyFoveatedDLSS/nvngx_dlssnr.dll", "the pilot's DLSS 5 runtime copy");
    Make(prefix + "/dcs/bin/CheekyFoveatedDLSS/CheekyFoveatedDLSS-Host.log", "log");
    Make(prefix + "/dcs/bin/CheekyFoveatedDLSS-Loader.log", "log");
    Make(prefix + "/dcs/bin/DCS.exe", "Never execute this fixture");
    Ours("sg/DCS/Scripts/Hooks/DcsQvCull.lua", "hook " + name);
    Make(prefix + "/sg/DCS/Scripts/Hooks/SHTelemetry.lua", "another program's hook");
    Ours("sg/DCS/Scripts/DcsQvCull/DcsQvCull.dll", "module " + name);
    Ours("sg/DCS/Scripts/DcsQvCull/payload/DcsQvCullPayload.dll", "payload " + name);
    Make(prefix + "/sg/DCS/Scripts/DcsQvCull/DcsQvCull.ini", "; Written by DCS Control");
    Make(prefix + "/sg/DCS/Scripts/DcsQvCull/report_1.txt", "a bench report");
    Make(prefix + "/sg/DCS/Config/options.lua", Lua);
    return (Path.GetFullPath(Path.Combine(root, prefix, "dcs/bin")), Path.GetFullPath(Path.Combine(root, prefix, "sg/DCS")), own);
}
Test("Leftovers: DCS Control's files without a record go, the pilot's chained dxgi.dll comes back, other files stay", () =>
{
    var f = LeftoverFixture("sweep");
    var found = Leftovers.Find([f.Bin], [f.SavedGames], f.Own, []).ToList();
    Require(found.Count == 12, "Loader, Cheeky runtime and companions, loader log, chained dxgi2.dll, hook, module, payload and INI: " + found.Count);
    Require(found.Single(l => l.RenameTo is not null) is { } chained && chained.Path.EndsWith("dxgi2.dll") && chained.RenameTo!.EndsWith("dxgi.dll"), "dxgi2.dll is put back, not removed");
    Require(found.FindIndex(l => l.RenameTo is not null) > found.FindIndex(l => l.Path.EndsWith(@"bin\dxgi.dll")), "The loader goes before dxgi2.dll takes its name");
    Require(Leftovers.Remove(found, _ => { }).Count == 0, "Nothing refused");
    Require(File.ReadAllText(Path.Combine(f.Bin, "dxgi.dll")).StartsWith("MZ ReShade") && !File.Exists(Path.Combine(f.Bin, "dxgi2.dll")), "The pilot's own dxgi.dll is back under its name");
    Require(!Directory.Exists(Path.Combine(f.Bin, "CheekyFoveatedDLSS")) && !File.Exists(Path.Combine(f.Bin, "CheekyFoveatedDLSS-Loader.log")) && File.Exists(Path.Combine(f.Bin, "DCS.exe")), "Cheeky's folder goes, DCS stays");
    Require(File.Exists(Path.Combine(f.SavedGames, "Scripts/Hooks/SHTelemetry.lua")) && !File.Exists(Path.Combine(f.SavedGames, "Scripts/Hooks/DcsQvCull.lua")), "Only DCS Control's hook goes");
    var module = Path.Combine(f.SavedGames, "Scripts/DcsQvCull");
    Require(File.Exists(Path.Combine(module, "report_1.txt")) && !Directory.Exists(Path.Combine(module, "payload")) && !File.Exists(Path.Combine(module, "DcsQvCull.ini")), "An unknown file keeps its folder; the emptied payload folder goes");
    Require(Leftovers.Find([f.Bin], [f.SavedGames], f.Own, []).Count == 0, "A second pass finds nothing");
});
Test("Leftovers: a Cheeky, ReShade or file the pilot installed, and anything the record lists, is never a leftover", () =>
{
    var f = LeftoverFixture("foreign");
    var dxgi = Path.Combine(f.Bin, "dxgi.dll"); var host = Path.Combine(f.Bin, "CheekyFoveatedDLSS/CheekyFoveatedDLSSHost.dll");
    // Upstream Cheeky (another build) and ReShade: bytes DCS Control never shipped.
    AtomicFile.WriteText(dxgi, "MZ upstream Cheeky loader"); AtomicFile.WriteText(host, "upstream host");
    var found = Leftovers.Find([f.Bin], [f.SavedGames], f.Own, []).ToList();
    Require(!found.Any(l => l.Path.Equals(dxgi, StringComparison.OrdinalIgnoreCase) || l.Path.EndsWith("dxgi2.dll")), "Another loader, and the dxgi2.dll it chains, stay");
    Require(found.Any(l => l.Path.EndsWith("CheekyFoveatedDLSSRuntime.dll")) && !found.Any(l => l.Path.Equals(host, StringComparison.OrdinalIgnoreCase)), "Only the file with DCS Control's bytes is ours");
    var hook = Path.Combine(f.SavedGames, "Scripts/Hooks/DcsQvCull.lua");
    var recorded = Leftovers.Find([f.Bin], [f.SavedGames], f.Own, [hook, Path.Combine(f.SavedGames, "Scripts/DcsQvCull/DcsQvCull.dll"), Path.Combine(f.SavedGames, "Scripts/DcsQvCull/payload/DcsQvCullPayload.dll")]);
    Require(!recorded.Any(l => l.Path.Contains(@"Scripts\")), "Files the record lists are Back to stock DCS's normal work, and the INI only goes with a leftover module");
    Require(Leftovers.Find([], [], f.Own, []).Count == 0, "No folders, nothing found");
});
Test("Leftovers: files identical to Cheeky's public release are ours only with proof (a runtime DCS Control built, or its mark)", () =>
{
    var f = LeftoverFixture("upstream");
    var dxgi = Path.Combine(f.Bin, "dxgi.dll"); var cheeky = Path.Combine(f.Bin, "CheekyFoveatedDLSS");
    var host = Path.Combine(cheeky, "CheekyFoveatedDLSSHost.dll"); var runtime = Path.Combine(cheeky, "CheekyFoveatedDLSSRuntime.dll");
    // The stereo route: loader, Host and Runtime all byte-identical to Cheeky's release, as a pilot's own install would be.
    var upstream = new HashSet<string>(new[] { dxgi, host, runtime }.Select(Hashing.FileSha256), StringComparer.OrdinalIgnoreCase);
    var bare = Leftovers.Find([f.Bin], [], f.Own, [], upstream);
    Require(bare.Count == 0, "Without proof nothing in bin is a leftover (a Cheeky the pilot installed): " + string.Join(", ", bare.Select(l => Path.GetFileName(l.Path))));
    Make("leftovers/upstream/dcs/bin/CheekyFoveatedDLSS/" + Leftovers.OwnerMark, Leftovers.OwnerMarkText);
    var marked = Leftovers.Find([f.Bin], [], f.Own, [], upstream);
    Require(marked.Any(l => l.Path == dxgi) && marked.Any(l => l.Path == host) && marked.Any(l => l.Path.EndsWith(Leftovers.OwnerMark)) && marked.Any(l => l.RenameTo is not null), "With DCS Control's mark they are ours, the mark too");
    // The focus route: the runtime DCS Control built is proof for the upstream loader beside it.
    File.Delete(Path.Combine(cheeky, Leftovers.OwnerMark));
    var focus = Leftovers.Find([f.Bin], [], f.Own, [], new HashSet<string>([Hashing.FileSha256(dxgi)], StringComparer.OrdinalIgnoreCase));
    Require(focus.Any(l => l.Path == dxgi) && focus.Any(l => l.Path == host), "A DCS Control-built runtime proves the loader is ours");
    Require(Leftovers.UpstreamHashes.Contains("d9401877c6609106bd0d121eed5c29ecc5261e2c99378b1321ee16ad19ad3b0c") && !Leftovers.UpstreamHashes.Contains(Leftovers.KnownComponentHashes.First(h => !Leftovers.UpstreamHashes.Contains(h))),
        "The pinned loader is upstream-identical; DCS Control's own builds are not");
});
string MarkRuntime() { Make("mark/runtime.dll", "Never load this fixture"); return Make("mark/runtime.json", "{\"runtime\":{\"library_path\":\"runtime.dll\"}}"); }
Test("A Cheeky profile writes DCS Control's mark next to Cheeky's runtime, and Back to stock DCS removes it", () =>
{
    var plan = new DeploymentPlanner(new(null, new ComponentCache(Path.Combine(root, "mark/cache")).Import(PackageCatalog.Get("cheeky"), Path.Combine(workspace, ".cache/packages", PackageCatalog.Get("cheeky").ArchiveName)), Path.Combine(workspace, "artifacts/native/cheeky/bin/Release/CheekyOpenXRLayer.dll")))
        .Build(new VrProfile { QuadViews = QuadProvider.None, FoveatedDlss = true }, new() { DcsExecutable = Make("mark/bin/DCS.exe", "fixture"), OptionsPath = Make("mark/options.lua", Lua), PimaxRuntime = MarkRuntime() }, Path.Combine(root, "mark/managed"));
    var mark = plan.Files.Single(p => p.Path.EndsWith(@"CheekyFoveatedDLSS\" + Leftovers.OwnerMark, StringComparison.OrdinalIgnoreCase));
    Require(mark.ExpectedSha256 is null && Encoding.UTF8.GetString(mark.Content) == Leftovers.OwnerMarkText, "Created by the plan");
    var store = new OriginalsStore(Path.Combine(root, "mark/state")); store.Apply(plan);
    Require(File.Exists(mark.Path) && store.RestoreOriginals().Complete && !File.Exists(mark.Path), "Recorded like the other files, so Back to stock DCS removes it");
});
Test("Leftovers: every component DCS Control shipped is known, so any version's leftover is recognized", () =>
{
    var known = Leftovers.KnownComponentHashes;
    Require(known.Count >= 60 && known.All(h => h.Length == 64 && h.All(Uri.IsHexDigit)), "The embedded list loads: " + known.Count);
    Require(known.Contains("d9401877c6609106bd0d121eed5c29ecc5261e2c99378b1321ee16ad19ad3b0c"), "The Cheeky loader of 0.2.3-0.6.2");
    // This version's release folder only, when it was built here: packages of other versions and branches on disk do
    // not decide the result. And only the components that can land in DCS's folders (the list build-release.ps1 records).
    var components = Path.Combine(workspace, "artifacts/release", $"DcsControl-{ProductInfo.Version}-win-x64", "files", "components");
    var recorded = Leftovers.RecordedComponentFolders;
    var built = Directory.Exists(components)
        ? Directory.EnumerateFiles(components, "*.sha256", SearchOption.AllDirectories).Where(p => recorded.Any(folder => Path.GetRelativePath(components, p).Replace(Path.DirectorySeparatorChar, '/').StartsWith(folder, StringComparison.OrdinalIgnoreCase))).ToArray() : [];
    var missing = built.Where(p => File.ReadAllText(p).Trim().Split(' ')[0] is { Length: 64 } h && !known.Contains(h)).ToArray();
    Require(missing.Length == 0, "Components built here but not in src/DcsVr.Core/KnownComponents.txt (scripts/build-release.ps1 adds them): " + string.Join(", ", missing.Take(5)));
    var script = File.ReadAllText(Path.Combine(workspace, "scripts/build-release.ps1"));
    Require(script.Contains("$recordedComponents = @(" + string.Join(", ", recorded.Select(folder => "'" + folder + "'")) + ")"), "build-release.ps1 records the same component folders as Leftovers.RecordedComponentFolders");
});
Test("Release scripts: a signed release needs a clean tree, and the manifest names the commit", () =>
{
    var release = File.ReadAllText(Path.Combine(workspace, "scripts", "build-release.ps1"));
    // Refused before anything is checked, built or deleted, and only -AllowDirty lifts it.
    var refusal = release.IndexOf("if ($Sign -and -not $AllowDirty) {", StringComparison.Ordinal);
    Require(refusal > 0 && refusal < release.IndexOf("check-contracts.ps1", StringComparison.Ordinal) && refusal < release.IndexOf("Remove-Item", StringComparison.Ordinal), "a dirty tree stops a signed build first");
    Require(release.Contains("[switch]$AllowDirty)") && release.Contains("status --porcelain") && release.Contains("if ($sourceChanges.Count) {"), "the check is git's own list of changed and untracked paths");
    Require(release.Contains("if ($sourceCommit) { $manifest.commit = $sourceCommit }") && release.Contains("\"$sourceHead-dirty\""), "the manifest gets the commit, marked when the tree was not clean");
    // The manifest is read strictly: the installer of this version knows the field, and a manifest without it still reads.
    const string file = "\"files\":[{\"path\":\"app.bin\",\"sha256\":\"00\",\"bytes\":1}]";
    var named = JsonData.Deserialize<ReleaseManifest>("{\"schemaVersion\":1,\"product\":\"DcsControl\",\"version\":\"0.6.7-preview\",\"commit\":\"0123abc-dirty\"," + file + "}");
    var earlier = JsonData.Deserialize<ReleaseManifest>("{\"schemaVersion\":1,\"product\":\"DcsControl\",\"version\":\"0.6.6-preview\"," + file + "}");
    Require(named.Commit == "0123abc-dirty" && named.Files.Count == 1 && earlier.Commit is null && earlier.Files.Count == 1, "commit is read when present and optional");
});
Test("Release scripts: a local-only package is refused with -Sign and never signed; the OFXR patch set is hashed in one place", () =>
{
    string Script(string name) => File.ReadAllText(Path.Combine(workspace, "scripts", name));
    var release = Script("build-release.ps1");
    // Refused before anything is checked, built or deleted.
    var refusal = release.IndexOf("if ($LocalOnly -and $Sign) { throw ", StringComparison.Ordinal);
    Require(refusal > 0 && refusal < release.IndexOf("check-contracts.ps1", StringComparison.Ordinal) && refusal < release.IndexOf("Remove-Item", StringComparison.Ordinal), "-LocalOnly with -Sign stops first");
    Require(release.Contains("Assert-BuildStampCurrent $component -AllowLocalOnly:$LocalOnly") && !release.Contains("Assert-BuildStampCurrent $component }"), "local-only stamps pass only with -LocalOnly");
    var signing = release.IndexOf("sign-release.ps1') -Files", StringComparison.Ordinal); var localBranch = release.IndexOf("if ($LocalOnly) {", StringComparison.Ordinal);
    Require(signing > 0 && release.LastIndexOf("sign-release.ps1') -Files", StringComparison.Ordinal) == signing && localBranch > 0 && localBranch < signing
        && release[localBranch..signing].Contains("} else {") && !release[localBranch..signing].Contains("sign-release"), "the only signing call is the branch a local-only build does not take");
    // A sources ZIP of an earlier build of this version would be compared with this checkout by the release test.
    Require(release.Contains("\"artifacts/release/DcsControl-$version-sources.zip\", \"artifacts/release/DcsControl-$version-sources.zip.sha256\")"), "an earlier build's sources ZIP goes with its signatures");
    Require(Script("package-sources.py").Contains("verify-release-archives.ps1"), "the sources ZIP is checked when it is made");
    // One definition of "this patch set": the build that records it and the check that compares it cannot drift apart.
    var stamp = Script("build-stamp.ps1");
    Require(stamp.Contains("function Get-OfxrPatchSetHash") && stamp.Contains("function Get-OfxrPatchMarkerPath"), "scripts/build-stamp.ps1 defines both");
    foreach (var name in new[] { "build-ofxr-djules75.ps1", "assert-components-current.ps1" })
    {
        var text = Script(name);
        Require(text.Contains("= Get-OfxrPatchSetHash") && text.Contains("= Get-OfxrPatchMarkerPath ") && !text.Contains("ComputeHash") && !text.Contains("dcs-control-patches"), name + " uses the shared functions and has no hash of its own");
    }
    // Cheeky's build stamp covers scripts/build-upstream.ps1: a line changed there asks for a Cheeky rebuild before a release.
    Require(stamp.Contains("cheeky    = @('scripts/build-upstream.ps1', 'scripts/patch-cheeky.py', 'patches/cheeky')"), "the inputs of Cheeky's stamp, as scripts/python.ps1 describes them");
});
Test("Published archives: a vendor runtime, the Sboys archive, a test fixture or an upstream binary in a ZIP stops the check", () =>
{
    // scripts/verify-release-archives.ps1 reads every entry's name before anything else: one bad name is enough.
    var script = Path.Combine(workspace, "scripts", "verify-release-archives.ps1"); var version = ProductInfo.Version;
    (int Exit, string Output)? Check(string name, string? releaseEntry, string? sourcesEntry)
    {
        var folder = Path.Combine(root, "archive-names", name); Directory.CreateDirectory(folder);
        void Zip(string file, params string[] entries)
        {
            using (var zip = System.IO.Compression.ZipFile.Open(Path.Combine(folder, file), System.IO.Compression.ZipArchiveMode.Create))
                foreach (var entry in entries) { using var stream = zip.CreateEntry(entry).Open(); stream.Write("fixture"u8); }
            File.WriteAllText(Path.Combine(folder, file + ".sha256"), Hashing.FileSha256(Path.Combine(folder, file)).ToLowerInvariant() + "\n");
        }
        Zip($"DcsControl-{version}-win-x64.zip", releaseEntry ?? $"DcsControl-{version}-win-x64/files/readme.txt");
        if (sourcesEntry is not null) Zip($"DcsControl-{version}-sources.zip", "manager/README.md", sourcesEntry);
        File.WriteAllText(Path.Combine(folder, $"DcsControl-{version}-Setup.exe"), "not a setup");
        ProcessStartInfo start = new("pwsh") { UseShellExecute = false, RedirectStandardOutput = true, RedirectStandardError = true, CreateNoWindow = true };
        foreach (var argument in new[] { "-NoProfile", "-ExecutionPolicy", "Bypass", "-File", script, "-ReleaseFolder", folder }) start.ArgumentList.Add(argument);
        try
        {
            using var process = Process.Start(start)!; var error = process.StandardError.ReadToEndAsync(); var output = process.StandardOutput.ReadToEnd();
            process.WaitForExit(); return (process.ExitCode, output + error.Result);
        }
        catch (System.ComponentModel.Win32Exception) { return null; }
    }
    var cases = new (string Name, string? Release, string? Sources, string Says)[]
    {
        ("dlss5", $"DcsControl-{version}-win-x64/files/components/cheeky/CheekyFoveatedDLSS/nvngx_dlssnr.dll", null, "vendor runtime"),
        ("optical-flow", $"DcsControl-{version}-win-x64/files/packages/nvofapi64.dll", null, "vendor runtime"),
        ("sboys", $"DcsControl-{version}-win-x64/files/packages/CustomHeadset-1.3.0-Pimax-UI.zip", null, "Sboys driver archive"),
        ("fixture", $"DcsControl-{version}-win-x64/files/docs/interface-fixture/state/draft.json", null, "test fixture"),
        ("upstream-binary", null, "upstream/quadviews/bin/x64/Release/XR_APILAYER_MBUCCHIA_quad_views_foveated.dll", "built binary in an upstream tree"),
        ("sources-dlss5", null, "manager/artifacts/nvngx_dlssnr.dll", "vendor runtime"),
    };
    foreach (var (name, release, sources, says) in cases)
    {
        if (Check(name, release, sources) is not { } run) { Skip("PowerShell 7 (pwsh) is not on PATH"); return; }
        Require(run.Exit != 0 && run.Output.Contains(says, StringComparison.Ordinal), name + ": " + run.Output.Trim());
    }
    // The same archives without the bad name get past the names (and stop later, at the fixture's setup, which is none).
    Require(Check("clean", null, null) is { } clean && clean.Exit != 0 && !clean.Output.Contains("must not be distributed", StringComparison.Ordinal) && clean.Output.Contains("setup", StringComparison.OrdinalIgnoreCase), "a clean ZIP is not refused for a name");
});
Test("The release test's check of the pilot's own DCS settings fails on a change, and only warns when DCS ran meanwhile", () =>
{
    var script = Path.Combine(workspace, "scripts/pilot-settings.ps1");
    Require(File.ReadAllText(Path.Combine(workspace, "scripts/test-release.ps1")) is var release && release.Contains("pilot-settings.ps1') -Action Record", StringComparison.Ordinal)
        && release.Contains("pilot-settings.ps1') -Action Compare", StringComparison.Ordinal), "The release test records and compares");
    (int Exit, string Output)? Run(string name, string action, string process = "DcsControlTestNoSuchProcess")
    {
        ProcessStartInfo start = new("pwsh") { UseShellExecute = false, RedirectStandardOutput = true, RedirectStandardError = true, CreateNoWindow = true };
        // The warnings and the returned object as one line of JSON each (the fixture's paths have no quote in them).
        var command = $"& '{script}' -Action {action} -State '{Path.Combine(root, "pilot-settings", name, "state.json")}' -ConfigFolder '{Path.Combine(root, "pilot-settings", name, "DCS/Config")}' -ProcessName '{process}' 3>&1 | ForEach-Object {{ if ($_ -is [System.Management.Automation.WarningRecord]) {{ $_.Message }} else {{ $_ | ConvertTo-Json -Depth 4 -Compress }} }}";
        foreach (var argument in new[] { "-NoProfile", "-ExecutionPolicy", "Bypass", "-Command", command }) start.ArgumentList.Add(argument);
        try
        {
            using var run = Process.Start(start)!; var error = run.StandardError.ReadToEndAsync(); var output = run.StandardOutput.ReadToEnd();
            run.WaitForExit(); return (run.ExitCode, output + error.Result);
        }
        catch (System.ComponentModel.Win32Exception) { return null; }
    }
    string Fixture(string name) { Make($"pilot-settings/{name}/DCS/Config/autoexec.cfg", "options.graphics.maxfps = 180"); return Make($"pilot-settings/{name}/DCS/Config/options.lua", Lua); }
    // Nothing changed: both files are reported unchanged.
    Fixture("same");
    if (Run("same", "Record") is not { } recorded) { Skip("PowerShell 7 (pwsh) is not on PATH"); return; }
    Require(recorded.Exit == 0 && File.ReadAllText(Path.Combine(root, "pilot-settings/same/state.json")).Contains("\"dcsRunning\": false", StringComparison.Ordinal), "Record: " + recorded.Output);
    Require(Run("same", "Compare") is { Exit: 0 } same && same.Output.Contains("\"dcsRan\":false", StringComparison.Ordinal) && same.Output.Contains("options.lua", StringComparison.Ordinal) && same.Output.Contains("autoexec.cfg", StringComparison.Ordinal)
        && same.Output.Contains("\"changed\":[]", StringComparison.Ordinal), "Unchanged passes");
    // Changed with no DCS anywhere: the test changed the pilot's file, which fails. A removed file fails the same way.
    var changed = Fixture("changed"); Run("changed", "Record"); File.AppendAllText(changed, "\n-- written by a test");
    Require(Run("changed", "Compare") is { } failed && failed.Exit != 0 && failed.Output.Contains("changed during the release test", StringComparison.Ordinal) && failed.Output.Contains("options.lua", StringComparison.Ordinal), "A change without DCS fails");
    var removed = Fixture("removed"); Run("removed", "Record"); File.Delete(removed);
    Require(Run("removed", "Compare") is { } gone && gone.Exit != 0, "A removed file fails");
    // Changed while DCS wrote its log since the run began: DCS rewrites options.lua, so a warning.
    var flown = Fixture("flown"); Run("flown", "Record"); File.AppendAllText(flown, "\n-- written by DCS"); Make("pilot-settings/flown/DCS/Logs/dcs.log", "=== Log opened");
    Require(Run("flown", "Compare") is { Exit: 0 } warned && warned.Output.Contains("DCS ran meanwhile", StringComparison.Ordinal) && warned.Output.Contains("\"dcsRan\":true", StringComparison.Ordinal), "A change with DCS's log written since only warns");
    // A dcs.log from before the run is no DCS.
    var old = Fixture("old-log"); File.SetLastWriteTimeUtc(Make("pilot-settings/old-log/DCS/Logs/dcs.log", "=== Log opened"), DateTime.UtcNow.AddHours(-1)); Run("old-log", "Record"); File.AppendAllText(old, "\n-- written by a test");
    Require(Run("old-log", "Compare") is { } stale && stale.Exit != 0, "An older dcs.log does not excuse a change");
    // A DCS running when the run began, or when it ends (this test's own process stands in for it).
    var self = Process.GetCurrentProcess().ProcessName;
    var running = Fixture("running"); Run("running", "Record", self); File.AppendAllText(running, "\n-- written by DCS");
    Require(Run("running", "Compare") is { Exit: 0 } atStart && atStart.Output.Contains("DCS ran meanwhile", StringComparison.Ordinal), "A DCS running at the start only warns");
    var later = Fixture("later"); Run("later", "Record"); File.AppendAllText(later, "\n-- written by DCS");
    Require(Run("later", "Compare", self) is { Exit: 0 } atEnd && atEnd.Output.Contains("DCS ran meanwhile", StringComparison.Ordinal), "A DCS running at the end only warns");
});
Test("Back to stock DCS with a lost record removes DCS Control's files in the DCS shown, and only there", () =>
{
    var f = LeftoverFixture("service");
    var distribution = Path.Combine(root, "leftovers/service-distribution");
    foreach (var (hash, i) in f.Own.Select((h, i) => (h, i))) Make($"leftovers/service-distribution/components/c{i}.dll.sha256", hash);
    var service = new ControlService(distribution, Path.Combine(root, "leftovers/service-state"));
    var exe = Path.Combine(f.Bin, "DCS.exe"); var options = Path.Combine(f.SavedGames, "Config/options.lua");
    Require(service.LeftoverFiles(null, null).Count == 0, "Without a DCS given, nothing is searched (never the pilot's real Saved Games)");
    Require(service.LeftoverFiles(exe, options).Count == 12 && service.Originals.Status().Count == 0, "Found, though the record is empty");
    Require(service.RestoreOriginals(exe, options).Complete, "Back to stock DCS completes");
    Require(service.LeftoverFiles(exe, options).Count == 0 && File.ReadAllText(Path.Combine(f.Bin, "dxgi.dll")).StartsWith("MZ ReShade"), "Removed, and the pilot's dxgi.dll is back");
    Require(File.ReadAllText(service.Originals.LogPath).Contains("Leftover without a record: removed"), "Each one is logged");
});
Test("Originals: a damaged or deleted baseline.json falls back to its previous copy, so no original is lost", () =>
{
    var bin = Path.Combine(root, "originals/record-prev/bin"); var dxgi = Make("originals/record-prev/bin/dxgi.dll", "ReShade");
    var store = new OriginalsStore(Path.Combine(root, "originals/record-prev/state"));
    var baseline = Path.Combine(store.Directory, "baseline.json");
    store.Apply(Plan("cheeky", Write(dxgi, "cheeky loader", bin)));
    Require(File.Exists(baseline + ".prev") && store.Status() is { State: "applied", Count: 1 }, "The previous generation is kept next to the record");
    // Cut short (a disk error, a sync tool): before 0.7 every Status() threw and the whole interface failed.
    File.WriteAllText(baseline, File.ReadAllText(baseline)[..40]);
    Require(store.Status() is { Count: 1, Problem: null } status && status.State != "damaged", "The previous copy is used");
    Require(File.Exists(baseline) && Directory.EnumerateFiles(store.Directory, "baseline.json.damaged-*").Any(), "Put back in place; the damaged file is kept");
    Require(File.ReadAllText(store.LogPath).Contains("its previous copy was put back"), "Logged");
    Require(store.RestoreOriginals().Complete && File.ReadAllText(dxgi) == "ReShade", "Back to stock DCS puts the original back");
    // Deleted by hand: the next apply would otherwise take DCS Control's own file for the original.
    store.Apply(Plan("cheeky", Write(dxgi, "cheeky loader", bin)));
    store.Apply(Plan("cheeky", Write(dxgi, "cheeky loader 2", bin)));
    File.Delete(baseline);
    Require(store.ReadCurrent() is not null && store.Status() is { State: "applied", Count: 1 }, "A deleted record comes back from its copy");
    Require(store.RestoreOriginals().Complete && File.ReadAllText(dxgi) == "ReShade");
    // A round trip through 0.6.6 (saves baseline.json, never .prev) leaves the copy behind: a record damaged after that
    // shows the damaged state instead of adopting the outdated copy.
    store.Apply(Plan("cheeky", Write(dxgi, "cheeky loader", bin)));
    File.SetLastWriteTimeUtc(baseline + ".prev", DateTime.UtcNow.AddMinutes(-10));
    File.WriteAllText(baseline, File.ReadAllText(baseline)[..40]);
    Require(store.Status() is { State: "damaged", Problem: { } stale } && stale.Contains("older than the record"), "A stale copy is refused");
    Require(store.ReadCurrent() is null, "Quick reads do not take the stale copy either");
});
Test("Back to stock DCS with a damaged record (and its copy) removes only DCS Control's own files and starts a new record", () =>
{
    var f = LeftoverFixture("damaged-record");
    foreach (var (hash, i) in f.Own.Select((h, i) => (h, i))) Make($"leftovers/damaged-record-distribution/components/c{i}.dll.sha256", hash);
    var service = new ControlService(Path.Combine(root, "leftovers/damaged-record-distribution"), Path.Combine(root, "leftovers/damaged-record-state"));
    var exe = Path.Combine(f.Bin, "DCS.exe"); var options = Path.Combine(f.SavedGames, "Config/options.lua");
    var baseline = Path.Combine(service.Originals.Directory, "baseline.json");
    Directory.CreateDirectory(service.Originals.Directory);
    // A newer version's record is not damage: nothing is touched, and the page says to install that version.
    File.WriteAllText(baseline, "{\"schemaVersion\": 3, \"files\": [], \"state\": \"clean\"}");
    Require(service.Originals.Status() is { State: "damaged", Problem: { } newer } && newer.Contains("newer version"), "Newer record shown, no exception");
    Require(service.RestoreOriginals(exe, options) is { Complete: false } refused && refused.Conflicts.Single() == OriginalsStore.NewerMessage && service.LeftoverFiles(exe, options).Count == 12, "Refused, nothing removed");
    File.WriteAllText(baseline, "{\"schemaVersion\": 2, \"files\": [{\"path\": "); File.WriteAllText(baseline + ".prev", "\0\0\0");
    Require(service.Originals.Status() is { State: "damaged", Count: 0, Problem: { } problem } && problem.StartsWith(OriginalsStore.DamagedMessage), "A plain damaged state, never an exception");
    Require(service.Originals.ReadCurrent() is null && service.ReadAppliedProfile() is null && service.LeftoverFiles(exe, options).Count == 12, "Reads that only look keep working");
    Throws<OriginalsDamagedException>(() => service.SyncApplied(new VrProfile { FpsLimit = FpsLimitMode.Custom, RenderedFpsCap = 60 }, new() { DcsExecutable = exe, OptionsPath = options }));
    Require(File.ReadAllText(options) == Lua, "Launch refuses: nothing guessed, nothing written");
    var result = service.RestoreOriginals(exe, options);
    Require(result.Complete && result.Conflicts[0].Contains("damaged") && result.Conflicts[0].Contains("options.lua"), string.Join("; ", result.Conflicts));
    Require(service.LeftoverFiles(exe, options).Count == 0 && File.ReadAllText(Path.Combine(f.Bin, "dxgi.dll")).StartsWith("MZ ReShade"), "DCS Control's own files went, the pilot's dxgi.dll is back");
    Require(service.Originals.Status() is { State: "clean", Count: 0, Problem: null } && Directory.EnumerateFiles(service.Originals.Directory, "baseline.json.damaged-*").Count() == 2, "A new record starts; the damaged one and its copy are kept");
});
Test("Back to stock DCS leaves an owned options.lua setting the pilot changed after DCS Control set it", () =>
{
    var config = Path.Combine(root, "originals/lua-pilot/Config"); var path = Make("originals/lua-pilot/Config/options.lua", Lua);
    var store = new OriginalsStore(Path.Combine(root, "originals/lua-pilot/state"));
    FileMutation Settings(params (string Key, string? Before, string After)[] changes)
    {
        var text = File.ReadAllText(path); foreach (var c in changes) text = new LuaOptions(text).SetLiteral(c.Key.Split('.'), c.After);
        return new(path, Hashing.FileSha256(path), Encoding.UTF8.GetBytes(text), "options", changes.Select(c => new LuaValueChange(c.Key, c.Before, c.After)).ToArray(), Root: config);
    }
    store.Apply(Plan("a", Settings(("graphics.maxFPS", "89", "60"), ("VR.enable", "false", "true"), ("VR.openxr_eyeGaze", null, "true"))));
    // The pilot sets Max FPS in DCS afterwards; DCS Control's other values stay as it set them.
    AtomicFile.WriteText(path, new LuaOptions(File.ReadAllText(path)).SetLiteral(["graphics", "maxFPS"], "120"));
    // A profile that no longer owns Max FPS stops owning it without undoing the pilot's value.
    AtomicFile.WriteText(path, new LuaOptions(File.ReadAllText(path)).SetLiteral(["VR", "openxr_eyeGaze"], "false"));
    store.Apply(Plan("b", Settings(("graphics.maxFPS", "89", "120"), ("VR.enable", "false", "true"))));
    Require(new LuaOptions(File.ReadAllText(path)).Get("VR", "openxr_eyeGaze") == "false", "Dropped by the new profile, the pilot's value stays");
    AtomicFile.WriteText(path, new LuaOptions(File.ReadAllText(path)).SetLiteral(["graphics", "maxFPS"], "144"));
    Require(store.RestoreOriginals().Complete);
    var lua = new LuaOptions(File.ReadAllText(path));
    Require(lua.Get("graphics", "maxFPS") == "144" && lua.Get("VR", "enable") == "false", "The pilot's 144 stays; the untouched setting goes back");
    Require(File.ReadAllText(store.LogPath).Contains("graphics.maxFPS changed after DCS Control set it"), "Logged");
    // Unchanged since: back to the exact original bytes, as before.
    AtomicFile.WriteText(path, Lua);
    store.Apply(Plan("c", Settings(("graphics.maxFPS", "89", "60"))));
    Require(store.RestoreOriginals().Complete && File.ReadAllText(path) == Lua);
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
Test("Originals: another program's file updated after DCS Control replaced it is backed up again and never downgraded", () =>
{
    var bin = Path.Combine(root, "originals/foreign-update/bin"); var dxgi = Make("originals/foreign-update/bin/dxgi.dll", "ReShade 6.0");
    var store = new OriginalsStore(Path.Combine(root, "originals/foreign-update/state"));
    store.Apply(Plan("cheeky", Write(dxgi, "cheeky loader", bin)));
    // ReShade's updater puts its newer dxgi.dll back over DCS Control's loader.
    AtomicFile.WriteText(dxgi, "ReShade 6.1");
    var again = store.Apply(Plan("cheeky", Write(dxgi, "cheeky loader", bin)));
    Require(File.ReadAllText(dxgi) == "cheeky loader" && again.ReplacedForeign.SequenceEqual([dxgi]), "The newer file is backed up before it is replaced, and reported");
    Require(store.RestoreOriginals().Complete && File.ReadAllText(dxgi) == "ReShade 6.1", "Back to stock DCS brings back the newer file, not the older original");
    // Updated again after the last apply, then Back to stock DCS: the newer file stays; nothing older is written over it.
    AtomicFile.WriteText(dxgi, "ReShade 6.0");
    store.Apply(Plan("cheeky", Write(dxgi, "cheeky loader", bin)));
    AtomicFile.WriteText(dxgi, "ReShade 6.2");
    Require(store.RestoreOriginals().Complete && File.ReadAllText(dxgi) == "ReShade 6.2", "A newer file found at restore is left as it is");
    Require(store.Status() is { Count: 0, State: "clean" }, "Nothing left to restore");
    // Another DCS Control copy (a dev build, another state folder) writes its own Cheeky loader there: never the pilot's.
    store.Apply(Plan("cheeky", Write(dxgi, "cheeky loader", bin)));
    var backups = Directory.GetFiles(store.Directory, "*.original").Length;
    AtomicFile.WriteText(dxgi, "another copy's CheekyFoveatedDLSS loader");
    Require(store.Apply(Plan("cheeky", Write(dxgi, "cheeky loader", bin))).ReplacedForeign.Count == 0, "A Cheeky loader is not taken as a newer original");
    Require(store.RestoreOriginals().Complete && File.ReadAllText(dxgi) == "ReShade 6.2", "Back to stock DCS still brings back the pilot's file");
    // A newer file taking over leaves no orphaned backup of the older one.
    store.Apply(Plan("cheeky", Write(dxgi, "cheeky loader", bin))); AtomicFile.WriteText(dxgi, "ReShade 6.3");
    store.Apply(Plan("cheeky", Write(dxgi, "cheeky loader", bin)));
    Require(Directory.GetFiles(store.Directory, "*.original").Length == backups, "The superseded backup is deleted");
    Require(store.RestoreOriginals().Complete && File.ReadAllText(dxgi) == "ReShade 6.3");
});
Test("Originals: a backup that went missing (an antivirus quarantine) never has its name reused for the next backup", () =>
{
    var bin = Path.Combine(root, "originals/quarantined/bin"); var dxgi = Make("originals/quarantined/bin/dxgi.dll", "ReShade 6.0");
    var store = new OriginalsStore(Path.Combine(root, "originals/quarantined/state"));
    store.Apply(Plan("cheeky", Write(dxgi, "cheeky loader", bin)));
    // The only (so the highest-numbered) backup disappears, then ReShade's updater puts its newer dxgi.dll back.
    var lost = Directory.GetFiles(store.Directory, "*.original").Single(); File.Delete(lost);
    AtomicFile.WriteText(dxgi, "ReShade 6.1");
    store.Apply(Plan("cheeky", Write(dxgi, "cheeky loader", bin)));
    // Before: the new backup took the lost one's name, and deleting the superseded entry's backup deleted it.
    Require(Directory.GetFiles(store.Directory, "*.original") is [var kept] && kept != lost && File.ReadAllText(kept) == "ReShade 6.1", "The newer file's backup is kept under a new name");
    Require(store.RestoreOriginals().Complete && File.ReadAllText(dxgi) == "ReShade 6.1", "Back to stock DCS brings back the newer file");
});
Test("Originals: another program's library the pilot installs where DCS Control's file was (an empty path before) is backed up, and a newer one survives a profile without it", () =>
{
    var bin = Path.GetFullPath(Path.Combine(root, "originals/pilot-install/bin")); System.IO.Directory.CreateDirectory(bin); var dxgi = Path.Combine(bin, "dxgi.dll"); var other = Path.Combine(bin, "other.dll");
    var store = new OriginalsStore(Path.Combine(root, "originals/pilot-install/state"));
    store.Apply(Plan("cheeky", Write(dxgi, "cheeky loader", bin)));
    // ReShade installed while the profile is applied: the next apply backs it up before writing the loader again.
    AtomicFile.WriteText(dxgi, "MZ ReShade 6.0");
    Require(store.Apply(Plan("cheeky", Write(dxgi, "cheeky loader", bin))).ReplacedForeign.SequenceEqual([dxgi]), "Backed up and reported");
    Require(store.RestoreOriginals().Complete && File.ReadAllText(dxgi) == "MZ ReShade 6.0", "Back to stock DCS brings it back");
    // ReShade updated after DCS Control replaced it, then a profile without the loader: the newer file stays.
    store.Apply(Plan("cheeky", Write(dxgi, "cheeky loader", bin)));
    AtomicFile.WriteText(dxgi, "MZ ReShade 6.1");
    store.Apply(Plan("plain", Write(other, "other", bin)));
    Require(File.ReadAllText(dxgi) == "MZ ReShade 6.1", "The older original is not written over the newer file");
    Require(store.RestoreOriginals().Complete && File.ReadAllText(dxgi) == "MZ ReShade 6.1" && !File.Exists(other));
    // A library the pilot installed over DCS Control's on a path that was empty, then a profile without the loader:
    // the pilot's file stays (it was never backed up, so putting the path back would delete it).
    File.Delete(dxgi); store.Apply(Plan("cheeky", Write(dxgi, "cheeky loader", bin)));
    AtomicFile.WriteText(dxgi, "MZ OpenKneeboard");
    store.Apply(Plan("plain", Write(other, "other", bin)));
    Require(File.ReadAllText(dxgi) == "MZ OpenKneeboard", "Kept across a profile switch");
    Require(store.RestoreOriginals().Complete && File.ReadAllText(dxgi) == "MZ OpenKneeboard", "and by Back to stock DCS");
});
Test("Originals: bytes of DCS Control's own components already there count as absent", () =>
{
    var bin = Path.Combine(root, "originals/leftover/bin"); var managed = Path.Combine(root, "originals/leftover/managed");
    var loader = Make("originals/leftover/bin/dxgi.dll", "focus loader"); var host = Make("originals/leftover/bin/Cheeky/Host.dll", "cheeky host");
    var profile = Make("originals/leftover/managed/profiles/p/profile.json", "an older profile");
    var store = new OriginalsStore(Path.Combine(root, "originals/leftover/state"), ownHashes: () => new HashSet<string> { Hashing.BytesSha256(Encoding.UTF8.GetBytes("cheeky host")) });
    var applied = store.Apply(Plan("p",
        new(loader, Hashing.FileSha256(loader), Encoding.UTF8.GetBytes("upstream loader"), "loader", Root: bin, OwnHashes: [Hashing.BytesSha256(Encoding.UTF8.GetBytes("focus loader"))]),
        Write(host, "cheeky host v2", bin), new(profile, Hashing.FileSha256(profile), Encoding.UTF8.GetBytes("{}"), "profile", Root: managed, OwnedLocation: true)));
    Require(applied.ReplacedForeign.Count == 0 && store.Status().Files.All(f => f.Action == "remove" && !f.Foreign), "Leftovers of ours are not another program's files");
    Require(store.RestoreOriginals().Complete && !File.Exists(loader) && !File.Exists(host) && !File.Exists(profile) && !Directory.Exists(Path.Combine(bin, "Cheeky")) && Directory.Exists(bin), "Removed with their empty folder, never the root");
});
Test("Originals: options.lua keeps every user edit; only owned settings go back, and an unreadable file gets the whole original", () =>
{
    var config = Path.Combine(root, "originals/lua/Config"); var path = Make("originals/lua/Config/options.lua", Lua);
    var store = new OriginalsStore(Path.Combine(root, "originals/lua/state"));
    FileMutation Settings(params (string Key, string? Before, string After)[] changes)
    {
        var text = File.ReadAllText(path); foreach (var c in changes) text = new LuaOptions(text).SetLiteral(c.Key.Split('.'), c.After);
        return new(path, Hashing.FileSha256(path), Encoding.UTF8.GetBytes(text), "options", changes.Select(c => new LuaValueChange(c.Key, c.Before, c.After)).ToArray(), Root: config);
    }
    store.Apply(Plan("a", Settings(("VR.enable", "false", "true"), ("VR.openxr_eyeGaze", null, "true"))));
    var lua = new LuaOptions(File.ReadAllText(path)); Require(lua.Get("VR", "enable") == "true" && lua.Get("VR", "openxr_eyeGaze") == "true");
    // The user (or DCS) changes other settings and even an owned one.
    AtomicFile.WriteText(path, File.ReadAllText(path).Replace("maxFPS=89", "maxFPS=120").Replace("\"DLSS\"", "'DLSS'"));
    AtomicFile.WriteText(path, new LuaOptions(File.ReadAllText(path)).SetLiteral(["VR", "enable"], "false"));
    // A second profile owns graphics.maxFPS too; its original is the user's 120, eyeGaze is no longer used and goes back.
    store.Apply(Plan("b", Settings(("VR.enable", "false", "true"), ("graphics.maxFPS", "120", "45"))));
    lua = new LuaOptions(File.ReadAllText(path));
    Require(lua.Get("VR", "enable") == "true" && lua.Get("graphics", "maxFPS") == "45" && lua.Get("VR", "openxr_eyeGaze") is null, "Settings the new profile no longer uses went back");
    Require(store.Status().Files.Single() is { Action: "settings" } item && item.Detail!.Contains("graphics.maxFPS") && !item.Detail.Contains("openxr_eyeGaze"));
    AtomicFile.WriteText(path, File.ReadAllText(path).Replace("-- preserve comment", "-- DCS was here"));
    Require(store.RestoreOriginals().Complete);
    lua = new LuaOptions(File.ReadAllText(path));
    Require(lua.Get("VR", "enable") == "false" && lua.Get("graphics", "maxFPS") == "120" && lua.Get("VR", "openxr_eyeGaze") is null && lua.Get("graphics", "Upscaling") == "'DLSS'" && File.ReadAllText(path).Contains("-- DCS was here"), "Owned settings back, the rest kept");
    // A file that can no longer be parsed (never executed) gets the whole original back.
    store.Apply(Plan("c", Settings(("VR.enable", "false", "true"))));
    AtomicFile.WriteText(path, "options={}\nos.execute('never')");
    Require(store.RestoreOriginals().Complete && new LuaOptions(File.ReadAllText(path)).Get("VR", "enable") == "false");
});
Test("Originals: an interrupted apply keeps every original; the next apply or Back to stock DCS finishes it", () =>
{
    var a = Make("originals/interrupted/a.cfg", "A"); var b = Path.Combine(root, "originals/interrupted/b.cfg");
    var store = new OriginalsStore(Path.Combine(root, "originals/interrupted/state"));
    try { store.Apply(Plan("p", Write(a, "a1"), Write(b, "b1")), i => { if (i == 1) throw new IOException("Injected failure"); }); throw new Exception("No failure"); }
    catch (IOException e) { Require(e.Message.Contains("Back to stock DCS") && e.Message.Contains("Injected failure"), e.Message); }
    Require(File.ReadAllText(a) == "a1" && !File.Exists(b) && store.Status() is { Count: 2, State: "applying", Current: null }, "Both originals recorded before anything was written");
    Require(store.Apply(Plan("p", Write(a, "a2"), Write(b, "b2"))).Current.Status == "applied" && File.ReadAllText(b) == "b2", "Launching again completes it");
    Require(store.RestoreOriginals().Complete && File.ReadAllText(a) == "A" && !File.Exists(b));
});
Test("Originals: a damaged backup is reported and kept listed; every other path is restored", () =>
{
    var a = Make("originals/damaged/a.cfg", "A"); var b = Make("originals/damaged/b.cfg", "B");
    var store = new OriginalsStore(Path.Combine(root, "originals/damaged/state"));
    store.Apply(Plan("p", Write(a, "a1"), Write(b, "b1")));
    File.WriteAllText(Directory.GetFiles(store.Directory, "*.original").Order().First(), "corrupt");
    var result = store.RestoreOriginals();
    Require(!result.Complete && result.Conflicts.Single().StartsWith(a) && File.ReadAllText(a) == "a1" && File.ReadAllText(b) == "B", "Damaged backup never written");
    Require(store.Status() is { Count: 1, State: "restoring" } && store.Apply(Plan("p", Write(a, "a2"))).Current is not null, "Still listed, and never blocks the next apply");
});
Test("Originals: a path a new profile drops, with a damaged backup, stays listed and does not block the apply", () =>
{
    var a = Make("originals/stale-damaged/a.cfg", "A"); var b = Make("originals/stale-damaged/b.cfg", "B");
    var store = new OriginalsStore(Path.Combine(root, "originals/stale-damaged/state"));
    store.Apply(Plan("p", Write(a, "a1"), Write(b, "b1")));
    File.WriteAllText(Directory.GetFiles(store.Directory, "*.original").Order().First(), "corrupt");
    Require(store.Apply(Plan("q", Write(b, "b2"))).Current.Status == "applied" && File.ReadAllText(a) == "a1" && store.Status().Count == 2, "Applied; the damaged path is kept for Back to stock DCS");
    var result = store.RestoreOriginals();
    Require(!result.Complete && result.Conflicts.Single().StartsWith(a) && File.ReadAllText(b) == "B");
});
Test("Originals: options.lua settings a new profile drops keep their originals when the write fails", () =>
{
    var config = Path.Combine(root, "originals/lua-fail/Config"); var path = Make("originals/lua-fail/Config/options.lua", Lua);
    var store = new OriginalsStore(Path.Combine(root, "originals/lua-fail/state"));
    FileMutation Settings(params (string Key, string? Before, string After)[] changes)
    {
        var text = File.ReadAllText(path); foreach (var c in changes) text = new LuaOptions(text).SetLiteral(c.Key.Split('.'), c.After);
        return new(path, Hashing.FileSha256(path), Encoding.UTF8.GetBytes(text), "options", changes.Select(c => new LuaValueChange(c.Key, c.Before, c.After)).ToArray(), Root: config);
    }
    store.Apply(Plan("a", Settings(("VR.enable", "false", "true"), ("VR.openxr_eyeGaze", null, "true"))));
    Throws<IOException>(() => store.Apply(Plan("b", Settings(("VR.enable", "false", "true"))), _ => throw new IOException("Injected failure")));
    Require(store.Status().Files.Single().Detail!.Contains("openxr_eyeGaze"), "The dropped setting's original is still recorded");
    Require(store.RestoreOriginals().Complete && new LuaOptions(File.ReadAllText(path)) is var lua && lua.Get("VR", "openxr_eyeGaze") is null && lua.Get("VR", "enable") == "false", "Back to stock DCS still puts it back");
});
Test("Originals: an in-place update records the new bytes and Back to stock DCS still brings the original back", () =>
{
    var settings = Make("originals/update/settings.cfg", "original"); var lua = Make("originals/update/options.lua", "options={VR={enable=false}}");
    var store = new OriginalsStore(Path.Combine(root, "originals/update/state"));
    Throws<InvalidOperationException>(() => store.UpdateInstalled([(settings, [1])])); // nothing applied
    store.Apply(Plan("p", Write(settings, "v1"), new(lua, Hashing.FileSha256(lua), Encoding.UTF8.GetBytes("options={VR={enable=true}}"), "lua", [new("VR.enable", "false", "true")])));
    AtomicFile.WriteText(settings, "edited");
    store.UpdateInstalled([(settings, Encoding.UTF8.GetBytes("v2"))]);
    Require(File.ReadAllText(settings) == "v2" && store.ReadCurrent()!.Entries.Single(e => e.Path == settings).InstalledSha256 == Hashing.FileSha256(settings), "Overwritten and recorded");
    Throws<InvalidOperationException>(() => store.UpdateInstalled([(lua, [9])]));
    Throws<InvalidOperationException>(() => store.UpdateInstalled([(Path.Combine(root, "originals/update/other"), [9])]));
    Throws<InvalidDataException>(() => store.UpdateInstalled([(settings, [9]), (settings, [8])]));
    Require(store.RestoreOriginals().Complete && File.ReadAllText(settings) == "original" && new LuaOptions(File.ReadAllText(lua)).Get("VR", "enable") == "false");
});
// This PC on 2026-10-05: an app started inside another app's sandbox kept its journals in a private copy of
// %LOCALAPPDATA% (Packages\<package>\LocalCache\Local\DcsControl). Its profile (journal A, applied) owned the DCS files;
// the normally started app could not see A, so its own apply (journal B) found A's files: Cheeky's host, runtime and INI
// and the managed files were gone (removed in between, recorded nowhere), dxgi.dll, dxgi2.dll and nvngx_dlssnr.dll were
// A's bytes and were "backed up" as originals, and options.lua already held A's settings. Both journals say "applied".
Test("Conversion: two applied journals (this PC's state) give the true originals; Back to stock DCS and a new apply work", () =>
{
    var dir = Path.Combine(root, "convert-two-applied"); var bin = Path.Combine(dir, "DCSWorld/bin"); var config = Path.Combine(dir, "Saved Games/DCS/Config");
    var managed = Path.Combine(dir, "state/managed"); var profileDir = Path.Combine(managed, "profiles/pimax-qv-dlss5-fg-boost");
    Directory.CreateDirectory(bin); Directory.CreateDirectory(managed);
    var original = "options = {\n\t[\"graphics\"] = {\n\t\t[\"sync\"] = false,\n\t\t[\"maxFPS\"] = 90,\n\t},\n\t[\"miscellaneous\"] = {\n\t\t[\"launcher\"] = true,\n\t},\n\t[\"VR\"] = {\n\t\t[\"enable\"] = true,\n\t},\n}\n";
    var options = Make("convert-two-applied/Saved Games/DCS/Config/options.lua", original);
    var dxgi = Path.Combine(bin, "dxgi.dll"); var dxgi2 = Path.Combine(bin, "dxgi2.dll"); var cheekyDir = Path.Combine(bin, "CheekyFoveatedDLSS");
    var host = Path.Combine(cheekyDir, "CheekyFoveatedDLSSHost.dll"); var runtimeDll = Path.Combine(cheekyDir, "CheekyFoveatedDLSSRuntime.dll");
    var ini = Path.Combine(cheekyDir, "CheekyFoveatedDLSS.ini"); var nvngx = Path.Combine(cheekyDir, "nvngx_dlssnr.dll");
    var layer = Path.Combine(profileDir, "cheeky/CheekyOpenXRLayer.dll"); var profileJson = Path.Combine(profileDir, "profile.json"); var launchJson = Path.Combine(profileDir, "launch.json");
    var loaderLog = Path.Combine(bin, "CheekyFoveatedDLSS-Loader.log"); var hostLog = Path.Combine(cheekyDir, "CheekyFoveatedDLSS-Host.log");
    var userFile = Make("convert-two-applied/DCSWorld/bin/user-mod.txt", "not ours");
    FileMutation Bin(string path, string content, IReadOnlyList<string>? logs = null) => new(path, File.Exists(path) ? Hashing.FileSha256(path) : null, Encoding.UTF8.GetBytes(content), "fixture", RuntimeLogs: logs, Root: bin);
    FileMutation Managed(string path, string content) => new(path, File.Exists(path) ? Hashing.FileSha256(path) : null, Encoding.UTF8.GetBytes(content), "fixture", Root: managed);
    FileMutation Options(params (string Key, string Before, string After)[] changes)
    {
        var text = File.ReadAllText(options); foreach (var c in changes) text = new LuaOptions(text).SetLiteral(c.Key.Split('.'), c.After);
        return new(options, Hashing.FileSha256(options), Encoding.UTF8.GetBytes(text), "options", changes.Select(c => new LuaValueChange(c.Key, c.Before, c.After)).ToArray(), Root: config);
    }
    var sandboxCopy = new TransactionStore(Path.Combine(dir, "Packages/Claude_fixture/LocalCache/Local/DcsControl/transactions"));
    var realStore = new TransactionStore(Path.Combine(dir, "state/transactions"));
    // Older history in the real store, fully restored: ignored.
    var old = realStore.Apply(Plan("pimax-qv-dlss5-fg-boost", Bin(dxgi, "loader v0"), Managed(profileJson, "{\"v\":0}")));
    Require(realStore.Restore(old.Id).Complete && !File.Exists(dxgi));
    // Journal A (17:37Z, sandboxed app): options.lua MOD (launcher true -> false), everything else NEW.
    var logs = new[] { loaderLog, hostLog };
    var a = sandboxCopy.Apply(Plan("pimax-qv-dlss5-fg-boost", Options(("miscellaneous.launcher", "true", "false")), Bin(dxgi, "focus loader", logs), Bin(dxgi2, "prefetch fix"),
        Bin(host, "host A"), Bin(runtimeDll, "runtime A"), Bin(ini, "[A]\nX=1\n"), Managed(layer, "layer A"), Bin(nvngx, "user runtime 310.8"), Managed(profileJson, "{\"v\":1}"), Managed(launchJson, "{\"v\":1}")));
    File.WriteAllText(loaderLog, "log"); File.WriteAllText(hostLog, "log");
    // In between: the Cheeky files and the managed files disappear without any journal noting it.
    foreach (var gone in new[] { host, runtimeDll, ini, layer, profileJson, launchJson }) File.Delete(gone);
    // Journal B (21:20Z, normally started app): options.lua MOD (graphics.sync false -> false), dxgi.dll, dxgi2.dll and
    // nvngx_dlssnr.dll MOD with A's bytes as "originals", Cheeky files and managed files NEW.
    var b = realStore.Apply(Plan("pimax-qv-dlss5-fg-boost", Options(("graphics.sync", "false", "false")), Bin(dxgi, "focus loader", logs), Bin(dxgi2, "prefetch fix"),
        Bin(host, "host B"), Bin(runtimeDll, "runtime B"), Bin(ini, "[B]\nX=2\n"), Managed(layer, "layer B"), Bin(nvngx, "user runtime 310.8"), Managed(profileJson, "{\"v\":2}"), Managed(launchJson, "{\"v\":2}")));
    Require(a.Status == "applied" && b.Status == "applied" && b.Entries.Count(e => e.PreviousSha256 is not null) == 4, "The fixture reproduces two applied journals with 4 MOD and 6 NEW entries in B");
    var store = new OriginalsStore(Path.Combine(dir, "state/originals"), () => [realStore.StateDirectory, sandboxCopy.StateDirectory]);
    var status = store.Status();
    Require(status.Count == 10 && status.State == "applied" && status.ProfileId == "pimax-qv-dlss5-fg-boost" && status.Current!.Id == b.Id, "Ten paths, the newest applied journal is the applied profile");
    var lua = status.Files.Single(f => f.Path == options);
    Require(lua.Action == "settings" && lua.Detail == "miscellaneous.launcher, graphics.sync", "options.lua: launcher from A (true), sync from B: " + lua.Detail);
    Require(status.Files.Where(f => f.Path != options).All(f => f.Action == "remove" && !f.Foreign), "Every other path was absent before DCS Control: " + string.Join(", ", status.Files.Where(f => f.Action != "remove").Select(f => f.Path)));
    Require(Directory.Exists(realStore.StateDirectory + ".converted") && !Directory.Exists(realStore.StateDirectory) && Directory.Exists(sandboxCopy.StateDirectory), "The old folder is kept renamed; the sandbox copy is left as it is");
    Require(File.ReadAllText(store.LogPath).Contains("2 journals were marked applied at once"), "The conversion is logged");
    // The launch contract reads the applied profile; Back to stock DCS puts back the true originals.
    Require(store.ReadCurrent()!.Entries.Count == 10);
    Require(store.RestoreOriginals().Complete, "Back to stock DCS completes");
    Require(File.ReadAllText(options) == original, "options.lua is the true original");
    Require(!File.Exists(dxgi) && !File.Exists(dxgi2) && !Directory.Exists(cheekyDir) && !File.Exists(loaderLog) && !Directory.Exists(profileDir + "/cheeky") && !File.Exists(profileJson), "DCS Control's files are gone, A's leftovers included");
    Require(File.ReadAllText(userFile) == "not ours" && Directory.Exists(bin), "Nothing else touched");
    // A new apply works on the clean state and is restorable again.
    var again = store.Apply(Plan("next", Options(("miscellaneous.launcher", "true", "false")), Bin(dxgi, "focus loader"), Managed(profileJson, "{\"v\":3}")));
    Require(again.ReplacedForeign.Count == 0 && store.Status().Count == 3 && store.RestoreOriginals().Complete && File.ReadAllText(options) == original && !File.Exists(dxgi));
});
Test("Conversion: unreadable or damaged journals are skipped and logged, never deleted", () =>
{
    var dir = Path.Combine(root, "convert-damaged"); var legacy = Path.Combine(dir, "state/transactions");
    var file = Make("convert-damaged/bin/settings.cfg", "original");
    var journal = new TransactionStore(legacy).Apply(Plan("p", Write(file, "installed")));
    File.WriteAllText(Path.Combine(legacy, journal.Id, journal.Entries[0].BackupFile!), "damaged");
    var broken = Path.Combine(legacy, new string('a', 32)); Directory.CreateDirectory(broken); File.WriteAllText(Path.Combine(broken, "journal.json"), "{\"schemaVersion\":1,\"futureField\":true");
    var store = new OriginalsStore(Path.Combine(dir, "state/originals"), () => [legacy]);
    Require(store.Status() is { Count: 0, State: "applied" }, "The damaged path is left out; the profile is still known");
    var log = File.ReadAllText(store.LogPath);
    Require(log.Contains("Skipped unreadable journal") && log.Contains("backup is missing or damaged"), log);
    Require(File.Exists(Path.Combine(legacy + ".converted", new string('a', 32), "journal.json")) && File.ReadAllText(file) == "installed", "Kept for inspection; the file stays as it is");
});
Test("Cheeky ratios are written inside Cheeky's own range, so it never rewrites them", () =>
{
    var ini = ConfigurationWriters.Cheeky(new VrProfile { PeripheralScale = .19, FoveaWidth = .1, FoveaHeight = .37, QuadViews = QuadProvider.None, FoveatedDlss = true });
    Require(ini.Contains("PeripheralDlaaScale=0.2") && ini.Contains("Width=0.2") && ini.Contains("Height=0.37") && ini.Contains("NrWidth=0.2"));
    Require(ConfigurationWriters.Cheeky(new VrProfile { NeuralStyle = NeuralStyle.Cinematic }).Contains("NrStyle=2"));
});
Test("The DLSS 5 toggle key reaches Cheeky as virtual-key:modifiers and unknown keys are rejected", () =>
{
    Require(NeuralHotkeys.Environment(NeuralHotkeys.Default) == "123:5" && NeuralHotkeys.Environment("Off") == "0:0");
    Require(NeuralHotkeys.Environment("Ctrl+Alt+Shift+F10") == "121:7");
    Require(new VrProfile().NeuralToggleKey == "Ctrl+Shift+F12");
    Require(ProfileValidation.Validate(new VrProfile { NeuralToggleKey = "Scroll" }).Any(i => i.Code == "neural-hotkey" && i.Severity == IssueSeverity.Error));
    Require(ProfileValidation.Validate(new VrProfile()).All(i => i.Code != "neural-hotkey"));
});
Test("Triple frame generation writes the fork's triple_frame_gen and paces DCS at a third of the refresh", () =>
{
    var triple = new VrProfile { FrameGen = FrameGeneration.Nvidia, FrameGenFactor = 3, FpsLimit = FpsLimitMode.MatchRefresh, HeadsetRefreshHz = 90 };
    Require(ConfigurationWriters.Ofxr(triple).Contains("triple_frame_gen=1") && ConfigurationWriters.Ofxr(triple with { FrameGenFactor = 2 }).Contains("triple_frame_gen=0"));
    Require(FramePacing.Multiplier(triple) == 3 && FramePacing.RequestedCap(triple) == 30 && FramePacing.Multiplier(triple with { FrameGen = FrameGeneration.Off }) == 1);
    Require(ProfileValidation.Validate(triple with { FrameGenFactor = 4 }).Any(i => i.Code == "framegen-factor"));
    var auto = triple with { FrameGenFactor = VrProfile.FrameGenAuto };
    Require(new VrProfile().FrameGenFactor == VrProfile.FrameGenAuto && ConfigurationWriters.Ofxr(auto).Contains("adaptive_frame_gen=1") && ConfigurationWriters.Ofxr(auto).Contains("triple_frame_gen=0") && ConfigurationWriters.Ofxr(triple).Contains("adaptive_frame_gen=0"));
    // Moving-edge solving (level 1) only where it measured better: Medium preset, one-way flow (the defaults).
    Require(ConfigurationWriters.Ofxr(new VrProfile { FrameGen = FrameGeneration.Nvidia }).Contains("nvidia_occlusion_aware=1")
        && ConfigurationWriters.Ofxr(new VrProfile { FrameGen = FrameGeneration.Nvidia, FlowPreset = NvidiaFlowPreset.Fast }).Contains("nvidia_occlusion_aware=0")
        && ConfigurationWriters.Ofxr(new VrProfile { FrameGen = FrameGeneration.Nvidia, BidirectionalFlow = true }).Contains("nvidia_occlusion_aware=0"));
    Require(ConfigurationWriters.Ofxr(new VrProfile { FrameGen = FrameGeneration.Nvidia }).Contains("cockpit_mask=1") && ConfigurationWriters.Ofxr(new VrProfile { FrameGen = FrameGeneration.Nvidia }).Contains("cockpit_depth=1"), "The cockpit mask and depth consumers are on with Framegen");
    Require(ConfigurationWriters.Ofxr(new VrProfile { FrameGen = FrameGeneration.Nvidia }).Contains("dcs_motion=1") && ConfigurationWriters.Ofxr(new VrProfile { FrameGen = FrameGeneration.FidelityFx }).Contains("dcs_motion=0"), "DCS motion vectors on the NVIDIA path only");
    // Auto with frame generation only when needed (the default) asks DCS for the full refresh rate; without it, half.
    Require(FramePacing.Multiplier(auto) == 2 && FramePacing.RequestedCap(auto) == 90 && FramePacing.RequestedCap(auto with { FrameGenAdaptiveCadence = false }) == 45 && ProfileValidation.Validate(auto).All(i => i.Code != "framegen-factor"));
    Require(ConfigurationWriters.QuadViews(new VrProfile { QuadTurbo = true }).Contains("turbo_mode=1") && ConfigurationWriters.QuadViews(new VrProfile()).Contains("turbo_mode=0"));
    // Turbo and frame generation both pace the frames: with frame generation on, Turbo is written off and the choice is kept.
    foreach (var generator in new[] { FrameGeneration.Nvidia, FrameGeneration.FidelityFx })
    { var both = new VrProfile { QuadTurbo = true, FrameGen = generator }; Require(ConfigurationWriters.QuadViews(both).Contains("turbo_mode=0") && both.QuadTurbo && !both.UsesQuadTurbo, "Turbo is off with " + generator); }
    {
        var tracked = ConfigurationWriters.QuadViews(new VrProfile { FrameGen = FrameGeneration.Nvidia });
        Require(tracked.Contains("dcsvr_saccade_widening=1") && tracked.Contains("dcsvr_saccade_lead_ms=85") && tracked.Contains("dcsvr_gaze_deadzone=0.5") && tracked.Contains("dcsvr_saccade_max_extend=0.5"));
        var fixedGaze = ConfigurationWriters.QuadViews(new VrProfile { Gaze = GazeMode.Fixed });
        bool Line(string text, string line) => text.ReplaceLineEndings("\n").Split('\n').Any(l => l.Trim() == line);
        // With frame generation: the tail and the ease too, the lead the frame generation latency (55 / 85 ms), no hold, up to 0.5.
        Require(Line(tracked, "dcsvr_saccade_tail=1") && Line(tracked, "dcsvr_saccade_hold_ms=0") && Line(tracked, "dcsvr_lost_ease_ms=150"), "frame generation: the tail and the ease");
        var twoX = ConfigurationWriters.QuadViews(new VrProfile { FrameGen = FrameGeneration.Nvidia, FrameGenFactor = 2 });
        Require(Line(twoX, "dcsvr_saccade_lead_ms=55") && Line(twoX, "dcsvr_saccade_hold_ms=0") && Line(twoX, "dcsvr_saccade_max_extend=0.5") && Line(twoX, "dcsvr_saccade_tail=1"));
        // Frame generation with the tail off: the values flown with it before the tail.
        var fgNoTail = ConfigurationWriters.QuadViews(new VrProfile { FrameGen = FrameGeneration.Nvidia, FrameGenFactor = 2, QuadSaccadeTail = false, QuadLostGazeEase = false });
        Require(Line(fgNoTail, "dcsvr_saccade_tail=0") && Line(fgNoTail, "dcsvr_saccade_lead_ms=55") && Line(fgNoTail, "dcsvr_saccade_hold_ms=40") && Line(fgNoTail, "dcsvr_saccade_max_extend=0.35") && Line(fgNoTail, "dcsvr_lost_ease_ms=0"), "frame generation, tail off: the flown values");
        // Eye-tracked without frame generation: the tail with a 40 ms lead, no hold, up to 0.5, and the lost-gaze ease.
        var noFrameGen = ConfigurationWriters.QuadViews(new VrProfile());
        Require(Line(noFrameGen, "dcsvr_saccade_tail=1") && Line(noFrameGen, "dcsvr_saccade_end_speed=50") && Line(noFrameGen, "dcsvr_saccade_lead_ms=40") &&
                Line(noFrameGen, "dcsvr_saccade_hold_ms=0") && Line(noFrameGen, "dcsvr_saccade_max_extend=0.5") && Line(noFrameGen, "dcsvr_lost_ease_ms=150"), "eye tracked without frame generation: the tail and the ease");
        // Each switch off: the keys of the filter before them.
        var noTail = ConfigurationWriters.QuadViews(new VrProfile { QuadSaccadeTail = false });
        Require(Line(noTail, "dcsvr_saccade_tail=0") && Line(noTail, "dcsvr_saccade_lead_ms=25") && Line(noTail, "dcsvr_saccade_hold_ms=40") && Line(noTail, "dcsvr_saccade_max_extend=0.35"), "Stay ahead until your eyes land, off: the lead as before");
        var noLead = ConfigurationWriters.QuadViews(new VrProfile { QuadSaccadeLead = false });
        Require(Line(noLead, "dcsvr_saccade_tail=0") && Line(noLead, "dcsvr_saccade_lead_ms=25"), "the tail follows Focus ahead of fast eye movements");
        Require(Line(ConfigurationWriters.QuadViews(new VrProfile { QuadLostGazeEase = false }), "dcsvr_lost_ease_ms=0"), "Slide back when tracking is lost, off: the jump");
        // A fixed focus is untouched: no gaze filter keys on, no edge match.
        Require(Line(fixedGaze, "dcsvr_saccade_widening=0") && Line(fixedGaze, "dcsvr_gaze_deadzone=0") && Line(fixedGaze, "dcsvr_saccade_tail=0") && Line(fixedGaze, "dcsvr_lost_ease_ms=0") &&
                Line(fixedGaze, "dcsvr_saccade_lead_ms=25") && Line(fixedGaze, "dcsvr_saccade_hold_ms=40") && Line(fixedGaze, "dcsvr_saccade_max_extend=0.35") && Line(fixedGaze, "dcsvr_edge_match=0"), "a fixed focus has no gaze to filter");
        Require(new VrProfile() is { QuadSaccadeTail: true, QuadLostGazeEase: true, QuadEdgeMatch: false }, "the tail and the ease on by default, edge match off");
        // Computed values stay out of the draft comparison (a changed frame generation must not read as two more changes).
        var changed = ControlService.ChangedSettings(new VrProfile { FrameGen = FrameGeneration.Nvidia }, new VrProfile());
        Require(!changed.Contains("quadSaccadeHoldMs") && !changed.Contains("quadSaccadeMaxExtend") && !changed.Contains("quadSaccadeLeadMs"), string.Join(",", changed));
        var off = ConfigurationWriters.QuadViews(new VrProfile { QuadSaccadeLead = false, QuadGazeStabilize = false });
        Require(Line(off, "dcsvr_saccade_widening=0") && Line(off, "dcsvr_gaze_deadzone=0") && Line(tracked, "dcsvr_gaze_deadzone=0.5"));
    }
    Require(ConfigurationWriters.QuadViews(new VrProfile()).Contains("focus_view_shape=2") && ConfigurationWriters.QuadViews(new VrProfile { QuadRoundFocus = false }).Contains("focus_view_shape=8"));
    Require(ConfigurationWriters.QuadViews(new VrProfile()).Contains("dcsvr_periphery_sharpen=0.3") && ConfigurationWriters.QuadViews(new VrProfile { QuadPeripheryContrast = 0 }).Split('\n').Any(l => l.Trim() == "dcsvr_periphery_sharpen=0"));
    Require(ProfileValidation.Validate(new VrProfile { QuadPeripheryContrast = 1.5 }).Any(i => i.Code == "quad-periphery-contrast"));
    Require(ConfigurationWriters.QuadViews(new VrProfile()).Contains("dcsvr_sharpen_taper=1") && ConfigurationWriters.QuadViews(new VrProfile { QuadSharpenTaper = false }).Contains("dcsvr_sharpen_taper=0"));
    Require(ConfigurationWriters.QuadViews(new VrProfile()).Split('\n').Any(l => l.Trim() == "dcsvr_edge_match=0") && ConfigurationWriters.QuadViews(new VrProfile { QuadEdgeMatch = true }).Contains("dcsvr_edge_match=0.6"), "edge match off by default, 0.6 when on");
    // Soft focus edge is part of Hide the focus edge (Fine-tune): off with it, whatever its own switch says.
    Require(ConfigurationWriters.QuadViews(new VrProfile { QuadEdgeMatch = true, QuadHideFocusEdge = false }).Split('\n').Any(l => l.Trim() == "dcsvr_edge_match=0"), "edge match off while Hide the focus edge is off");
    // Quad Views 0035-0037 (focus edge when the eyes jump): off by default, written as set, live.
    static bool QLine(string text, string line) => text.Split('\n').Any(l => l.Trim() == line);
    var jumpOff = ConfigurationWriters.QuadViews(new VrProfile { Gaze = GazeMode.EyeTracked, QuadHideFocusEdge = false, QuadBandMatchColor = true, QuadEdgeMatch = true });
    Require(QLine(jumpOff, "dcsvr_edge_match=0") && QLine(jumpOff, "dcsvr_temporal_saccade_reset=1") && QLine(jumpOff, "dcsvr_gaze_glide_ms=0") && QLine(jumpOff, "dcsvr_focus_fade_in=0")
        && QLine(jumpOff, "dcsvr_band_match=0") && QLine(jumpOff, "dcsvr_band_match_color=0"), "Hide the focus edge off: Quad Views as before, whatever the parts say");
    var jumpDefault = ConfigurationWriters.QuadViews(new VrProfile { Gaze = GazeMode.EyeTracked });
    Require(new VrProfile().QuadHideFocusEdge && QLine(jumpDefault, "dcsvr_temporal_saccade_reset=0") && QLine(jumpDefault, "dcsvr_gaze_glide_ms=40") && QLine(jumpDefault, "dcsvr_focus_fade_in=2")
        && QLine(jumpDefault, "dcsvr_band_match=1") && QLine(jumpDefault, "dcsvr_band_match_color=0"), "Hide the focus edge on by default with the flown values (glide 40 ms, fade-in 2, history kept, band match 1)");
    var jumpOn = ConfigurationWriters.QuadViews(new VrProfile { Gaze = GazeMode.EyeTracked, QuadGazeGlideMs = 40, QuadFocusFadeIn = 2, QuadKeepHistoryOnSaccade = true, QuadBandMatch = .5, QuadBandMatchColor = true });
    Require(QLine(jumpOn, "dcsvr_temporal_saccade_reset=0") && QLine(jumpOn, "dcsvr_gaze_glide_ms=40") && QLine(jumpOn, "dcsvr_focus_fade_in=2")
        && QLine(jumpOn, "dcsvr_band_match=0.5") && QLine(jumpOn, "dcsvr_band_match_color=1"), "eye-jump options written as set");
    Require(QLine(ConfigurationWriters.QuadViews(new VrProfile { Gaze = GazeMode.Fixed, QuadGazeGlideMs = 40 }), "dcsvr_gaze_glide_ms=0")
        && QLine(ConfigurationWriters.QuadViews(new VrProfile { QuadBandMatchColor = true, QuadBandMatch = 0 }), "dcsvr_band_match_color=0"), "no glide with a fixed focus; colour only with band match");
    Require(new[] { "dcsvr_temporal_saccade_reset", "dcsvr_gaze_glide_ms", "dcsvr_focus_fade_in", "dcsvr_band_match", "dcsvr_band_match_color" }
        .All(k => LiveSettings.IsLiveKey("settings.cfg", "exe:DCS." + k, "1", null)) && !LiveSettings.IsLiveKey("settings.cfg", "exe:DCS.dcsvr_band_match", "1", null, current07: false),
        "eye-jump keys apply live with a 0.7 Quad Views");
    Require(new[] { "quadHideFocusEdge", "quadGazeGlideMs", "quadFocusFadeIn", "quadKeepHistoryOnSaccade", "quadBandMatch", "quadBandMatchColor" }.All(n => LiveSettings.Find(n) is not null && LiveSettings.Live07.Contains(n)),
        "eye-jump settings are live fields (0.7 components)");
    Require(ProfileValidation.Validate(new VrProfile { QuadGazeGlideMs = 500 }).Any(e => e.Code == "quad-gaze-glide") && ProfileValidation.Validate(new VrProfile { QuadBandMatch = 2 }).Any(e => e.Code == "quad-band-match"), "eye-jump ranges validated");
    {
        // Periphery stability: off by default; on only with the bundled Quad Views in a VR flight; strength 0..1 -> 0..80 ms.
        bool Line(string text, string line) => text.ReplaceLineEndings("\n").Split('\n').Any(l => l.Trim() == line);
        var bundled = new VrProfile { QuadViews = QuadProvider.QuadViewsFoveated };
        Require(!new VrProfile().PeripheryStability && new VrProfile().PeripheryStabilityStrength == .5);
        Require(Line(ConfigurationWriters.QuadViews(bundled), "dcsvr_temporal=0") && Line(ConfigurationWriters.QuadViews(bundled), "dcsvr_temporal_tau_ms=40"));
        var on = bundled with { PeripheryStability = true };
        var onText = ConfigurationWriters.QuadViews(on);
        Require(on.UsesPeripheryStability && Line(onText, "dcsvr_temporal=1") && Line(onText, "dcsvr_temporal_ramp_deg=8") && Line(onText, "dcsvr_temporal_clip=1") && Line(onText, "dcsvr_temporal_debug=0"));
        Require(Line(ConfigurationWriters.QuadViews(on with { PeripheryStabilityStrength = 1 }), "dcsvr_temporal_tau_ms=80") && Line(ConfigurationWriters.QuadViews(on with { PeripheryStabilityStrength = 0 }), "dcsvr_temporal_tau_ms=0") && Line(ConfigurationWriters.QuadViews(on with { PeripheryStabilityStrength = .3 }), "dcsvr_temporal_tau_ms=24"));
        Require(Line(ConfigurationWriters.QuadViews(on with { Gaze = GazeMode.Fixed }), "dcsvr_temporal=1"), "a fixed focus is stabilised around its centre");
        foreach (var off in new[] { on with { QuadViews = QuadProvider.PimaxNative }, on with { QuadViews = QuadProvider.None }, on with { Desktop = true } })
            Require(!off.UsesPeripheryStability && Line(ConfigurationWriters.QuadViews(off), "dcsvr_temporal=0"));
        Require(ProfileValidation.Validate(on with { PeripheryStabilityStrength = 1.5 }).Any(i => i.Code == "periphery-stability-strength" && i.Severity == IssueSeverity.Error));
        Require(ProfileValidation.Validate(on with { PeripheryStabilityStrength = double.NaN }).Any(i => i.Code == "periphery-stability-strength"));
        Require(!ProfileValidation.Validate(on).Any(i => i.Code.StartsWith("periphery-stability")));
        Require(ProfileValidation.Validate(on with { QuadViews = QuadProvider.PimaxNative }).Any(i => i.Code == "periphery-stability-provider" && i.Severity == IssueSeverity.Warning));
        Require(!ProfileValidation.Validate(on with { Desktop = true }).Any(i => i.Code == "periphery-stability-provider"), "Optimizations only keeps the VR setting for later without a warning");
        Require(!ProfileValidation.Validate(on with { PeripheryStability = false, QuadViews = QuadProvider.PimaxNative }).Any(i => i.Code.StartsWith("periphery-stability")));
    }
});
Test("The smoothness buffer writes OFXR's deep_pipeline in 2x, 3x and Auto, on unless the profile turns it off", () =>
{
    var p = new VrProfile { FrameGen = FrameGeneration.Nvidia, FrameGenFactor = 2 };
    Require(p.FrameGenDeepPipeline && ConfigurationWriters.Ofxr(p).Contains("deep_pipeline=1"));
    var shallow = p with { FrameGenDeepPipeline = false };
    Require(ConfigurationWriters.Ofxr(shallow).Contains("deep_pipeline=0") && !ConfigurationWriters.Ofxr(shallow).Contains("deep_pipeline=1"));
    // OFXR fork patch 0007 applies deep_pipeline to 3x too, so the setting is written as chosen for every multiplier.
    foreach (var factor in new[] { 3, VrProfile.FrameGenAuto })
        Require(ConfigurationWriters.Ofxr(p with { FrameGenFactor = factor }).Contains("deep_pipeline=1") && ConfigurationWriters.Ofxr(shallow with { FrameGenFactor = factor }).Contains("deep_pipeline=0"), factor.ToString());
    // Profiles saved before the option existed keep the deeper pipeline they always had.
    Require(JsonData.Deserialize<VrProfile>("{\"id\":\"legacy\"}").FrameGenDeepPipeline);
    Require(JsonData.Deserialize<VrProfile>(JsonData.Serialize(shallow)) == shallow);
    // Any combination is valid: the fork runs 3X shallow whatever the setting says.
    Require(ProfileValidation.Validate(shallow with { FrameGenFactor = 3 }).Select(i => i.Code).SequenceEqual(ProfileValidation.Validate(p with { FrameGenFactor = 3 }).Select(i => i.Code)));
});
Test("The diagnostic overlay key reaches OFXR only with framegen and never clashes with the DLSS 5 key", () =>
{
    Require(new VrProfile().DiagnosticOverlayKey == "Alt+Shift+F12" && NeuralHotkeys.Environment("Alt+Shift+F12") == "123:6");
    Require(NeuralHotkeys.Environment(null, NeuralHotkeys.DiagnosticDefault) == "123:6");
    Require(ProfileValidation.Validate(new VrProfile { NeuralRendering = true, FrameGen = FrameGeneration.Nvidia, NeuralToggleKey = "Alt+Shift+F12" }).Any(i => i.Code == "hotkey-conflict"));
    Require(ProfileValidation.Validate(new VrProfile { DiagnosticOverlayKey = "Scroll" }).Any(i => i.Code == "diagnostic-hotkey"));
    Require(ProfileValidation.Validate(new VrProfile()).All(i => i.Code is not ("hotkey-conflict" or "diagnostic-hotkey")));
});
Test("Recorded hotkeys: any key with modifiers as virtual-key:modifiers, legacy labels still work", () =>
{
    Require(NeuralHotkeys.TryParse("123:5", out var k) && k == new Hotkey(0x7B, 5) && NeuralHotkeys.Label(k) == "Ctrl+Shift+F12" && NeuralHotkeys.Environment("123:5") == "123:5");
    Require(NeuralHotkeys.Same("Ctrl+Shift+F12", "123:5") && !NeuralHotkeys.Same("Ctrl+Shift+F12", "123:7"));
    Require(NeuralHotkeys.Label("101:2") == "Alt+Num 5" && NeuralHotkeys.Label("75:3") == "Ctrl+Alt+K" && NeuralHotkeys.Label("Off") == "Off" && NeuralHotkeys.Environment("0:0") == "0:0");
    foreach (var bad in new[] { "255:1", "12:8", "0:4", "a:1", "1:", ":1", "Scroll" }) Require(!NeuralHotkeys.TryParse(bad, out _) && NeuralHotkeys.Environment(bad) == "0:0", bad);
    // A modifier is needed unless the key works alone; modifier keys alone and Windows' own combinations are refused.
    Require(NeuralHotkeys.Problem(new(0x4B, 0)) is { } letter && letter.Contains("needs Ctrl, Alt or Shift"));
    Require(NeuralHotkeys.Problem(new(0x7B, 0)) is null && NeuralHotkeys.Problem(new(0x13, 0)) is null && NeuralHotkeys.Problem(new(0x91, 0)) is null);
    Require(NeuralHotkeys.Problem(new(0x11, 1)) is not null && NeuralHotkeys.Problem(new(0x73, 2)) is { } altF4 && altF4.Contains("Windows"));
    Require(ProfileValidation.Validate(new VrProfile { NeuralToggleKey = "75:0" }).Any(i => i.Code == "neural-hotkey" && i.Severity == IssueSeverity.Error));
    Require(ProfileValidation.Validate(new VrProfile { NeuralToggleKey = "75:7" }).All(i => i.Severity != IssueSeverity.Error || !i.Code.Contains("hotkey")));
    // A DCS default binding is a warning, only while the key is in use; the shipped defaults are free in DCS.
    Require(NeuralHotkeys.IsDcsDefault(new(0x70, 0)) && NeuralHotkeys.IsDcsDefault(new(0x4C, 1)) && !NeuralHotkeys.IsDcsDefault(new(0x7B, 5)) && !NeuralHotkeys.IsDcsDefault(new(0x7B, 6)));
    Require(NeuralHotkeys.All.Values.All(v => !NeuralHotkeys.IsDcsDefault(new(v.VirtualKey, v.Modifiers))), "earlier menu choices are free in DCS");
    // DCS binds physical keys (US names); the warning follows the keyboard layout. On AZERTY the key in DCS's "Z" place
    // types W, "A" types Q, and "M" sits where US has ";": Ctrl+W there is DCS's Ctrl+Z, not Ctrl+W.
    var azerty = new Dictionary<int, int> { [0x10] = 'A', [0x11] = 'Z', [0x1E] = 'Q', [0x2C] = 'W', [0x27] = 'M', [0x32] = 0xBC };
    var us = NeuralHotkeys.DcsDefaultsForLayout(scan => scan switch { 0x10 => 'Q', 0x11 => 'W', 0x1E => 'A', 0x2C => 'Z', 0x27 => 0xBA, 0x32 => 'M', _ => scan + 0x1000 });
    var fr = NeuralHotkeys.DcsDefaultsForLayout(scan => azerty.TryGetValue(scan, out var vk) ? vk : scan + 0x1000);
    Require(NeuralHotkeys.DcsDefaults.Contains("90:1") && NeuralHotkeys.DcsDefaults.Contains("87:1"), "DCS binds Ctrl+Z and Ctrl+W (US)");
    Require(us.Contains("90:1") && fr.Contains("87:1") && NeuralHotkeys.IsDcsDefault(new('W', 1), fr), "DCS's Ctrl+Z is Ctrl+W on AZERTY");
    Require(NeuralHotkeys.DcsDefaults.Contains("77:2") && fr.Contains("188:2") && !fr.Contains("77:2"), "DCS's Alt+M is Alt+, on AZERTY");
    // Layout-independent keys (F-keys, navigation, numpad) stay as they are; unmapped keys are dropped.
    Require(fr.Contains("112:0") && fr.Contains("33:1") && fr.Contains("96:0") && fr.All(c => int.Parse(c.Split(':')[0]) < 0xFF));
    Require(NeuralHotkeys.DcsDefaultsForCurrentLayout().Contains("112:0"), "The current layout's list keeps F1");
    var dcsKey = new VrProfile { NeuralRendering = true, NeuralToggleKey = "112:0" };
    Require(ProfileValidation.Validate(dcsKey).Any(i => i.Code == "neural-hotkey-dcs" && i.Severity == IssueSeverity.Warning && i.Message.StartsWith("F1 ")));
    Require(ProfileValidation.Validate(dcsKey with { NeuralRendering = false }).All(i => i.Code != "neural-hotkey-dcs"));
    // The same key in either spelling clashes; DeploymentPlanner passes recorded keys through unchanged.
    Require(ProfileValidation.Validate(new VrProfile { NeuralRendering = true, FrameGen = FrameGeneration.Nvidia, NeuralToggleKey = "123:6" }).Any(i => i.Code == "hotkey-conflict"));
    Require(ProfileValidation.Validate(new VrProfile { NeuralRendering = true, FrameGen = FrameGeneration.Nvidia, NeuralToggleKey = "Off", DiagnosticOverlayKey = "Off" }).All(i => i.Code != "hotkey-conflict"));
});
Test("The OFXR VRAM counter is off by default and written as diag_vram", () =>
{
    Require(!new VrProfile().DiagnosticVram && ConfigurationWriters.Ofxr(new VrProfile { FrameGen = FrameGeneration.Nvidia }).Contains("\ndiag_vram=0"));
    var on = ConfigurationWriters.Ofxr(new VrProfile { FrameGen = FrameGeneration.Nvidia, DiagnosticVram = true });
    Require(on.Contains("diag_vram=1") && on.IndexOf("diag_vram=1", StringComparison.Ordinal) < on.IndexOf("[diagnostics]", StringComparison.Ordinal), "in the [ofxr] section");
    Require(JsonData.Deserialize<VrProfile>("{\"id\":\"legacy\"}").DiagnosticVram == false);
});
Test("Smooth mouse cursor is off by default, written as smooth_cursor with DCS.exe's folder for the cursor images", () =>
{
    Require(!new VrProfile().SmoothCursor && JsonData.Deserialize<VrProfile>("{\"id\":\"legacy\"}").SmoothCursor == false);
    var off = ConfigurationWriters.Ofxr(new VrProfile { FrameGen = FrameGeneration.Nvidia });
    Require(off.Contains("\nsmooth_cursor=0") && off.Split('\n').Any(l => l.TrimEnd('\r') == "cursor_templates="), "off, no folder");
    var on = ConfigurationWriters.Ofxr(new VrProfile { FrameGen = FrameGeneration.Nvidia, SmoothCursor = true }, @"E:\DCS World\bin");
    Require(on.Contains("smooth_cursor=1") && on.Contains("cursor_follow_mouse=1") && on.Contains(@"cursor_templates=E:\DCS World\bin")
        && on.IndexOf("smooth_cursor=1", StringComparison.Ordinal) < on.IndexOf("[diagnostics]", StringComparison.Ordinal), "in the [ofxr] section");
    var round = JsonData.Deserialize<VrProfile>(JsonData.Serialize(new VrProfile { SmoothCursor = true }));
    Require(round.SmoothCursor, "kept in the profile");
    // Without DCS's cursor images next to DCS.exe the layer falls back; validation says so, as information only.
    var bin = Path.Combine(root, "smooth-cursor/bin"); Directory.CreateDirectory(bin); var exe = Path.Combine(bin, "DCS.exe"); File.WriteAllText(exe, "fixture");
    var inventory = new InventorySnapshot { DcsExecutable = exe };
    var issues = ProfileValidation.Validate(new VrProfile { FrameGen = FrameGeneration.Nvidia, SmoothCursor = true }, inventory);
    Require(issues.Single(i => i.Code == "smooth-cursor-images").Severity == IssueSeverity.Info);
    File.WriteAllText(Path.Combine(bin, "Visualizer.dll"), "fixture");
    Require(ProfileValidation.Validate(new VrProfile { FrameGen = FrameGeneration.Nvidia, SmoothCursor = true }, inventory).All(i => i.Code != "smooth-cursor-images"));
    Require(ProfileValidation.Validate(new VrProfile { FrameGen = FrameGeneration.Off, SmoothCursor = true }, new InventorySnapshot { DcsExecutable = Path.Combine(root, "smooth-cursor/none/DCS.exe") }).All(i => i.Code != "smooth-cursor-images"));
});
Test("The DCS launcher is refused only inside a job that forbids breakaway, before anything is written", () =>
{
    Require(new LaunchSafety.JobState(true, 0x2000).BlocksBreakaway && !new LaunchSafety.JobState(true, 0x800).BlocksBreakaway
        && !new LaunchSafety.JobState(true, 0x1000).BlocksBreakaway && !new LaunchSafety.JobState(false, 0).BlocksBreakaway);
    var previous = LaunchSafety.CurrentJob;
    var service = new ControlService(workspace, Path.Combine(root, "launcher-job/state"));
    try
    {
        LaunchSafety.CurrentJob = () => new(true, 0x2000);
        Require(LaunchSafety.LauncherRestartBlocked);
        try { service.SyncAndPrepareLaunch(new VrProfile { KeepDcsLauncher = true }, new()); throw new Exception("Not refused"); }
        catch (InvalidOperationException e) { Require(e.Message == LaunchSafety.LauncherBlockedMessage); }
        Require(!Directory.Exists(Path.Combine(root, "launcher-job/state/transactions")) || !Directory.EnumerateDirectories(Path.Combine(root, "launcher-job/state/transactions")).Any());
        // Without the launcher DCS goes straight into the game, which works inside any job: the launch goes on (and here
        // stops later for want of a profile, with another message).
        try { service.SyncAndPrepareLaunch(new VrProfile(), new()); } catch (Exception e) when (e is InvalidOperationException or InvalidDataException or IOException) { Require(e.Message != LaunchSafety.LauncherBlockedMessage); }
        LaunchSafety.CurrentJob = () => new(true, 0x800);
        Require(!LaunchSafety.LauncherRestartBlocked && !LaunchSafety.LauncherRestartUnknown);
        // Limits that cannot be read (QueryInformationJobObject failed): "unknown", a warning in Checks, never a block.
        LaunchSafety.CurrentJob = () => new(true, 0, Unknown: true);
        Require(!LaunchSafety.LauncherRestartBlocked && LaunchSafety.LauncherRestartUnknown && !new LaunchSafety.JobState(true, 0, true).BlocksBreakaway);
        var checks = Readiness.Check(new VrProfile { KeepDcsLauncher = true }, new(), service);
        Require(checks.Checks.Any(c => c.Id == "dcs-launcher" && c.State == CheckState.Warning && c.Detail == LaunchSafety.LauncherUnknownMessage), "Warned in Checks");
        try { service.SyncAndPrepareLaunch(new VrProfile { KeepDcsLauncher = true }, new()); } catch (Exception e) when (e is InvalidOperationException or InvalidDataException or IOException) { Require(e.Message != LaunchSafety.LauncherBlockedMessage, e.Message); }
    }
    finally { LaunchSafety.CurrentJob = previous; }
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
Test("A DCS that looks stuck is offered to be ended only after it stayed that way (GitHub #21)", () =>
{
    var tracker = new DcsStuckTracker(); var start = DateTimeOffset.UnixEpoch; var step = TimeSpan.FromSeconds(4);
    // The page reads every few seconds: the same state from one moment to another, and what the last reading says.
    DcsHealth? Steady(DcsHealth health, DateTimeOffset from, TimeSpan until)
    {
        for (var elapsed = TimeSpan.Zero; elapsed < until; elapsed += step) tracker.Update(health, from + elapsed);
        return tracker.Update(health, from + until);
    }
    Require(tracker.Update(DcsHealth.Healthy, start) is null && tracker.Update(DcsHealth.NotRunning, start) is null);
    // No window: DCS has none for a few seconds while it starts.
    // A minute: half of one, the patience up to 0.6.6, is what a DCS closing normally after a large mission can take.
    Require(DcsStuckTracker.NoWindowPatience == TimeSpan.FromSeconds(60) && DcsStuckTracker.NotRespondingPatience == TimeSpan.FromMinutes(4), "the two patiences");
    Require(Steady(DcsHealth.NoWindow, start, TimeSpan.FromSeconds(30)) is null && Steady(DcsHealth.NoWindow, start + TimeSpan.FromSeconds(30), TimeSpan.FromSeconds(29)) is null, "not yet: a slow normal exit is not offered");
    Require(tracker.Update(DcsHealth.NoWindow, start + DcsStuckTracker.NoWindowPatience) == DcsHealth.NoWindow, "offered after the patience");
    // A healthy reading starts again.
    var later = start + TimeSpan.FromMinutes(10);
    Require(tracker.Update(DcsHealth.Healthy, later) is null && tracker.Update(DcsHealth.NoWindow, later + TimeSpan.FromSeconds(5)) is null, "the count starts again");
    // Not responding: a mission load takes minutes, so the patience is longer.
    var load = later + TimeSpan.FromMinutes(1);
    Require(Steady(DcsHealth.NotResponding, load, TimeSpan.FromMinutes(3)) is null, "a long load is not stuck");
    Require(Steady(DcsHealth.NotResponding, load + TimeSpan.FromMinutes(3), TimeSpan.FromMinutes(1)) == DcsHealth.NotResponding && step < DcsStuckTracker.MaxGap);
    Require(tracker.Update(DcsHealth.NotRunning, load + TimeSpan.FromMinutes(9)) is null, "nothing to offer once DCS is gone");
    // The readings stop while the page is hidden or busy, and none is taken of a DCS that is gone: the state last seen is
    // not counted across the pause. A DCS seen without a window as it closed and the next one, seen without a window as
    // it starts, are not one stuck DCS.
    var closing = load + TimeSpan.FromMinutes(20);
    Require(tracker.Update(DcsHealth.NoWindow, closing) is null && tracker.Update(DcsHealth.NoWindow, closing + TimeSpan.FromMinutes(2)) is null, "a DCS that starts is not offered at once");
    var loading = closing + TimeSpan.FromMinutes(10);
    Require(tracker.Update(DcsHealth.NotResponding, loading) is null && tracker.Update(DcsHealth.NotResponding, loading + TimeSpan.FromMinutes(30)) is null, "nor one seen loading before and after a pause");
    // Offered while it looked stuck, confirmed after it came back: a DCS that answers again is not ended.
    var health = DcsProcess.HealthProvider;
    try { DcsProcess.HealthProvider = () => DcsHealth.Healthy; Require(DcsProcess.EndStuck() is null, "a healthy DCS is left running"); }
    finally { DcsProcess.HealthProvider = health; }
    // A DCS that crashed keeps its crash window open and answers Windows: told from the window, offered after two readings.
    Require(DcsProcess.Classify("#32770", "DCS Crash", true) == DcsHealth.Crashed && DcsProcess.Classify("#32770", "DCS failure", true) == DcsHealth.Crashed, "the two crash windows of DCS");
    Require(DcsProcess.Classify("DCS", "Digital Combat Simulator", true) == DcsHealth.Healthy && DcsProcess.Classify("DCS", "Digital Combat Simulator", false) == DcsHealth.NotResponding, "the game window as before");
    Require(DcsProcess.Classify("#32770", "Digital Combat Simulator", true) == DcsHealth.Healthy && DcsProcess.Classify("DCS", "DCS Crash", true) == DcsHealth.Healthy && DcsProcess.Classify(null, null, true) == DcsHealth.Healthy, "another dialog is not called a crash");
    var crash = start + TimeSpan.FromHours(3);
    Require(tracker.Update(DcsHealth.Crashed, crash) is null && tracker.Update(DcsHealth.Crashed, crash + DcsStuckTracker.CrashedPatience) == DcsHealth.Crashed, "a crash window is offered at the second reading");
    Require(DcsStuckTracker.CrashedPatience <= DcsStuckWatch.Interval && tracker.Update(DcsHealth.NotRunning, crash + TimeSpan.FromSeconds(12)) is null, "and gone once the window is closed");
});
Test("End DCS: a DCS Windows refuses to end (administrator rights, GitHub #21) is named, and ended through the elevated CLI", () =>
{
    var (health, ender, provider) = (DcsProcess.HealthProvider, DcsProcess.Ender, DcsProcess.Provider);
    try
    {
        // The app's own try: access denied is counted as such, not as "ended 0".
        DcsProcess.HealthProvider = () => DcsHealth.NoWindow; DcsProcess.Ender = () => new(0, 1, 0);
        var denied = DcsProcess.EndStuck();
        Require(denied is { Ended: 0, Denied: 1, Lingering: 0 }, "the refusal is reported");
        Require(DcsProcess.EndFailure(denied!, stillRunning: true)!.Contains("administrator rights", StringComparison.Ordinal), "without the CLI: told plainly why");
        Require(DcsProcess.EndFailure(denied!, true, declined: true)!.Contains("prompt was declined", StringComparison.Ordinal), "the Windows prompt declined");
        Require(DcsProcess.EndFailure(denied!, true, DcsProcess.NotEndedCode)!.Contains("even with administrator rights", StringComparison.Ordinal), "refused even elevated");
        Require(DcsProcess.EndFailure(denied!, false, DcsProcess.EndedCode) is null, "ended by the elevated CLI: nothing to tell");
        Require(DcsProcess.EndFailure(denied!, true, DcsProcess.HealthyCode)!.Contains("responding again", StringComparison.Ordinal), "a DCS healthy as seen elevated is not ended");
        Require(DcsProcess.EndFailure(new(0, 0, 1), true)!.Contains("still closing", StringComparison.Ordinal), "ended but not gone yet");
        Require(DcsProcess.EndFailure(new(1, 0, 0), false) is null, "ended");
        // The elevated command: one Windows prompt, hidden, only "end-dcs" (it checks again that DCS still looks stuck).
        var cli = Make("end-dcs-cli/DcsVr.Cli.exe", "cli");
        var start = DcsProcess.ElevatedEndStart(Path.GetDirectoryName(cli));
        Require(start is { Verb: "runas", UseShellExecute: true } && start.ArgumentList.SequenceEqual([DcsProcess.EndCommand]), "elevated end-dcs");
        Require(DcsProcess.ElevatedEndStart(Path.Combine(root, "no-cli")) is null, "no CLI, no elevated try");
        // Only this Windows session's DCS is read and ended (elevated, another signed-in user's could be ended too).
        using (var self = Process.GetCurrentProcess()) Require(DcsProcess.InThisSession(self.SessionId) && !DcsProcess.InThisSession(self.SessionId + 1), "another session's DCS is never ended");
        var output = new StringWriter();
        DcsProcess.HealthProvider = () => DcsHealth.Healthy;
        Require(DcsProcess.EndFromCommand(output) == DcsProcess.HealthyCode, "the command leaves a healthy DCS running");
        DcsProcess.HealthProvider = () => DcsHealth.NotResponding; DcsProcess.Ender = () => new(1, 0, 0); DcsProcess.Provider = () => [];
        Require(DcsProcess.EndFromCommand(output) == DcsProcess.EndedCode, "the command ends a stuck DCS");
        DcsProcess.Ender = () => new(0, 1, 0); DcsProcess.Provider = () => [new(4242, null)];
        Require(DcsProcess.EndFromCommand(output) == DcsProcess.NotEndedCode, "and says when it could not");
        // Another signed-in user's DCS is not this pilot's to end: it does not make the command report a failure.
        using (var self = Process.GetCurrentProcess())
        {
            DcsProcess.Ender = () => new(1, 0, 0); DcsProcess.Provider = () => [new(4243, null, self.SessionId + 1)];
            Require(DcsProcess.EndFromCommand(output) == DcsProcess.EndedCode && DcsProcess.AnyRunning() && !DcsProcess.AnyRunningHere(), "another session's DCS is not counted");
            DcsProcess.Provider = () => [new(4243, null, self.SessionId + 1), new(4244, null, self.SessionId)];
            Require(DcsProcess.EndFromCommand(output) == DcsProcess.NotEndedCode, "this session's DCS still running is");
        }
    }
    finally { DcsProcess.HealthProvider = health; DcsProcess.Ender = ender; DcsProcess.Provider = provider; }
});
Test("A stuck DCS is counted on the app's own clock, not by how often the page asks (GitHub #21)", () =>
{
    var running = DcsProcess.Provider; var health = DcsProcess.HealthProvider;
    try
    {
        DcsProcess.Provider = () => [new(4242, null)]; DcsProcess.HealthProvider = () => DcsHealth.NoWindow;
        var now = DateTimeOffset.UnixEpoch;
        // What the page alone gives: it asks, the window is minimised for minutes, it asks again. Every look starts the
        // count again, so a pilot who looks now and then is never told.
        var page = new DcsStuckTracker();
        for (var look = 0; look < 5; look++) Require(page.Update(DcsHealth.NoWindow, now + TimeSpan.FromMinutes(3 * look)) is null, "the page's looks alone never add up");
        // The watch reads in between, with nobody asking.
        using var watch = new DcsStuckWatch(Timeout.InfiniteTimeSpan, () => now);
        Require(watch.Read() is null && watch.Last is null, "not at the first reading");
        for (var elapsed = TimeSpan.Zero; elapsed < DcsStuckTracker.NoWindowPatience; elapsed += DcsStuckWatch.Interval) { now += DcsStuckWatch.Interval; watch.Read(); }
        Require(watch.Last == DcsHealth.NoWindow, "counted while the page was away");
        // The window comes back minutes later (the watch kept reading): the page's first question is answered at once.
        for (var away = 0; away < 30; away++) { now += DcsStuckWatch.Interval; watch.Read(); }
        now += TimeSpan.FromSeconds(1); Require(watch.Read(true) == DcsHealth.NoWindow && watch.Last == DcsHealth.NoWindow, "told at the first look");
        // A reading may wait 5 seconds for a DCS that does not answer: the readings still are one stretch.
        Require(DcsStuckWatch.Interval + TimeSpan.FromSeconds(5) < DcsStuckTracker.MaxGap);
        // Healthy, or gone, clears it at the next reading; a DCS known to be gone is not asked.
        DcsProcess.HealthProvider = () => DcsHealth.Healthy; now += TimeSpan.FromSeconds(4);
        Require(watch.Read(true) is null && watch.Last is null, "a DCS that answers again clears it");
        DcsProcess.HealthProvider = () => throw new InvalidOperationException("not asked");
        Require(watch.Read(false) is null, "no DCS, nothing read");
        DcsProcess.Provider = () => []; Require(watch.Read() is null && watch.Last is null, "the watch finds no DCS itself");
        // The timer: readings come without anyone calling, and a failed one does not stop the next.
        var reads = 0; DcsProcess.Provider = () => [new(4242, null)];
        DcsProcess.HealthProvider = () => Interlocked.Increment(ref reads) == 1 ? throw new InvalidOperationException("one bad reading") : DcsHealth.NoWindow;
        using var timed = new DcsStuckWatch(TimeSpan.FromMilliseconds(20));
        Require(SpinWait.SpinUntil(() => Volatile.Read(ref reads) >= 4, TimeSpan.FromSeconds(10)), "the watch reads on its own timer");
    }
    finally { DcsProcess.Provider = running; DcsProcess.HealthProvider = health; }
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
        var release = Task.Run(() => { Thread.Sleep(150); held.Dispose(); });
        Require(store.Load(notes.Add) is not null && notes.Count == 2, "a file held for a moment is read once it is free"); release.Wait();
    }
});
Test("A file that could not be changed is named once in the refusal", () =>
{
    var path = Path.Combine(root, "problem-text", "dxgi.dll"); Directory.CreateDirectory(Path.GetDirectoryName(path)!); File.WriteAllText(path, "held");
    // Windows names the path in its own message: no second copy in front.
    using (new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.None))
    {
        try { File.Delete(path); throw new Exception("No failure"); }
        catch (IOException e) { var text = FileProblem.Describe(path, e); Require(text == e.Message && text.Split(Path.GetFullPath(path)).Length == 2, text); }
    }
    Require(FileProblem.Describe(path, new InvalidDataException("Backup integrity failed: restore stopped.")) == path + ": Backup integrity failed: restore stopped.", "a message without the path gets it in front");
});
Test("Last flight: dcs.log session, Pimax frames, OFXR modes and frame time, DLSS 5, CPU Boost and the engine prefetch fix", () =>
{
    var start = new DateTimeOffset(2026, 10, 5, 17, 37, 28, TimeSpan.Zero);
    var invariant = System.Globalization.CultureInfo.InvariantCulture;
    string L(DateTimeOffset t, string format) => t.ToLocalTime().ToString(format, invariant);
    var session = LastFlight.ParseDcsSession("=== Log opened UTC 2026-10-05 17:37:28\n2026-10-05 17:37:30.358 INFO    APP (Main): Command line: \"DCS.exe\"\n",
        "2026-10-05 17:43:12.879 INFO    DX11BACKEND (31660): total_size: 0\n2026-10-05 17:43:12.892 INFO    VISUALIZER (31660): render thread has stopped\n=== Log closed.\n", start.AddHours(1));
    Require(session is { Closed: true } s1 && s1.Start == start && s1.End == new DateTimeOffset(2026, 10, 5, 17, 43, 12, 892, TimeSpan.Zero));
    Require(LastFlight.ParseDcsSession("no header", "", start) is null);
    var crashed = LastFlight.ParseDcsSession("=== Log opened UTC 2026-10-05 17:37:28\n", "2026-10-05 17:40:00.000 INFO x\n", start.AddHours(1));
    Require(crashed is { Closed: false } c1 && c1.End == start.AddSeconds(152));
    // R148 (DCS 2.9.31, as 2.9.30): a clean exit no longer writes "=== Log closed."; its last line is the render thread
    // stopping (trimmed from the flight's dcs.log). Lines after it are something else (still running, or a crash).
    const string r148Head = "=== Log opened UTC 2026-10-28 17:44:41\n2026-10-28 17:44:41.459 WARNING EDCORE (Main): hypervisor is active\n";
    const string r148Tail = "2026-10-28 17:55:36.269 WARNING SCENE (25812): Scene was removed with 405 alive lights\n2026-10-28 17:55:37.472 INFO    DX11BACKEND (25812): DX11Renderer::shutdown()\n"
        + "2026-10-28 17:55:38.942 INFO    DX11BACKEND (25812): total_size: 0\n2026-10-28 17:55:38.957 INFO    VISUALIZER (25812): render thread has stopped\n";
    Require(LastFlight.ParseDcsSession(r148Head, r148Tail, start.AddDays(30)) is { Closed: true } r148 && r148.End == new DateTimeOffset(2026, 10, 28, 17, 55, 38, 957, TimeSpan.Zero), "R148 clean exit");
    Require(LastFlight.ParseDcsSession(r148Head, r148Tail.Replace("\n", "\r\n"), start.AddDays(30)) is { Closed: true }, "CRLF");
    Require(LastFlight.ParseDcsSession(r148Head, r148Tail + "2026-10-28 17:55:39.100 ERROR   EDCORE (Main): something after the render thread\n", start.AddDays(30)) is { Closed: false }, "not the last line");
    // OFXR's close record (patch 0065), trimmed from R148's flight log: the first instance (a probe) closes and a reopen
    // marker follows; the log is closed only when a close record is the last logger record.
    string[] ofxrHead = ["seq=1 ms=0.758 tid=37692 phase=I op=logger result=401 dur_us=0 a=256 b=0 c=34896", "seq=9 ms=6.566 tid=37692 phase=I op=logger result=0 dur_us=0 a=0 b=0 c=0",
        "seq=10 ms=7.798 tid=37692 phase=I op=logger result=0 dur_us=0 a=2 b=34896 c=5", "seq=561071 ms=314356.829 tid=25812 phase=I op=latency_status result=12 dur_us=0 a=13624 b=45 c=0"];
    Require(!LastFlight.OfxrClosed(ofxrHead) && !LastFlight.OfxrClosed(null) && !LastFlight.OfxrClosed([]), "reopened, still running");
    Require(LastFlight.OfxrClosed([.. ofxrHead, "seq=1426297 ms=633504.271 tid=25812 phase=I op=logger result=0 dur_us=0 a=0 b=0 c=0\r"]), "closed at exit");
    Require(LastFlight.OfxrClosed([.. ofxrHead, "seq=1426297 ms=633504.271 tid=25812 phase=I op=logger result=0 dur_us=0 a=0 b=0 c=0", "seq=1426298 ms=633504.3 tid=1 phase=I op=latency_status result=12 dur_us=0 a=1 b=0 c=0"]), "lines after the close record");
    Require(!LastFlight.OfxrClosed([.. ofxrHead, "seq=1426297 ms=633504.271 tid=25812 phase=I op=logger result=0 dur_us=0 a=0 b=0 c=4"]), "a count record is not the close record");
    // Pimax: the DCS process's lines inside the session; loading seconds (under 1 FPS) and other processes are skipped.
    string P(DateTimeOffset t, int pid, double a, double c, int missed, int discard) =>
        $"[{L(t, "yy-MM-dd HH:mm:ss.fff")}][26424][info][PSRV] {pid} Warning rendering fps:(a:{a.ToString(invariant)},c:{c.ToString(invariant)}) Missed:(a:{missed},c:0,bl:0) Stale:(a:0) Discard:(a:{discard}) GPU: 65% CPU: 97%";
    var pimax = new[] { P(start.AddSeconds(-30), 0, 90, 90, 0, 0), P(start.AddSeconds(10), 24208, .04437, 88.99, 87, 0), P(start.AddSeconds(60), 24208, 90.013079, 89.995608, 28, 28),
        P(start.AddSeconds(61), 24208, 75.637003, 89.999387, 28, 13), P(start.AddSeconds(62), 999, 30, 90, 60, 0), "[26-10-05 19:57:29.656][32656][info][PSRV] hmd: 493.147220 FPS" };
    var frames = LastFlight.ParsePimax(pimax, start, start.AddMinutes(5), 24208)!;
    Require(frames.Seconds == 2 && Math.Abs(frames.AverageFps - 82.825041) < 1e-4 && frames.Missed == 56 && frames.Discarded == 41 && frames.AtRefreshShare == .5);
    Require(LastFlight.ParsePimax(pimax, start, start.AddMinutes(5), null)!.Seconds == 3, "any non-zero process without a PID");
    // OFXR: once-a-second latency_status (multiplier + 10 adaptive, a = p90 frame cost in µs) and adaptive switches.
    var ofxr = LastFlight.ParseOfxr([
        "seq=14 ms=51876.732 tid=31660 phase=I op=adaptive_switch result=5 dur_us=0 a=0 b=2 c=0",
        "seq=84 ms=100545.118 tid=31660 phase=I op=latency_status result=12 dur_us=0 a=0 b=0 c=0",
        "seq=2321 ms=119052.254 tid=31660 phase=I op=adaptive_switch result=2 dur_us=0 a=2 b=3 c=24581",
        "seq=230013 ms=306904.592 tid=31660 phase=I op=latency_status result=13 dur_us=0 a=27409 b=31 c=44444",
        "seq=232125 ms=307905.616 tid=31660 phase=I op=latency_status result=13 dur_us=0 a=28206 b=30 c=44444",
        "seq=232126 ms=308905.616 tid=31660 phase=I op=latency_status result=12 dur_us=0 a=20000 b=30 c=44444",
        "seq=9345 ms=123974.375 tid=31660 phase=I op=adaptive_switch result=1 dur_us=0 a=3 b=2 c=6752",
        "seq=429 ms=112503.069 tid=26532 phase=I op=submission_timing result=1 dur_us=0 a=196610 b=131072 c=19036828363629029"])!;
    Require(ofxr.Share is { Seconds2x: 2, Seconds3x: 2, Switches: 2, Adaptive: true, Cadence: false } && ofxr.Times is { P50Ms: 27.4, P90Ms: 28.2, Seconds: 3 });
    Require(LastFlight.ParseOfxr(["seq=1 ms=0.000 tid=27164 phase=I op=logger result=401 dur_us=0 a=128 b=0 c=24208"]) is null);
    // Adaptive cadence: 11 is 1X (full rate, generation paused); 8 enters 1X and 9-12 leave it; 13 turns cadence on.
    var cadence = LastFlight.ParseOfxr(["seq=1 ms=0 tid=1 phase=I op=adaptive_switch result=13 dur_us=0 a=0 b=2 c=0",
        "seq=2 ms=1000 tid=1 phase=I op=latency_status result=12 dur_us=0 a=20000 b=0 c=0", "seq=3 ms=1500 tid=1 phase=I op=adaptive_switch result=8 dur_us=0 a=2 b=1 c=7000",
        "seq=4 ms=2000 tid=1 phase=I op=latency_status result=11 dur_us=0 a=8000 b=0 c=0", "seq=5 ms=3000 tid=1 phase=I op=latency_status result=11 dur_us=0 a=8100 b=0 c=0",
        "seq=6 ms=3500 tid=1 phase=I op=adaptive_switch result=11 dur_us=0 a=1 b=2 c=0"])!;
    Require(cadence.Share is { Seconds1x: 2, Seconds2x: 1, Seconds3x: 0, Switches: 2, Adaptive: true, Cadence: true }, "1X seconds and switches in and out of it");
    // 14 and 15 (told-time offset moves, blocked moves) and anything newer are not frame-generation switches.
    var moves = LastFlight.ParseOfxr(["seq=1 ms=0 tid=1 phase=I op=latency_status result=12 dur_us=0 a=20000 b=0 c=0",
        "seq=2 ms=100 tid=1 phase=I op=adaptive_switch result=14 dur_us=0 a=2 b=3 c=0", "seq=3 ms=200 tid=1 phase=I op=adaptive_switch result=15 dur_us=0 a=3 b=2 c=0",
        "seq=4 ms=300 tid=1 phase=I op=adaptive_switch result=16 dur_us=0 a=2 b=1 c=0", "seq=5 ms=400 tid=1 phase=I op=adaptive_switch result=2 dur_us=0 a=2 b=3 c=0"])!;
    Require(moves.Share is { Switches: 1, Seconds1x: 0, Cadence: true }, "Offset and blocked moves are not counted as switches; they show cadence ran");
    Require(LastFlight.ParseOfxr(["seq=1 ms=0 tid=1 phase=I op=adaptive_switch result=13 dur_us=0 a=0 b=2 c=0", "seq=2 ms=1000 tid=1 phase=I op=latency_status result=12 dur_us=0 a=20000 b=0 c=0"])!.Share is { Seconds1x: 0, Cadence: true }, "Cadence on without 1X time");
    // Issue #17: why Only when needed kept generating. adaptive_throughput 6 carries the GPU time per frame at 1X (b's
    // high 32 bits, us) for each second; the seconds at 2 or 3 give the median, a second at 1X and other results do not count.
    var held = LastFlight.ParseOfxr(["seq=1 ms=0 tid=1 phase=I op=adaptive_switch result=13 dur_us=0 a=0 b=2 c=0",
        "seq=2 ms=1000 tid=1 phase=I op=latency_status result=12 dur_us=0 a=12000 b=0 c=0", "seq=3 ms=1000 tid=1 phase=I op=adaptive_throughput result=6 dur_us=0 a=2949120 b=44667659890400 c=0",
        "seq=4 ms=2000 tid=1 phase=I op=latency_status result=12 dur_us=0 a=12100 b=0 c=0", "seq=5 ms=2000 tid=1 phase=I op=adaptive_throughput result=6 dur_us=0 a=2949120 b=45526653349700 c=0",
        "seq=6 ms=2500 tid=1 phase=I op=adaptive_throughput result=6 dur_us=0 a=90 b=8589934595000 c=0", "seq=7 ms=2600 tid=1 phase=I op=adaptive_throughput result=4 dur_us=0 a=2 b=3 c=0"])!;
    Require(held.Share is { Seconds2x: 2, Seconds1x: 0, Switches: 0, Cadence: true, GpuAt1xMs: 10.4 }, "GPU time at 1X while frames were generated");
    Require(FramegenShare.PassThroughLimitMs(90) == 8.9 && FramegenShare.PassThroughLimitMs(72) == 11.1 && FramegenShare.PassThroughLimitMs(0) == 0 && held.Share!.GpuAt1xMs > FramegenShare.PassThroughLimitMs(90), "1X needs CPU and GPU under 80% of a refresh period");
    Require(LastFlight.ParseOfxr(["seq=1 ms=1000 tid=1 phase=I op=latency_status result=2 dur_us=0 a=20000 b=0 c=0"])!.Share is { GpuAt1xMs: null, Cadence: false }, "No estimate without cadence");
    // Cheeky: the runtime came up, the hotkey toggled it twice; a failure is reported as such.
    var nr = LastFlight.ParseCheeky(["19:41:40.836 [T31660] DLSS-NR runtime search path=E:\\DCS\\bin\\CheekyFoveatedDLSS\\nvngx_dlssnr.dll error=0", "19:41:40.836 [T31660] DLSS-NR 310.8 feature-18 runtime initialized"],
        ["19:42:56.971 DLSS-NR hotkey toggled enabled=no", "19:43:00.551 DLSS-NR hotkey toggled enabled=yes"]);
    Require(nr is { State: "ran", Version: "310.8", Toggles: 2, OnAtExit: true, Error: null });
    Require(LastFlight.ParseCheeky(["19:41:40.836 [T31660] DLSS-NR feature creation failed error=-1160773628"], []) is { State: "failed", Error: { } e1 } && e1.StartsWith("DLSS-NR"));
    Require(LastFlight.ParseCheeky(["19:41:41.217 [T31660] DLSS-NR history view=1 calls=1 compensationFailures=0"], []).State == "not-started");
    // Both Cheeky logs are appended to by every session with the time of day only (as in DCS's bin\CheekyFoveatedDLSS):
    // only the lines after the last startup marker belong to the last flight.
    var sessions = LastFlight.ParseCheeky([
        "18:02:11.100 [T1200] Cheeky 0.5.3 Standalone initializing; runtime remains resident until game exit",
        "18:02:40.836 [T1200] DLSS-NR 310.8 feature-18 runtime initialized",
        "19:37:24.334 [T26404] Cheeky 0.5.4 Standalone initializing; runtime remains resident until game exit",
        "19:41:40.836 [T31660] DLSS-NR feature creation failed error=-1160773628"],
        ["18:02:11.000 Initializing standalone host", "18:05:00.000 DLSS-NR hotkey toggled enabled=no", "18:06:00.000 DLSS-NR hotkey toggled enabled=yes", "18:07:00.000 DLSS-NR hotkey toggled enabled=no",
         "19:37:24.332 Initializing standalone host", "19:37:25.729 Host ready; waiting for game graphics. F8 opens settings."]);
    Require(sessions is { State: "failed", Version: null, Toggles: 0, OnAtExit: null }, "The earlier session's runtime start and toggles are not this flight's");
    var earlier = LastFlight.ParseCheeky(["18:02:11.100 [T1200] Cheeky 0.5.3 Standalone initializing; runtime remains resident until game exit", "18:02:12.000 [T1200] DLSS-NR feature creation failed error=-1",
        "19:37:24.334 [T26404] Cheeky 0.5.3 Standalone initializing; runtime remains resident until game exit", "19:41:40.836 [T31660] DLSS-NR 310.8 feature-18 runtime initialized"],
        ["18:02:11.000 Initializing standalone host", "18:05:00.000 DLSS-NR hotkey toggled enabled=no", "19:37:24.332 Initializing OptiScaler host", "19:42:56.971 DLSS-NR hotkey toggled enabled=yes"]);
    Require(earlier is { State: "ran", Version: "310.8", Toggles: 1, OnAtExit: true, Error: null }, "An earlier session's failure is not this flight's");
    // Malformed or out-of-range numbers in any log are skipped, never thrown.
    Require(LastFlight.ParsePimax([P(start.AddSeconds(60), 24208, 90, 90, 0, 0).Replace("Missed:(a:0", "Missed:(a:99999999999999999999"), P(start.AddSeconds(61), 24208, 90, 90, 1, 0).Replace("a:90,", "a:9.0.0,")], start, start.AddMinutes(5), null) is null);
    Require(LastFlight.ParseOfxr(["seq=1 ms=0 tid=1 phase=I op=latency_status result=99999999999999999999 dur_us=0 a=1 b=0 c=0", "seq=2 ms=0 tid=1 phase=I op=latency_status result=12 dur_us=0 a=99999999999999999999999 b=0 c=0"]) is null);
    Require(LastFlight.ParseBoostStatus("{\"updatedAt\":\"2026-10-05T17:43:18+00:00\",\"dcsPid\":1.5,\"restored\":1e30,\"state\":\"restored\"}") is { DcsPid: null, Result.Restored: 0 });
    // CPU Boost status.json (an older one still naming the prefetch fix) and the engine prefetch fix's 10 s reports.
    var boost = LastFlight.ParseBoostStatus("{\"schemaVersion\":1,\"state\":\"restored\",\"updatedAt\":\"2026-10-05T17:43:18.0943102+00:00\",\"dcsPid\":24208,\"changed\":[\"DCS (PID 24208): priority AboveNormal\",\"DCS (PID 24208): affinity all CPUs 0xFFFF\",\"PimaxClient (PID 31476): Normal, affinity 0xFC03\",\"steamwebhelper (PID 32368): BelowNormal, affinity 0xC000\"],\"closed\":[],\"restored\":2,\"errors\":[\"Tobii.Service (PID 4616): Access is denied. (it may need the administrator rights option)\"],\"prefetch\":\"skip (loaded by DCS, see bin\\\\DcsVrPrefetchFix.log)\"}")!;
    Require(boost.DcsPid == 24208 && boost.Result is { State: "restored", Moved: 2, Restored: 2, Errors.Count: 1 });
    Require(LastFlight.ParseBoostStatus("{broken") is null && LastFlight.ParseBoostStatus("{\"state\":\"running\"}") is null);
    string F(DateTimeOffset t, string rest) => L(t, "yyyy-MM-dd HH:mm:ss") + " " + rest;
    var prefetch = LastFlight.ParsePrefetch([F(start.AddSeconds(-4), "prefetch fix started mode=skip window_ms=5000"), F(start.AddSeconds(6), "calls/s=0 skipped=0.0% pointers=1 imports=18 lookups=0 faults=0"),
        F(start.AddSeconds(256), "calls/s=22239 skipped=84.2% pointers=1 imports=40 lookups=0 faults=0"), F(start.AddSeconds(266), "calls/s=108385 skipped=98.3% pointers=1 imports=41 lookups=0 faults=0"),
        F(start.AddDays(-1), "calls/s=99999 skipped=0.0% pointers=1 imports=41 lookups=0 faults=0")], start, start.AddMinutes(6))!;
    Require(prefetch.Reports == 3 && prefetch.PeakCallsPerSecond == 108385 && prefetch.AverageCallsPerSecond == 65312 && prefetch.SkippedPercent == 95.9);
    // The engine module's 10 s reports: a frame rate held by the headset runtime (Virtual Desktop at 72 Hz / 2). Only
    // the last DCS start counts; the rate comes from the report or the governor line; malformed lines are skipped.
    var cap = LastFlight.ParseFrameCap(["08:00:00.000 DcsQvCull loader started from x", "08:00:10.000 perf: fps=80.0 ft p50/p95=12.0/13.0 ms render-thread busy=99% gpu util=60% (dcs 55%) verdict=CPU (0 s GPU, 10 CPU, 0 capped, 0 mixed of 10) engine=on",
        "08:07:14.884 DcsQvCull loader started from DcsQvCull.dll",
        "08:12:49.741 perf: fps=45.9 ft p50/p95=15.4/24.4 ms render-thread busy=78% gpu util=67% (dcs 62%) verdict=mixed (1 s GPU, 0 CPU, 1 capped, 4 mixed of 10) engine=on governor=0 views=4 pairs=2",
        "08:13:00.302 perf: fps=41.7 ft p50/p95=22.5/32.1 ms render-thread busy=62% gpu util=80% (dcs 72%) verdict=capped (1 s GPU, 0 CPU, 5 capped, 4 mixed of 10) engine=on governor=0 views=4 pairs=2",
        "08:13:01.357 governor: capped at 36.0 fps (72 Hz / 2): governor holding stage 0",
        "08:13:10.807 perf: fps=35.4 ft p50/p95=27.9/28.5 ms render-thread busy=53% gpu util=70% (dcs 63%) verdict=capped 36.0 fps = 72/2 (0 s GPU, 0 CPU, 10 capped, 0 mixed of 10) engine=on governor=0 views=4 pairs=2",
        "08:13:15.000 perf: fps=60.0 ft p50/p95=16.0/17.0 ms render-thread busy=99% gpu util=60% (dcs 55%) verdict=CPU (0 s GPU, 10 CPU, 0 capped, 0 mixed of 10) engine=on",
        "08:13:20.000 perf: fps=x verdict=", "garbage"])!;
    Require(cap is { Fps: 36, RefreshHz: 72, CappedReports: 2, Reports: 4, Divider: 2 }, "capped share and rate; CPU and GPU reports count");
    Require(LastFlight.ParseFrameCap(["08:13:01.357 governor: capped at 36,0 fps (72 Hz / 2): holding", "08:13:10.807 perf: fps=35,4 ft p50/p95=27,9/28,5 ms verdict=capped 36,0 fps = 72/2 (0 s GPU)"]) is { Fps: 36, RefreshHz: 72, Divider: 2, CappedReports: 1 }, "comma decimals of older payloads");
    Require(LastFlight.ParseFrameCap(["08:13:01.357 governor: capped at 1e999 fps (72 Hz / 2)", "08:13:10.807 perf: fps=35.4 ft p50/p95=27.9/28.5 ms verdict=capped (0 s GPU)"]) is { Fps: null, CappedReports: 1, Reports: 1 }, "no named rate");
    Require(LastFlight.ParseFrameCap(["garbage", "08:00:00.000 DcsQvCull loader started from x"]) is null, "no reports");
    // The engine optimizations row: the features line (perf_mon.h FeatureText), the in-flight key (engine.inc ToggleEngine,
    // config_load.inc), the shader warm-up (perf_mon.h WarmTick) and the GPU line (LogGpuEnv). Lines of a real flight (s11).
    string Features(int on, string states) => $"features: {on} of 18 configured on; AllocSlabs=on BigPages=on FrameHeap=on TriCounter=on TaskClock=on TimerCache=on TexDedupe=on CbSkip=on CostWeights=on PartitionBoost=on ShadowInst=on ShadowBatch=on PlanAsync=on ShadowTexSkip=on {states} SplitFilter=on Prefetch=on";
    string[] engineFlight = ["09:08:30.100 DcsQvCull loader started from C:\\x\\DcsQvCull.dll",
        "09:08:32.220 features: 10 of 18 configured on; AllocSlabs=idle(waiting) BigPages=idle(waiting) FrameHeap=on TriCounter=on TaskClock=on TimerCache=on TexDedupe=on CbSkip=on CostWeights=on PartitionBoost=idle(waiting) ShadowInst=on ShadowBatch=idle(waiting) PlanAsync=idle(waiting) ShadowTexSkip=on ShadowRec=idle(starting) GBufferRec=idle(starting) SplitFilter=idle(waiting) Prefetch=on",
        "09:08:42.087 env: GPU NVIDIA GeForce RTX 5090 (DCS's device, vendor 0x10de), driver 32.0.16.2114, dedicated 32187 MB, VRAM budget 31419 MB, DCS uses 9972 MB; DriverCommandLists=1; feature level b100; GPU busy from D3DKMT",
        "09:08:51.000 warmup: shader variants compiling (31 keys queued, 4 in progress); shadow instancing, batching, the texture skip and the recorders are only partly active until done",
        "09:09:09.110 warmup: done after 18 s (cache: 0 hits, 9 compiled in this batch; 200 hits, 9 compiled since start)",
        "09:09:12.000 " + Features(18, "ShadowRec=on GBufferRec=on"), "09:10:12.000 " + Features(18, "ShadowRec=on GBufferRec=on")];
    Require(LastFlight.ParseEngine(engineFlight) is { On: 18, Configured: 18, TurnedOff.Count: 0, NotStarted.Count: 0, RecordersUnavailable: false, OffSeconds: 0, Toggles: 0, OffAtExit: false, WarmupSeconds: 18, WarmupUnfinished: false, Seconds: 100 }, "all on after an 18 s warm-up");
    // Two turned themselves off for safety (latched) after running; one never left idle; a second warm-up still running at exit.
    var latchedFlight = LastFlight.ParseEngine([.. engineFlight, "09:11:00.000 warmup: shader variants compiling (5 keys queued, 1 in progress); …",
        "09:12:12.000 shadow recorder: off for this session", "09:12:22.000 " + Features(16, "ShadowRec=latched GBufferRec=latched")])!;
    Require(latchedFlight is { On: 16, Configured: 18, WarmupSeconds: 18, WarmupUnfinished: true } && latchedFlight.TurnedOff.SequenceEqual(["multi-threaded shadows", "multi-threaded G-buffer"]) && latchedFlight.NotStarted.Count == 0, "turned off for safety");
    var waiting = LastFlight.ParseEngine(["10:00:00.000 " + Features(17, "ShadowRec=on GBufferRec=on").Replace("PartitionBoost=on", "PartitionBoost=idle(waiting)").Replace("BigPages=on", "BigPages=off(ini)").Replace(" of 18 ", " of 17 ")])!;
    Require(waiting is { On: 16, Configured: 17 } && waiting.NotStarted.SequenceEqual(["culling partition boost"]), "not started, and one off in the settings");
    // The in-flight key: 4 min off, back on, then off again until the log ends; "stay OFF" (an ini reload) changes nothing.
    var killed = LastFlight.ParseEngine([.. engineFlight, "09:11:00.000 hotkey: engine optimizations OFF", "09:11:00.020 hotkey: switch took 0.4 ms on the worker; 112 code-site writes, other threads held 0.10 ms in total (0.05 ms max, 3 threads, PatchMode 2)",
        "09:11:10.000 " + Features(0, "ShadowRec=off(killswitch) GBufferRec=off(killswitch)").Replace("=on", "=off(killswitch)"), "09:13:00.000 hotkey: engine optimizations stay OFF (the ini reload changed no engine key)",
        "09:15:00.000 hotkey: engine optimizations back ON (ini engine key changed: Model.ShadowInstancing)", "09:20:00.000 hotkey: engine optimizations OFF", "09:22:00.000 " + Features(0, "ShadowRec=off(killswitch) GBufferRec=off(killswitch)").Replace("=on", "=off(killswitch)")])!;
    Require(killed is { On: 18, OffSeconds: 360, OffAtExit: true, Toggles: 2, Seconds: 808 }, "off with the in-flight key");
    // Started off (no hotkey line read), turned on: off from the first features line that says so. Across midnight.
    Require(LastFlight.ParseEngine(["23:59:00.000 " + Features(0, "ShadowRec=off(killswitch) GBufferRec=off(killswitch)").Replace("=on", "=off(killswitch)"), "00:01:00.000 hotkey: engine optimizations ON",
        "00:02:00.000 " + Features(18, "ShadowRec=on GBufferRec=on")]) is { On: 18, OffSeconds: 120, OffAtExit: false, Toggles: 0, Seconds: 180 }, "off from the start, across midnight");
    // No driver command lists (an AMD GPU): the recorders are said once, never as turned off or not started.
    var amd = LastFlight.ParseEngine(["08:00:00.000 env: GPU AMD Radeon RX 7900 XTX (DCS's device, vendor 0x1002), driver 32.0.12011.1036, dedicated 24560 MB, VRAM budget 24000 MB, DCS uses 9000 MB; DriverCommandLists=0 (the recorders do not run); feature level b100; GPU busy from D3DKMT",
        "08:01:00.000 " + Features(16, "ShadowRec=latched GBufferRec=idle(starting)")])!;
    Require(amd is { On: 16, Configured: 18, RecordersUnavailable: true, RecordersEmulated: false, TurnedOff.Count: 0, NotStarted.Count: 0, WarmupSeconds: null }, "recorders unavailable");
    // The opt-in (RecordersEmulatedLists) on: the recorders ran on emulated lists and count as usual.
    const string emulatedGpu = "08:00:00.000 env: GPU AMD Radeon RX 7900 XTX (DCS's device, vendor 0x1002), driver 32.0.12011.1036, dedicated 24560 MB, VRAM budget 24000 MB, DCS uses 9000 MB; DriverCommandLists=0 (recorders on emulated lists); feature level b100; GPU busy from D3DKMT";
    Require(LastFlight.ParseEngine([emulatedGpu, "08:01:00.000 " + Features(18, "ShadowRec=on GBufferRec=on")]) is { On: 18, Configured: 18, RecordersUnavailable: false, RecordersEmulated: true, NotStarted.Count: 0 }, "recorders on emulated lists: they ran");
    Require(LastFlight.ParseEngine([emulatedGpu, "08:00:01.000 shadow recorder: the D3D11 device lacks what the recorder needs: DriverCommandLists=0 ConstantBufferOffsetting=0 ID3D11DeviceContext1=1 creation flags 0x0 on AMD; unavailable",
        "08:01:00.000 " + Features(16, "ShadowRec=idle(starting) GBufferRec=idle(starting)")]) is { On: 16, RecordersUnavailable: true, RecordersEmulated: false, NotStarted.Count: 0 }, "opt-in on but the device still lacks a capability: unavailable");
    // Older logs and broken lines: no features line, no row; only the last DCS start counts.
    Require(LastFlight.ParseEngine(["08:00:00.000 DcsQvCull loader started from x", "08:00:10.000 perf: fps=80.0 verdict=CPU", "garbage", "features: 18 of 18 configured on; AllocSlabs=on"]) is null, "no features line");
    Require(LastFlight.ParseEngine(["08:00:00.000 " + Features(18, "ShadowRec=latched GBufferRec=on"), "09:00:00.000 DcsQvCull loader started from x", "09:00:10.000 features: 1 of 99999999999 configured on; AllocSlabs=on GBufferRec=latched",
        "09:00:20.000 features: 1 of 1 configured on; AllocSlabs=on BigPages=off(ini)"]) is { On: 1, Configured: 1, TurnedOff.Count: 0 }, "the last DCS start only; malformed counts skipped");
    // Quad Views' eye tracking line: the last DCS start in the session counts; one before it or outside it does not.
    string Q(DateTimeOffset t, string text) => t.ToString("yyyy-MM-dd HH:mm:ss zzz", System.Globalization.CultureInfo.InvariantCulture).Remove(t.ToString("yyyy-MM-dd HH:mm:ss zzz", System.Globalization.CultureInfo.InvariantCulture).Length - 3, 1) + ": " + text;
    Require(LastFlight.ParseEyeTracking([Q(start.AddSeconds(5), "Quad-Views-Foveated layer (v1.1.3) is active"), Q(start.AddSeconds(6), "Eye tracking is not supported")], start, start.AddMinutes(6)) is { Supported: false }, "not supported");
    Require(LastFlight.ParseEyeTracking([Q(start.AddSeconds(5), "Quad-Views-Foveated layer (v1.1.3) is active"), Q(start.AddSeconds(6), "Eye tracking is not supported"),
        Q(start.AddSeconds(90), "Quad-Views-Foveated layer (v1.1.3) is active"), Q(start.AddSeconds(91), "Eye tracking is supported")], start, start.AddMinutes(6)) is { Supported: true }, "the last start counts");
    Require(LastFlight.ParseEyeTracking([Q(start.AddDays(-1), "Eye tracking is not supported"), "garbage"], start, start.AddMinutes(6)) is null, "an older flight's line is not this one");
    // Read: every source found on disk, matched to the session by time and the DCS PID.
    var flight = Path.Combine(root, "last-flight");
    var dcsLog = Make("last-flight/Saved Games/DCS/Logs/dcs.log", "=== Log opened UTC 2026-10-05 17:37:28\n2026-10-05 17:37:30.358 INFO    APP (Main): Command line: \"DCS.exe\"\n2026-10-05 17:43:12.892 INFO    VISUALIZER (31660): render thread has stopped\n=== Log closed.\n");
    Require(LastFlight.Read(new(Path.Combine(flight, "missing.log"))) is null);
    Make("last-flight/Pimax/runtime/pvr_srv_log_" + L(start.AddMinutes(-8), "yy-MM-dd-HH-mm-ss") + ".txt", string.Join("\n", pimax));
    Make($"last-flight/managed/profiles/pimax-qv/ofxr/ofxr-bridge-flight-{L(start.AddSeconds(29), "yyyyMMdd-HHmmss")}-pid24208.log",
        "seq=1 ms=0.000 tid=27164 phase=I op=logger result=401 dur_us=0 a=128 b=0 c=24208\nseq=230013 ms=306904.592 tid=31660 phase=I op=latency_status result=12 dur_us=0 a=13000 b=31 c=44444\n");
    // OFXR 0046: the segment rotated out at the size cap (.prev, same process in its header) counts too, never as the log itself.
    Make($"last-flight/managed/profiles/pimax-qv/ofxr/ofxr-bridge-flight-{L(start.AddSeconds(29), "yyyyMMdd-HHmmss")}-pid24208.prev.log",
        "seq=1 ms=0.000 tid=27164 phase=I op=logger result=401 dur_us=0 a=128 b=0 c=24208\r\nseq=1200 ms=120000.000 tid=31660 phase=I op=latency_status result=13 dur_us=0 a=13000 b=31 c=44444\r\n");
    {
        var pruneRoot = Path.Combine(root, "ofxr-prune/profiles");
        for (var i = 0; i < 5; i++) Make($"ofxr-prune/profiles/{(i % 2 == 0 ? "a" : "b")}/ofxr/ofxr-bridge-flight-2026101{i}-120000-pid{100 + i}.log", "x");
        Make("ofxr-prune/profiles/a/ofxr/ofxr-bridge-flight-20261010-120000-pid100.prev.log", "x");
        Make("ofxr-prune/profiles/a/ofxr/other.log", "x");
        Require(LastFlight.PruneOfxrLogs(pruneRoot, keep: 3) == 3, "the two oldest logs and the .prev of one");
        var left = Directory.EnumerateFiles(pruneRoot, "*", SearchOption.AllDirectories).Select(Path.GetFileName).Order().ToArray();
        Require(left.SequenceEqual(["ofxr-bridge-flight-20261012-120000-pid102.log", "ofxr-bridge-flight-20261013-120000-pid103.log", "ofxr-bridge-flight-20261014-120000-pid104.log", "other.log"]), string.Join(",", left));
    }
    {
        // Smooth cursor captures: whole processes go, oldest first; the newest process and other files always stay.
        var captureRoot = Path.Combine(root, "capture-prune/profiles");
        var pids = new[] { 300, 100, 200 };
        for (var i = 0; i < pids.Length; i++)
            foreach (var kind in new[] { "previous.bmp", "current.bmp", "overview.bmp", "info.txt" })
                for (var n = 1; n <= 2; n++)
                    File.SetLastWriteTimeUtc(Make($"capture-prune/profiles/{(i == 2 ? "b" : "a")}/ofxr/cursor-capture-{pids[i]}-{n}-{kind}", "x"), new DateTime(2026, 10, 10 + i, 12, n, 0, DateTimeKind.Utc));
        Make("capture-prune/profiles/a/ofxr/cursor-capture-notes.txt", "x");
        Make("capture-prune/profiles/a/ofxr/ofxr-bridge-flight-20261010-120000-pid300.log", "x");
        Require(LastFlight.PruneCursorCaptures(captureRoot, keep: 2) == 8, "the oldest process's 8 files");
        var left = Directory.EnumerateFiles(captureRoot, "*", SearchOption.AllDirectories).Select(Path.GetFileName).ToArray();
        Require(left.Length == 18 && !left.Any(f => f!.StartsWith("cursor-capture-300-")) && left.Contains("cursor-capture-notes.txt") && left.Contains("ofxr-bridge-flight-20261010-120000-pid300.log"), string.Join(",", left));
        Require(LastFlight.PruneCursorCaptures(captureRoot, keep: 0) == 8 && Directory.EnumerateFiles(captureRoot, "cursor-capture-200-*", SearchOption.AllDirectories).Count() == 8, "keep 0 still keeps the newest process");
        Require(LastFlight.PruneCursorCaptures(Path.Combine(root, "capture-prune/missing")) == 0);
    }
    {
        // Prepared Sboys tools: a week old and not the newest go, unless the tool is running; previews go after the hour.
        var cache = new ComponentCache(Path.Combine(root, "staging-prune"));
        string Staged(string name, double days) { var d = Path.Combine(cache.DirectoryPath, "staging", name); Make(Path.GetRelativePath(root, Path.Combine(d, "tool.exe")), "x"); Directory.SetCreationTimeUtc(d, DateTime.UtcNow.AddDays(-days)); return d; }
        var oldest = Staged("sboys-old", 30); var open = Staged("sboys-open", 20); var recent = Staged("sboys-recent", 2); var newest = Staged("sboys-newest", 1);
        var preview = Staged("ofxr-preview", 1); var fresh = Staged("cheeky-fresh", 0);
        using (new FileStream(Path.Combine(open, "tool.exe"), FileMode.Open, FileAccess.Read, FileShare.Read)) cache.RemoveStaleStaging(TimeSpan.FromHours(1));
        Require(!Directory.Exists(oldest) && Directory.Exists(open) && Directory.Exists(recent) && Directory.Exists(newest) && !Directory.Exists(preview) && Directory.Exists(fresh), "staging prune");
        cache.RemoveStaleStaging(TimeSpan.FromHours(1), TimeSpan.Zero);
        Require(!Directory.Exists(open) && !Directory.Exists(recent) && Directory.Exists(newest), "the newest prepared tool always stays");
    }
    Require(LastFlight.OfxrPreviousSegment(Path.Combine("x", "ofxr-bridge-flight-20261005-193758-pid24208.log")) ==Path.Combine("x", "ofxr-bridge-flight-20261005-193758-pid24208.prev.log"));
    Require(LastFlight.OfxrHeaderPid("seq=1 ms=0.000 tid=1 phase=I op=logger result=401 dur_us=0 a=256 b=0 c=24208\r\nseq=2 ms=0.1 tid=1 phase=I op=latency_status result=12 dur_us=0 a=1 b=0 c=24208\r\n") == 24208
        && LastFlight.OfxrHeaderPid("seq=1 ms=0.000 tid=1 phase=I op=latency_status result=12 dur_us=0 a=1 b=0 c=24208\nseq=2 ms=0.000 tid=1 phase=I op=logger result=401 dur_us=0 a=256 b=0 c=24208\n") is null
        && LastFlight.OfxrHeaderPid("") is null && LastFlight.OfxrHeaderPid("seq=1 phase=I op=logger result=401 dur_us=0 a=256 b=0 c=99999999999\n") is null, "header record pid");
    Make($"last-flight/managed/profiles/older/ofxr/ofxr-bridge-flight-{L(start.AddDays(-1), "yyyyMMdd-HHmmss")}-pid18932.log", "seq=1 ms=0 tid=1 phase=I op=latency_status result=13 dur_us=0 a=50000 b=0 c=0\n");
    var status = Make("last-flight/boost/status.json", "{\"state\":\"restored\",\"updatedAt\":\"2026-10-05T17:43:18+00:00\",\"dcsPid\":24208,\"changed\":[\"PimaxClient (PID 1): Normal, affinity 0xFC03\"],\"restored\":1,\"errors\":[]}");
    var bin = Path.Combine(flight, "DCSWorld/bin");
    // The prefetch fix's log is DcsQvCullPrefetch.log in the engine optimizations module next to dcs.log's Saved Games
    // folder; the 0.5.4 bin\DcsVrPrefetchFix.log is no longer read.
    Make("last-flight/Saved Games/DCS/Scripts/DcsQvCull/DcsQvCullPrefetch.log", F(start.AddSeconds(256), "calls/s=1000 skipped=50.0% pointers=1 imports=40 lookups=0 faults=0"));
    Make("last-flight/DCSWorld/bin/DcsVrPrefetchFix.log", F(start.AddSeconds(256), "calls/s=1000 skipped=10.0% pointers=1 imports=40 lookups=0 faults=0"));
    Require(LastFlight.PrefetchLog(dcsLog) == Path.GetFullPath(Path.Combine(flight, "Saved Games/DCS/Scripts/DcsQvCull/DcsQvCullPrefetch.log")));
    // Two sessions in the same append-only log: the earlier one failed, the last one ran.
    var cheeky = Make("last-flight/DCSWorld/bin/CheekyFoveatedDLSS/CheekyFoveatedDLSS-Standalone.log", "17:02:11.100 [T1200] Cheeky 0.5.3 Standalone initializing; runtime remains resident until game exit\n"
        + "17:02:12.000 [T1200] DLSS-NR feature creation failed error=-1\n19:37:24.334 [T26404] Cheeky 0.5.3 Standalone initializing; runtime remains resident until game exit\n"
        + "19:37:24.334 [T26404] Interception startup begin\n19:41:40.836 [T31660] DLSS-NR 310.8 feature-18 runtime initialized\n");
    File.SetLastWriteTimeUtc(cheeky, start.AddMinutes(5).UtcDateTime); File.SetLastWriteTimeUtc(dcsLog, start.AddMinutes(6).UtcDateTime);
    var read = LastFlight.Read(new(dcsLog, Path.Combine(flight, "Pimax/runtime"), Path.Combine(flight, "managed/profiles"), status, bin))!;
    Require(read.Closed && read.DcsPid == 24208 && read.Duration == TimeSpan.FromSeconds(344.892) && read.Headset!.Seconds == 2 && read.Framegen is { Seconds2x: 1, Seconds3x: 1 }
        && read.FrameTime!.P50Ms == 13 && read.Dlss5 is { State: "ran", Version: "310.8", Error: null } && read.Boost!.Moved == 1 && read.Prefetch!.SkippedPercent == 50);
    // A Boost status or Cheeky log from another session is not this flight's.
    File.SetLastWriteTimeUtc(cheeky, start.AddDays(-1).UtcDateTime);
    File.WriteAllText(status, "{\"state\":\"restored\",\"updatedAt\":\"2026-10-04T10:00:00+00:00\",\"dcsPid\":1,\"changed\":[],\"restored\":0,\"errors\":[]}");
    var other = LastFlight.Read(new(dcsLog, null, Path.Combine(flight, "managed/profiles"), status, bin))!;
    Require(other.Boost is null && other.Dlss5 is null && other.Headset is null && other.DcsPid == 24208);
    // A .prev segment whose header names another process is not this flight's.
    File.WriteAllText(Path.Combine(flight, $"managed/profiles/pimax-qv/ofxr/ofxr-bridge-flight-{L(start.AddSeconds(29), "yyyyMMdd-HHmmss")}-pid24208.prev.log"),
        "seq=1 ms=0.000 tid=27164 phase=I op=logger result=401 dur_us=0 a=128 b=0 c=1\r\nseq=1200 ms=120000.000 tid=31660 phase=I op=latency_status result=13 dur_us=0 a=13000 b=31 c=44444\r\n");
    Require(LastFlight.Read(new(dcsLog, null, Path.Combine(flight, "managed/profiles"), status, bin))!.Framegen is { Seconds2x: 1, Seconds3x: 0 }, "another process's .prev segment");
    // A long flight: the log is longer than the part that is read, and the cadence record with the Stop generating
    // preference (adaptive_switch 13, written once when cadence turns on) is before it. The summary still names it.
    var longLog = Path.Combine(flight, $"managed/profiles/pimax-qv/ofxr/ofxr-bridge-flight-{L(start.AddSeconds(29), "yyyyMMdd-HHmmss")}-pid24208.log");
    using (var log = new FileStream(longLog, FileMode.Create, FileAccess.Write))
    {
        log.Write(Encoding.UTF8.GetBytes("seq=1 ms=0.000 tid=27164 phase=I op=logger result=401 dur_us=0 a=256 b=0 c=24208\r\nseq=2 ms=5.000 tid=31660 phase=I op=adaptive_switch result=13 dur_us=0 a=0 b=2 c=2\r\n"));
        var filler = Encoding.UTF8.GetBytes(string.Concat(Enumerable.Range(0, 8192).Select(i => $"seq={i + 10} ms=6.000 tid=31660 phase=F op=frame_end result=0 dur_us=11 a=1 b=2 c=3\r\n")));
        for (long written = 0; written < 65L * 1024 * 1024; written += filler.Length) log.Write(filler);
        log.Write(Encoding.UTF8.GetBytes("seq=900000 ms=3600000.000 tid=31660 phase=I op=latency_status result=12 dur_us=0 a=13000 b=31 c=0\r\nseq=900001 ms=3601000.000 tid=31660 phase=I op=latency_status result=11 dur_us=0 a=9000 b=31 c=0\r\n"));
    }
    Require(new FileInfo(longLog).Length > 64L * 1024 * 1024 && LastFlight.Read(new(dcsLog, null, Path.Combine(flight, "managed/profiles"), status, bin))!.Framegen is { Preference: PassThroughPreference.PreferRefresh, Cadence: true, Seconds2x: 1, Seconds1x: 1 },
        "the preference of a flight whose log is longer than the part read");
    File.Delete(longLog);
});
Test("A flight log's earlier part gives only the records asked for, each once, around the start of the part read", () =>
{
    static bool Keep(string l) => l.Contains("op=adaptive_switch ", StringComparison.Ordinal) || l.Contains("op=latency_status ", StringComparison.Ordinal);
    const string Needle = "op=adaptive_switch result=13 ";
    string Line(int seq, string op, int result, string c = "0") => $"seq={seq} ms={seq}.000 tid=1 phase=I op={op} result={result} dur_us=0 a=0 b=2 c={c}";
    var cadence = Line(2, "adaptive_switch", 13, "2"); var early = Line(3, "latency_status", 12); var other = Line(4, "adaptive_switch", 9);
    var late = Line(900, "latency_status", 13); var again = Line(901, "adaptive_switch", 13, "1");
    string Padding(int bytes) => string.Concat(Enumerable.Repeat("seq=5 ms=5.000 tid=1 phase=F op=frame_end result=0 dur_us=1 a=1 b=2 c=3\r\n", bytes / 70 + 1));
    var tail = late + "\r\n" + again + "\r\n";
    var path = Make("ofxr-earlier/long.log", Line(1, "logger", 401) + "\r\n" + cadence + "\r\n" + early + "\r\n" + other + "\r\n" + Padding(3 << 20) + tail);
    // The whole file fits: every kept line, in order, as before.
    Require(LastFlight.ReadLines(path, long.MaxValue, Keep, Needle).SequenceEqual([cadence, early, other, late, again]), "whole file");
    // Only the end fits: the cadence record of the earlier part comes first, and nothing else of that part (its
    // once-a-second lines are not what is missing, and reading them all is what the limit avoids).
    Require(LastFlight.ReadLines(path, tail.Length + 30, Keep, Needle).SequenceEqual([cadence, late, again]), "the record before the part read");
    Require(LastFlight.ReadLines(path, tail.Length + 30, Keep).SequenceEqual([late, again]), "without the text, the part read alone");
    Require(LastFlight.ParseOfxr(LastFlight.ReadLines(path, tail.Length + 30, Keep, Needle)[..2])!.Share is { Preference: PassThroughPreference.PreferRefresh, Cadence: true }, "the earlier record names the preference");
    // The part read begins inside the record, at its first byte, in its line end or right after it: it is given once, whole.
    var straddle = Make("ofxr-earlier/straddle.log", Padding(2 << 20) + cadence + "\r\n" + tail);
    foreach (var back in new[] { 1, 2, 3, 10, cadence.Length / 2, cadence.Length + 1, cadence.Length + 2, cadence.Length + 3, cadence.Length + 40 })
        Require(LastFlight.ReadLines(straddle, tail.Length + back, Keep, Needle).SequenceEqual([cadence, late, again]), "cut " + back + " bytes before the tail");
    // The line the part read begins in is read whole too, where the limit alone leaves it out.
    Require(LastFlight.ReadLines(straddle, tail.Length, Keep, Needle).SequenceEqual([cadence, late, again]) && LastFlight.ReadLines(straddle, tail.Length - 5, Keep, Needle).SequenceEqual([cadence, late, again])
        && LastFlight.ReadLines(straddle, tail.Length - 5, Keep).SequenceEqual([again]), "cut at and inside the tail's first line");
    // The file's first line (no line end before it), LF line ends, and a later record of the same flight, which wins.
    var first = Make("ofxr-earlier/first.log", cadence + "\n" + Padding(2 << 20).Replace("\r\n", "\n") + tail);
    Require(LastFlight.ReadLines(first, tail.Length + 30, Keep, Needle).SequenceEqual([cadence, late, again]), "the file's first line, LF line ends");
    Require(LastFlight.ParseOfxr(LastFlight.ReadLines(first, tail.Length + 30, Keep, Needle))!.Share is { Preference: PassThroughPreference.Balanced, Cadence: true }, "a later record of the flight wins");
    // A line longer than any record (not a log line at all) is passed over, and the records after it are still found.
    var garbage = Make("ofxr-earlier/garbage.log", new string('x', 3 << 20) + Needle + new string('y', 100) + "\r\n" + cadence + "\r\n" + Padding(1 << 20) + tail);
    Require(LastFlight.ReadLines(garbage, tail.Length + 30, Keep, Needle).SequenceEqual([cadence, late, again]), "an overlong line");
});
Test("A restore resumed after a conflict removes the empty folder of a created file, never the root", () =>
{
    var bin = Path.Combine(root, "resume-folder/bin"); Directory.CreateDirectory(bin);
    var folder = Path.Combine(bin, "Component"); var file = Path.Combine(folder, "settings.ini");
    var store = new TransactionStore(Path.Combine(root, "journals/resume-folder"));
    var journal = store.Apply(new("p", "p", [new FileMutation(file, null, Encoding.UTF8.GetBytes("[A]\nX=1\n"), "test", Root: bin)], new Dictionary<string, string>(), "fixture"));
    File.WriteAllText(file, "edited by the component");
    Require(!store.Restore(journal.Id).Complete && File.Exists(file));
    File.WriteAllText(file, "[A]\nX=1\n");
    Require(store.Restore(journal.Id).Complete && !Directory.Exists(folder) && Directory.Exists(bin));
});
Test("Transaction rejects duplicate mutations", () => { var f = new FileMutation(Path.Combine(root, "same"), null, [1], "test"); Throws<InvalidDataException>(() => new TransactionStore(Path.Combine(root, "journals/duplicates")).Apply(new("test", "test", [f, f], new Dictionary<string, string>(), "fixture"))); });
Test("Per-process OpenXR environment reaches child, parent unchanged", () =>
{
    var parent = Environment.GetEnvironmentVariable("XR_RUNTIME_JSON"); var launch = new LaunchConfiguration(Environment.ProcessPath!, new() { ["XR_RUNTIME_JSON"] = "fixture-runtime.json", ["XR_ENABLE_API_LAYERS"] = "layer-a;layer-b" });
    var start = ControlService.BuildStartInfo(launch);
    if (Path.GetFileNameWithoutExtension(Environment.ProcessPath!).Equals("dotnet", StringComparison.OrdinalIgnoreCase)) start.ArgumentList.Add(System.Reflection.Assembly.GetExecutingAssembly().Location);
    start.ArgumentList.Add("--environment-child"); start.RedirectStandardOutput = true; start.CreateNoWindow = true;
    using var child = Process.Start(start)!; var output = child.StandardOutput.ReadToEnd(); Require(child.WaitForExit(10000)); Require(child.ExitCode == 0); Require(output == "fixture-runtime.json|layer-a;layer-b", output); Require(Environment.GetEnvironmentVariable("XR_RUNTIME_JSON") == parent);
});
Test("Unsigned malformed DLL rejected", () => { var path = Make("binary/fake.dll", "MZ"); var v = NativeBinary.Inspect(path); Require(!v.IsX64 && !v.TrustedSignature); });
Test("Installed NVIDIA DLSS signature checked offline", () =>
{
    var inv = new WindowsInventory().Capture(); if (inv.DcsExecutable is null) { Skip("no DCS installed on this PC"); return; }
    var v = NativeBinary.Inspect(Path.Combine(Path.GetDirectoryName(inv.DcsExecutable)!, "nvngx_dlss.dll")); Require(v.IsX64); Require(v.TrustedSignature); Require(NativeBinary.IsNvidiaSigner(v.Signer));
});
Test("Baseline and framegen installation in isolated DCS fixture", () =>
{
    var exe = Make("fixture/bin/DCS.exe", "fixture"); var options = Make("fixture/options.lua", Lua); var runtime = Make("fixture/runtime.json", "{\"runtime\":{\"library_path\":\"runtime.dll\"}}"); Make("fixture/runtime.dll", "fixture");
    var inv = new InventorySnapshot { DcsExecutable = exe, OptionsPath = options, PimaxRuntime = runtime }; var before = Hashing.FileSha256(options);
    var ofxr = new ComponentCache(Path.Combine(root, "cache-plan")).Import(PackageCatalog.Get("ofxr"), Path.Combine(workspace, ".cache/packages", PackageCatalog.Get("ofxr").ArchiveName));
    var planner = new DeploymentPlanner(new(ofxr, null, null)); var p = new VrProfile { FrameGen = FrameGeneration.Nvidia };
    var plan = planner.Build(p, inv, Path.Combine(root, "fixture/managed")); Require(Hashing.FileSha256(options) == before); Require(plan.LaunchEnvironment["XR_ENABLE_API_LAYERS"] == "XR_APILAYER_XRFrameBridge_diagnostic");
    Require(plan.LaunchEnvironment[VectorXr.DisableVariable] == "1", "VectorXR stays off while DCS runs with the profile's own layers");
    var store = new OriginalsStore(Path.Combine(root, "originals/full-plan")); store.Apply(plan); Require(new LuaOptions(File.ReadAllText(options)).Get("VR", "enable") == "true"); Require(store.RestoreOriginals().Complete); Require(Hashing.FileSha256(options) == before);
});
var failed = new List<string>(); var timer = Stopwatch.StartNew();
Test("Software Quad Views plus framegen deploys per-process configuration", () =>
{
    var exe = Make("software-quad/bin/DCS.exe", "fixture"); var options = Make("software-quad/options.lua", Lua); var runtime = Make("software-quad/runtime.json", "{\"runtime\":{\"library_path\":\"runtime.dll\"}}"); Make("software-quad/runtime.dll", "fixture");
    var ofxr = new ComponentCache(Path.Combine(root, "software-quad/cache")).Import(PackageCatalog.Get("ofxr"), Path.Combine(workspace, ".cache/packages", PackageCatalog.Get("ofxr").ArchiveName));
    var p = new VrProfile { Runtime = RuntimeKind.SboysSteamVr, QuadViews = QuadProvider.QuadViewsFoveated, FrameGen = FrameGeneration.Nvidia, Gaze = GazeMode.Fixed };
    var inv = new InventorySnapshot { DcsExecutable = exe, OptionsPath = options, SteamVrRuntime = runtime };
    var quadPlanner = new DeploymentPlanner(new(ofxr, null, null, Path.Combine(workspace, "external/quadviews/bin/x64/Release"), OfxrLayerDll: DeferredOfxr));
    var plan = quadPlanner.Build(p, inv, Path.Combine(root, "software-quad/managed"));
    Require(plan.LaunchEnvironment["XR_ENABLE_API_LAYERS"] == "XR_APILAYER_MBUCCHIA_quad_views_foveated;XR_APILAYER_XRFrameBridge_diagnostic");
    Require(plan.LaunchEnvironment.ContainsKey("DCSVR_QUAD_SETTINGS")); Require(plan.Files.Any(f => f.Purpose == "Software Quad Views provider"));
    // Quad Views composites its four views; the fork build creates private swapchains only for the submitted pair.
    Require(Hashing.BytesSha256(plan.Files.Single(f => f.Path.EndsWith("XR_APILAYER_XRFrameBridge_diagnostic.dll")).Content) == Hashing.FileSha256(DeferredOfxr));
    Require(new StreamReader(new MemoryStream(plan.Files.Single(f => f.Path.EndsWith("ofxr_bridge.ini")).Content), Encoding.UTF8, true).ReadToEnd().Contains("d3d11_bridge=1"));
    // 0010: the smooth cursor's images are read from DCS.exe's own folder when the game has not loaded them.
    var ofxrIni = new StreamReader(new MemoryStream(plan.Files.Single(f => f.Path.EndsWith("ofxr_bridge.ini")).Content), Encoding.UTF8, true).ReadToEnd();
    Require(ofxrIni.Contains("smooth_cursor=0") && ofxrIni.Contains("cursor_templates=" + Path.GetDirectoryName(Path.GetFullPath(exe))), "cursor_templates is DCS.exe's folder");
    // Periphery stability reaches the bundled Quad Views' per-process settings: off by default, on with the profile.
    string QuadSettings(ApplyPlan built) => Encoding.UTF8.GetString(built.Files.Single(f => f.Purpose == "Profile Quad Views settings").Content).ReplaceLineEndings("\n");
    Require(QuadSettings(plan).Contains("\ndcsvr_temporal=0\n"));
    var stable = QuadSettings(quadPlanner.Build(p with { PeripheryStability = true, PeripheryStabilityStrength = .25 }, inv, Path.Combine(root, "software-quad/managed-stable")));
    Require(stable.Contains("\ndcsvr_temporal=1\n") && stable.Contains("\ndcsvr_temporal_tau_ms=20\n"), "strength 0.25 is a 20 ms time constant");
    var store = new OriginalsStore(Path.Combine(root, "originals/quad")); store.Apply(plan); var text = File.ReadAllText(plan.LaunchEnvironment["DCSVR_QUAD_SETTINGS"]); Require(text.Contains("[exe:DCS]")); Require(text.Contains("turbo_mode=0")); Require(text.Contains("stereo_output_multiplier=1")); Require(store.RestoreOriginals().Complete);
});
Test("Cheeky and OFXR stereo stack installs and restores in isolated fixture", () =>
{
    var exe = Make("stereo/bin/DCS.exe", "fixture"); var options = Make("stereo/options.lua", Lua); var runtime = Make("stereo/runtime.json", "{\"runtime\":{\"library_path\":\"runtime.dll\"}}"); Make("stereo/runtime.dll", "fixture");
    var cache = new ComponentCache(Path.Combine(root, "stereo/cache"));
    var ofxr = cache.Import(PackageCatalog.Get("ofxr"), Path.Combine(workspace, ".cache/packages", PackageCatalog.Get("ofxr").ArchiveName));
    var cheeky = cache.Import(PackageCatalog.Get("cheeky"), Path.Combine(workspace, ".cache/packages", PackageCatalog.Get("cheeky").ArchiveName));
    var layer = Path.Combine(workspace, "artifacts/native/cheeky/bin/Release/CheekyOpenXRLayer.dll");
    var p = new VrProfile { QuadViews = QuadProvider.None, FoveatedDlss = true, FrameGen = FrameGeneration.Nvidia };
    var inv = new InventorySnapshot { DcsExecutable = exe, OptionsPath = options, PimaxRuntime = runtime };
    var plan = new DeploymentPlanner(new(ofxr, cheeky, layer)).Build(p, inv, Path.Combine(root, "stereo/managed"));
    Require(plan.LaunchEnvironment["XR_ENABLE_API_LAYERS"] == "XR_APILAYER_CHEEKY_foveated_dlss;XR_APILAYER_XRFrameBridge_diagnostic");
    var store = new OriginalsStore(Path.Combine(root, "originals/stereo")); store.Apply(plan); Require(File.Exists(Path.Combine(Path.GetDirectoryName(exe)!, "dxgi.dll"))); Require(store.RestoreOriginals().Complete); Require(!File.Exists(Path.Combine(Path.GetDirectoryName(exe)!, "dxgi.dll")));
});
Test("Applying a profile over the applied one overwrites its files, Cheeky's dxgi.dll included, with no new backup", () =>
{
    var exe = Make("replace-cheeky/bin/DCS.exe", "fixture"); var options = Make("replace-cheeky/options.lua", Lua);
    var runtime = Make("replace-cheeky/runtime.json", "{\"runtime\":{\"library_path\":\"runtime.dll\"}}"); Make("replace-cheeky/runtime.dll", "fixture");
    var cheeky = new ComponentCache(Path.Combine(root, "replace-cheeky/cache")).Import(PackageCatalog.Get("cheeky"), Path.Combine(workspace, ".cache/packages", PackageCatalog.Get("cheeky").ArchiveName));
    var layer = Path.Combine(workspace, "artifacts/native/cheeky/bin/Release/CheekyOpenXRLayer.dll");
    var p = new VrProfile { QuadViews = QuadProvider.None, FoveatedDlss = true };
    var inv = new InventorySnapshot { DcsExecutable = exe, OptionsPath = options, PimaxRuntime = runtime };
    var planner = new DeploymentPlanner(new(null, cheeky, layer)); var managed = Path.Combine(root, "replace-cheeky/managed");
    var store = new OriginalsStore(Path.Combine(root, "originals/replace-cheeky")); store.Apply(planner.Build(p, inv, managed));
    var count = store.Status().Count; var dxgi = Path.Combine(Path.GetDirectoryName(exe)!, "dxgi.dll");
    var again = planner.Build(p with { PeripheralScale = p.PeripheralScale == .4 ? .5 : .4 }, inv, managed, ownedSettings: store.OwnedSettings(options));
    Require(again.Files.Single(f => f.Path.Equals(dxgi, StringComparison.OrdinalIgnoreCase)).ExpectedSha256 is not null, "Existing files are listed as replaced, never refused");
    Require(store.Apply(again).ReplacedForeign.Count == 0 && store.Status().Count == count && store.Status().Files.Single(f => f.Path.Equals(dxgi, StringComparison.OrdinalIgnoreCase)).Action == "remove", "Same originals: dxgi.dll was absent");
    Require(store.RestoreOriginals().Complete && !File.Exists(dxgi) && File.ReadAllText(options) == Lua);
});
Test("A Cheeky loader identical to the public release, with no record and no mark of ours, is the pilot's: backed up and put back", () =>
{
    var exe = Make("leftover/bin/DCS.exe", "fixture"); var options = Make("leftover/options.lua", Lua);
    var runtime = Make("leftover/runtime.json", "{\"runtime\":{\"library_path\":\"runtime.dll\"}}"); Make("leftover/runtime.dll", "fixture");
    var cheeky = new ComponentCache(Path.Combine(root, "leftover/cache")).Import(PackageCatalog.Get("cheeky"), Path.Combine(workspace, ".cache/packages", PackageCatalog.Get("cheeky").ArchiveName));
    File.Copy(Path.Combine(cheeky, "dxgi.dll"), Path.Combine(Path.GetDirectoryName(exe)!, "dxgi.dll"));
    var plan = new DeploymentPlanner(new(null, cheeky, Path.Combine(workspace, "artifacts/native/cheeky/bin/Release/CheekyOpenXRLayer.dll")))
        .Build(new VrProfile { QuadViews = QuadProvider.None, FoveatedDlss = true }, new() { DcsExecutable = exe, OptionsPath = options, PimaxRuntime = runtime }, Path.Combine(root, "leftover/managed"));
    Require(plan.Files.Single(f => f.Path.EndsWith("dxgi.dll", StringComparison.OrdinalIgnoreCase)).ExpectedSha256 is not null);
    var store = new OriginalsStore(Path.Combine(root, "originals/leftover"));
    // Cheeky's loader is byte-identical to the one DCS Control ships: it may be a Cheeky the pilot installed by hand.
    var loader = Path.Combine(Path.GetDirectoryName(exe)!, "dxgi.dll"); var bytes = File.ReadAllBytes(loader);
    Require(Leftovers.UpstreamHashes.Contains(Hashing.BytesSha256(bytes)), "The pinned loader is one of the upstream-identical components");
    Require(store.Apply(plan).ReplacedForeign.Contains(loader) && store.Status().Files.Single(f => f.Path.EndsWith("dxgi.dll", StringComparison.OrdinalIgnoreCase)).Action == "restore", "Backed up as another program's file");
    Require(store.RestoreOriginals().Complete && File.ReadAllBytes(loader).AsSpan().SequenceEqual(bytes), "Back to stock DCS puts the pilot's Cheeky loader back");
});
Test("options.lua is changed only where the pipeline needs a different value", () =>
{
    var exe = Make("minimal-lua/bin/DCS.exe", "fixture"); var runtime = Make("minimal-lua/runtime.json", "{\"runtime\":{\"library_path\":\"runtime.dll\"}}"); Make("minimal-lua/runtime.dll", "fixture");
    var ready = Make("minimal-lua/ready.lua", "options = {\n\t[\"VR\"] = {\n\t\t[\"enable\"] = true,\n\t\t[\"openxr_eyeGaze\"] = false,\n\t},\n\t[\"graphics\"] = {\n\t\t[\"Upscaling\"] = \"DLSS\",\n\t},\n\t[\"miscellaneous\"] = {\n\t\t[\"launcher\"] = false,\n\t},\n}\n");
    var planner = new DeploymentPlanner(new(null, null, null)); var stereo = new VrProfile { QuadViews = QuadProvider.None };
    Require(planner.Build(stereo, new() { DcsExecutable = exe, OptionsPath = ready, PimaxRuntime = runtime }, Path.Combine(root, "minimal-lua/managed")).Files.All(f => f.Path != ready));
    var off = Make("minimal-lua/off.lua", "options = {\n\t[\"VR\"] = {\n\t\t[\"enable\"] = false,\n\t\t[\"openxr_eyeGaze\"] = false,\n\t},\n}\n");
    var changes = planner.Build(stereo, new() { DcsExecutable = exe, OptionsPath = off, PimaxRuntime = runtime }, Path.Combine(root, "minimal-lua/managed2")).Files.Single(f => f.Path == off).LuaChanges!;
    Require(changes.Select(c => c.Path).SequenceEqual(["VR.enable"])); // eye gaze and other options are never touched
});
Test("The refresh rate is read from Pimax Play's newest session report (fps_target), and follows the headset unless set by hand", () =>
{
    var logs = Path.Combine(root, "pimax-logs"); Directory.CreateDirectory(logs);
    var older = Path.Combine(logs, "PiService__2026-10-09-20.log");
    // Pimax Play's real report: fps_target is the headset's rate (72.4 at 72 Hz); refresh_rate is 120 whatever it is.
    File.WriteAllText(older, "x [rformanceSessionData] Performance body to send: {\"game_info\":{\"fps_analysis\":{\"fps_target\":72.40000000000001}},\"refresh_rate\":120}\n");
    File.SetLastWriteTimeUtc(older, DateTime.UtcNow.AddHours(-2));
    Require(HeadsetRefresh.ReadPimax(logs) is { Hz: 72.4 }, "fps_target, not refresh_rate");
    var newer = Path.Combine(logs, "PiService__2026-10-10-20.log");
    File.WriteAllText(newer, "a line without it\nx Performance body to send: {\"fps_analysis\":{\"fps_target\":72.40000000000001},\"refresh_rate\":120}\nx Performance body to send: {\"fps_analysis\":{\"fps_target\":90},\"refresh_rate\":120}\nx other: {\"fps_target\":60}\n");
    Require(HeadsetRefresh.ReadPimax(logs) is { Hz: 90 }, "newest file, last report");
    var previous = HeadsetRefresh.PimaxLogFolder; HeadsetRefresh.PimaxLogFolder = logs;
    try
    {
        Require(HeadsetRefresh.Resolve(new VrProfile { HeadsetRefreshHz = 72 }).HeadsetRefreshHz == 90, "follows the headset");
        Require(HeadsetRefresh.Resolve(new VrProfile { HeadsetRefreshHz = 72, RefreshFromHeadset = false }).HeadsetRefreshHz == 72, "set by hand");
        var read = HeadsetRefresh.Resolve(new VrProfile { FrameGen = FrameGeneration.Nvidia, FrameGenFactor = 2, FpsLimit = FpsLimitMode.MatchRefresh });
        Require(FramePacing.RequestedCap(read) == 45, "the DCS cap follows 90 Hz");
        Require(FramePacing.Checks(read, new InventorySnapshot()).Single(c => c.Id == "refresh-rate").State == CheckState.Pass, "a read rate needs no confirmation");
        Require(FramePacing.Checks(read with { RefreshFromHeadset = false }, new InventorySnapshot()).Single(c => c.Id == "refresh-rate").State == CheckState.Manual, "a rate set by hand is confirmed in the headset software");
    }
    finally { HeadsetRefresh.PimaxLogFolder = previous; }
    Require(HeadsetRefresh.ReadPimax(Path.Combine(root, "no-such-folder")) is null);
});
Test("The live Pimax compositor rate wins over the last session's report", () =>
{
    var runtime = Path.Combine(root, "pimax-runtime"); Directory.CreateDirectory(runtime);
    var older = Path.Combine(runtime, "pvr_srv_log_26-10-09-20-19-29.txt");
    File.WriteAllText(older, "[PSRV] 0 Normal rendering fps:(a:89.9,c:89.996436) Missed:(a:0)\n");
    File.SetLastWriteTimeUtc(older, DateTime.UtcNow.AddHours(-2));
    // Pimax Play switched from 90 to 72 Hz (display_timing_selection 0 to 1) in the newest log; one second missed frames
    // (c:66.1) and the last, partial second reads low too: neither is the panel's rate.
    File.WriteAllText(Path.Combine(runtime, "pvr_srv_log_26-10-10-14-12-32.txt"), new string('x', 300 * 1024)
        + string.Concat(Enumerable.Repeat("\n[PSRV] 0 Normal rendering fps:(a:90.02,c:89.996436) Missed:(a:0)", 4)) + "\n[PSRV] set display_timing_selection:1"
        + string.Concat(Enumerable.Repeat("\n[PSRV] 31556 Normal rendering fps:(a:36.1,c:72.402376) Missed:(a:0)", 6)) + "\n[PSRV] 31556 Warning rendering fps:(a:30.2,c:66.1) Missed:(a:9)"
        + string.Concat(Enumerable.Repeat("\n[PSRV] 31556 Normal rendering fps:(a:36.1,c:72.401) Missed:(a:0)", 4)) + "\n[PSRV] 31556 Normal rendering fps:(a:20.0,c:61.0) Missed:(a:0)\n[PSRV] hmd: 493.15 FPS\n");
    Require(HeadsetRefresh.ReadPimaxRuntime(runtime) is { Hz: 72.4, Source: "Pimax Play" }, "the newest log's steady compositor rate");
    Require(HeadsetRefresh.ReadPimaxRuntime(Path.Combine(root, "no-such-runtime")) is null);
    var logs = Path.Combine(root, "pimax-session-logs"); Directory.CreateDirectory(logs);
    File.WriteAllText(Path.Combine(logs, "PiService__2026-10-10-14.log"), "x Performance body to send: {\"fps_analysis\":{\"fps_target\":90}}\n");
    var (previousRuntime, previousLogs) = (HeadsetRefresh.PimaxRuntimeFolder, HeadsetRefresh.PimaxLogFolder);
    HeadsetRefresh.PimaxRuntimeFolder = runtime; HeadsetRefresh.PimaxLogFolder = logs;
    try
    {
        Require(HeadsetRefresh.Detect(RuntimeKind.Pimax) is { Hz: 72.4 }, "live rate first");
        HeadsetRefresh.PimaxRuntimeFolder = Path.Combine(root, "no-such-runtime");
        Require(HeadsetRefresh.Detect(RuntimeKind.Pimax) is { Hz: 90 }, "session report when the runtime log is missing");
    }
    finally { (HeadsetRefresh.PimaxRuntimeFolder, HeadsetRefresh.PimaxLogFolder) = (previousRuntime, previousLogs); }
});
Test("An installation from before the rename keeps its state folder; a new one uses DcsControl", () =>
{
    var fresh = Path.Combine(root, "rename/fresh"); Directory.CreateDirectory(fresh);
    Require(ControlService.StateRootIn(fresh) == Path.Combine(fresh, "DcsControl"));
    var earlier = Path.Combine(root, "rename/earlier"); Directory.CreateDirectory(Path.Combine(earlier, "DcsVrControl"));
    Require(ControlService.StateRootIn(earlier) == Path.Combine(earlier, "DcsVrControl"), "the backups of an existing install stay where they are");
    Directory.CreateDirectory(Path.Combine(earlier, "DcsControl"));
    Require(ControlService.StateRootIn(earlier) == Path.Combine(earlier, "DcsControl"));
});
Test("Disabled experimental CPU settings stay out of saved profiles and still appear in the interface", () =>
{
    var profile = JsonData.Deserialize<VrProfile>("{\"schemaVersion\":1,\"engineOptimizations\":true}");
    var saved = JsonData.Serialize(profile);
    var node = JsonData.ProfileNode(profile);
    string[] keys = ["engineCpuOptInflate", "engineCpuOptTerrain", "engineCpuOptGroundRoutes", "engineCpuOptLowPowerPacer", "engineCpuOptSoundCull"];
    Require(keys.All(k => !saved.Contains(k, StringComparison.Ordinal)), "0.7.1 rejects unknown profile keys even when false");
    Require(keys.All(k => node[k]?.GetValue<bool>() == false), "the interface still sees the disabled defaults");
    var selected = profile with { EngineCpuOptInflate = true, EngineCpuOptSoundCull = true };
    Require(JsonData.Deserialize<VrProfile>(JsonData.Serialize(selected)) == selected, "selected options round-trip");
});
Test("Experimental CPU options deploy independently, leave DCS files alone, and restore", () =>
{
    var exe = Make("cpu-opt/bin/DCS.exe", "fixture");
    var options = Make("cpu-opt/saved/DCS/Config/options.lua", "options = {}");
    var engine = Path.GetDirectoryName(Make("cpu-opt/components/dcsqvcull/DcsQvCull.dll", "loader"))!;
    Make("cpu-opt/components/dcsqvcull/DcsQvCullPayload.dll", "payload");
    Make("cpu-opt/components/dcsqvcull/DcsQvCull.lua", "-- hook");
    Make("cpu-opt/components/dcsqvcull/dcs_cpu_opt.dll", "cpu opt");
    var inventory = new InventorySnapshot { DcsExecutable = exe, OptionsPath = options };
    var planner = new DeploymentPlanner(new(null, null, null, EngineDirectory: engine));
    var managed = Path.Combine(root, "cpu-opt/managed");
    var profile = new VrProfile { Desktop = true, EngineOptimizations = true };
    var cpuOptDir = Path.Combine(Path.GetDirectoryName(Path.GetDirectoryName(options))!, "Scripts", "DcsQvCull", "cpu-opt");
    Require(planner.Build(profile, inventory, managed).Files.All(f => !f.Path.StartsWith(cpuOptDir)));
    profile = profile with { EngineCpuOptInflate = true, EngineCpuOptTerrain = true, EngineCpuOptGroundRoutes = true, EngineCpuOptLowPowerPacer = true, EngineCpuOptSoundCull = true };
    var plan = planner.Build(profile, inventory, managed);
    var ini = plan.Files.Single(f => f.Path == Path.Combine(cpuOptDir, "DcsCpuOpt.ini"));
    Require(Encoding.UTF8.GetString(ini.Content).Equals("[DcsCpuOpt]\nEnabled=1\nZlibInflateOpt=1\nTerrainLookupOpt=1\nTransportRouteOpt=1\nLowPowerPacer=1\nSoundCull=1\n"));
    Require(plan.Files.All(f => !f.Path.StartsWith(Path.GetDirectoryName(exe)!, StringComparison.OrdinalIgnoreCase)));
    var compatible = planner.Build(profile with { BinauralAudio = true, BinauralLateHeadTracking = false }, inventory, managed);
    Require(Encoding.UTF8.GetString(compatible.Files.Single(f => f.Path == ini.Path).Content).Contains("SoundCull=0"));
    var originals = new OriginalsStore(Path.Combine(root, "cpu-opt/originals"));
    originals.Apply(plan);
    var log = Path.Combine(cpuOptDir, "DcsCpuOpt.log");
    AtomicFile.WriteText(log, "native log");
    originals.Apply(planner.Build(new VrProfile { Desktop = true, EngineOptimizations = true }, inventory, managed));
    Require(!File.Exists(Path.Combine(cpuOptDir, "dcs_cpu_opt.dll")) && !File.Exists(log) && !File.Exists(ini.Path),
        "reapplying with the options off removes their files, so the next launch cannot use the stale options");
    originals.Apply(plan);
    Require(originals.RestoreOriginals().Complete && !File.Exists(ini.Path));
    Make("cpu-opt/saved/DCS/Scripts/Hooks/DcsCpuOpt.lua", "-- standalone mod");
    Throws<InvalidDataException>(() => planner.Build(profile, inventory, managed));
});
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
Test("The prefetch fix is an engine optimization: nothing in DCS's bin without DLSS 5, and a 0.5.4 profile's dxgi.dll and dxgi2.dll go in the next apply", () =>
{
    foreach (var (name, userDxgi, desktop) in new[] { ("clean", (string?)null, false), ("reshade", "user's ReShade", true) })
    {
        var dir = "prefetch-move/" + name;
        var exe = Make(dir + "/game/bin/DCS.exe", "fixture"); var options = Make(dir + "/sg/DCS/Config/options.lua", Lua);
        var runtime = Make(dir + "/runtime.json", "{\"runtime\":{\"library_path\":\"runtime.dll\"}}"); Make(dir + "/runtime.dll", "fixture");
        var components = Path.GetDirectoryName(Make(dir + "/components/dcsqvcull/DcsQvCull.dll", "loader"))!;
        Make(dir + "/components/dcsqvcull/DcsQvCullPayload.dll", "payload"); Make(dir + "/components/dcsqvcull/DcsQvCull.lua", "-- hook");
        var bin = Path.GetDirectoryName(Path.GetFullPath(exe))!; var dxgi = Path.Combine(bin, "dxgi.dll"); var dxgi2 = Path.Combine(bin, "dxgi2.dll");
        var oldIni = Path.Combine(bin, "DcsControlPrefetchFix.ini"); var oldLog = Path.Combine(bin, "DcsVrPrefetchFix.log");
        if (userDxgi is not null) File.WriteAllText(dxgi, userDxgi);
        var inventory = new InventorySnapshot { DcsExecutable = exe, OptionsPath = options, PimaxRuntime = runtime };
        var store = new OriginalsStore(Path.Combine(root, "originals/" + dir));
        // What 0.5.4 applied for CPU Boost with the prefetch fix and no Cheeky: the loader alone, the fix and its settings.
        FileMutation Old(string path, string content, IReadOnlyList<string>? logs = null) => new(path, File.Exists(path) ? Hashing.FileSha256(path) : null, Encoding.UTF8.GetBytes(content), "0.5.4", RuntimeLogs: logs, Root: bin);
        store.Apply(new("boost", "0.5.4", [Old(dxgi, "focus loader"), Old(dxgi2, "prefetch fix", [oldLog]), Old(oldIni, "[PrefetchFix]\nMode=skip\n")],
            new Dictionary<string, string> { ["DCSVR_PREFETCH_MODE"] = "skip" }, exe));
        File.WriteAllText(oldLog, "2026-10-10 20:00:00 calls/s=1000 skipped=99.0% pointers=1 imports=40 lookups=0 faults=0");
        Require(File.ReadAllText(dxgi) == "focus loader" && File.Exists(dxgi2));
        // 0.5.5: CPU Boost with Engine Optimizations and the fix on Skip writes nothing in bin and no prefetch variable.
        var profile = new VrProfile { QuadViews = QuadProvider.None, CpuBoost = true, EngineOptimizations = true, BoostPrefetch = PrefetchFix.Skip, Desktop = desktop };
        var planner = new DeploymentPlanner(new(null, null, null, EngineDirectory: components));
        var plan = planner.Build(profile, inventory, Path.Combine(root, dir + "/managed"));
        Require(plan.Files.All(f => !f.Path.StartsWith(bin + Path.DirectorySeparatorChar, StringComparison.OrdinalIgnoreCase)), "Nothing in DCS's bin: " + string.Join(", ", plan.Files.Select(f => f.Path)));
        Require(plan.LaunchEnvironment.Keys.All(k => !k.StartsWith("DCSVR_PREFETCH", StringComparison.OrdinalIgnoreCase)));
        Require(!LaunchSafety.ProfileFolders(profile, inventory).Contains(bin, StringComparer.OrdinalIgnoreCase), "The DCS install folder is not needed");
        // The normal apply takes the old files out (the user's own dxgi.dll comes back) and writes [Prefetch] in the same step.
        var applied = store.Apply(plan);
        Require(!File.Exists(dxgi2) && !File.Exists(oldIni) && !File.Exists(oldLog), "dxgi2.dll, its settings and its log are gone");
        Require(userDxgi is null ? !File.Exists(dxgi) : File.ReadAllText(dxgi) == userDxgi, "dxgi.dll removed, or the user's own put back");
        Require(applied.PutBack.Count >= 3 && applied.ReplacedForeign.Count == 0, "Put back: " + string.Join(", ", applied.PutBack));
        var module = Path.Combine(Path.GetDirectoryName(Path.GetDirectoryName(Path.GetFullPath(options)))!, "Scripts", "DcsQvCull");
        var ini = File.ReadAllText(Path.Combine(module, "DcsQvCull.ini")).ReplaceLineEndings("\n");
        Require(ini.Contains("[Prefetch]\n") && ini.Contains("\nMode=skip\n") && !ini.Contains("WindowMs="), ini); // the window: the module's 5000 ms default
        Require(store.Status().Files.All(f => !f.Path.StartsWith(bin + Path.DirectorySeparatorChar, StringComparison.OrdinalIgnoreCase)), "The DCS install is no longer recorded as changed");
        // Off writes Mode=off; CPU Boost without Engine Optimizations has no prefetch fix and writes nothing at all for it.
        Require(ConfigurationWriters.DcsQvCull(profile with { BoostPrefetch = PrefetchFix.Off }).Contains("\nMode=off"));
        Require(planner.Build(profile with { EngineOptimizations = false }, inventory, Path.Combine(root, dir + "/managed-noengine")).Files.All(f => !f.Path.Contains("DcsQvCull") && !f.Path.StartsWith(bin + Path.DirectorySeparatorChar, StringComparison.OrdinalIgnoreCase)));
        Require(store.RestoreOriginals().Complete && !Directory.Exists(module) && (userDxgi is null ? !File.Exists(dxgi) : File.ReadAllText(dxgi) == userDxgi));
    }
});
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
    // Without a gaze (fixed focus or no Quad Views off the Pimax runtime, off) the layer is not installed and the profile says why.
    Require(!planner.Build(on with { PupilShift = false }, inventory, Path.Combine(root, "pupil/managed-off")).Files.Any(f => f.Path.Contains("pupilshift")));
    foreach (var off in new[] { on with { Gaze = GazeMode.Fixed, Runtime = RuntimeKind.SboysSteamVr }, on with { QuadViews = QuadProvider.None, Runtime = RuntimeKind.SboysSteamVr }, on with { Desktop = true } })
        Require(!off.UsesPupilShift && !off.UsesPerceptionLayer, "no gaze: no layer");
    Require(ProfileValidation.Validate(on with { Gaze = GazeMode.Fixed, Runtime = RuntimeKind.SboysSteamVr }).Any(i => i.Code == "pupil-gaze" && i.Severity == IssueSeverity.Warning));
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
Test("GPU detection counts only the graphics cards present now, not a removed one Windows still lists", () =>
{
    // A fake display class: the NVIDIA card this PC had before (its subkey stays), the AMD card now, a virtual display.
    var keyPath = @"Software\DcsControlTests\display-" + Guid.NewGuid().ToString("N");
    using (var display = Microsoft.Win32.Registry.CurrentUser.CreateSubKey(keyPath))
        try
        {
            void Adapter(string sub, string name, string device) { using var k = display.CreateSubKey(sub); k.SetValue("DriverDesc", name); k.SetValue("MatchingDeviceId", device); k.SetValue("DriverVersion", "1.0"); }
            Adapter("0000", "NVIDIA GeForce RTX 3080", @"pci\ven_10de&dev_2206");
            Adapter("0001", "AMD Radeon RX 7900 XTX", @"pci\ven_1002&dev_744c");
            Adapter("0002", "Parsec Virtual Display Adapter", @"root\parsecvda");
            using (display.CreateSubKey("Properties")) { }
            var present = GpuInfo.ReadAdapters(display, new HashSet<string>(["0001", "0002"]));
            Require(present is [{ Name: "AMD Radeon RX 7900 XTX", Vendor: "AMD" }] && EngineOptimizations.AmdOnly(present), "the removed NVIDIA card does not count: " + string.Join(", ", present));
            var unknown = GpuInfo.ReadAdapters(display, null);
            Require(unknown.Count == 2 && !EngineOptimizations.AmdOnly(unknown), "presence unknown: every real adapter counts, as before");
            Require(GpuInfo.ReadAdapters(null, null).Count == 0, "no display class");
        }
        finally { Microsoft.Win32.Registry.CurrentUser.DeleteSubKeyTree(keyPath, false); }
});
Test("Other environments: AMD/Intel graphics, OpenBeta Saved Games, 3× at 72 Hz, small CPUs, short profile names", () =>
{
    // NVIDIA-only processing on an AMD or Intel card is refused with what to choose instead; FidelityFX is fine.
    var previous = GpuInfo.Adapters;
    try
    {
        GpuInfo.Adapters = () => [new("AMD Radeon RX 7900 XTX", "AMD", "31.0")];
        var issues = ProfileValidation.Validate(new VrProfile { QuadViews = QuadProvider.QuadViewsFoveated, NeuralRendering = true, NeuralRuntimePath = @"C:\x\nvngx_dlssnr.dll", FrameGen = FrameGeneration.Nvidia });
        Require(issues.Any(i => i.Code == "dlss-gpu" && i.Message.Contains("AMD Radeon")) && issues.Any(i => i.Code == "framegen-gpu" && i.Message.Contains("FidelityFX")));
        Require(!ProfileValidation.Validate(new VrProfile { FrameGen = FrameGeneration.FidelityFx }).Any(i => i.Code.EndsWith("-gpu")), "FidelityFX runs anywhere");
        Require(!ProfileValidation.Validate(new VrProfile { Desktop = true, FrameGen = FrameGeneration.Nvidia }).Any(i => i.Code.EndsWith("-gpu")), "Optimizations only runs none of it");
        GpuInfo.Adapters = () => [];
        Require(!ProfileValidation.Validate(new VrProfile { FrameGen = FrameGeneration.Nvidia }).Any(i => i.Code.EndsWith("-gpu")), "unknown adapters block nothing");
        GpuInfo.Adapters = () => [new("NVIDIA GeForce GTX 1080 Ti", "NVIDIA", "32.0")];
        Require(!GpuInfo.HasNvidiaRtx && GpuInfo.IsNvidiaRtx(new("NVIDIA RTX A4000", "NVIDIA", null)) && !GpuInfo.IsNvidiaRtx(new("Intel Arc A770", "Intel", null)));
        // GitHub #33: a compatibility-patched DLSS 5 runtime on an RTX 50 card gets one info line; never on RTX 20-40.
        GpuInfo.Adapters = () => [new("NVIDIA GeForce RTX 5070 Ti", "NVIDIA", "32.0")];
        Require(GpuInfo.PatchedRuntimeNote(true) == "Patched copy for RTX 20-40 cards. Your RTX 50 runs NVIDIA's original file." && GpuInfo.PatchedRuntimeNote(false) is null, "RTX 50 note");
        GpuInfo.Adapters = () => [new("NVIDIA GeForce RTX 4090", "NVIDIA", "32.0")];
        Require(GpuInfo.PatchedRuntimeNote(true) is null, "RTX 40 needs the patch: no note");
        // NVIDIA's original file on RTX 20-40 only: DLSS 5 will not apply, said where the saved copy is shown.
        Require(GpuInfo.RuntimeNote(false) is { } original && original.Contains("only on RTX 50") && original.Contains("RTX 4090") && GpuInfo.RuntimeNote(true) is null, "RTX 40 original note");
        GpuInfo.Adapters = () => [new("NVIDIA RTX A4000", "NVIDIA", "32.0")];
        Require(GpuInfo.RuntimeNote(false) is null, "a workstation card is not judged by name");
        GpuInfo.Adapters = () => [new("NVIDIA GeForce RTX 5070 Ti", "NVIDIA", "32.0")];
        Require(GpuInfo.RuntimeNote(false) is null && GpuInfo.RuntimeNote(true) == GpuInfo.PatchedRuntimeNote(true), "RTX 50: only the patched note");
        GpuInfo.Adapters = () => [new("NVIDIA GeForce RTX 4090", "NVIDIA", "32.0")];
        GpuInfo.Adapters = () => [new("NVIDIA GeForce RTX 5090", "NVIDIA", "32.0"), new("NVIDIA GeForce RTX 3060", "NVIDIA", "32.0")];
        Require(GpuInfo.PatchedRuntimeNote(true) is null, "an older RTX card next to it: no note");
        GpuInfo.Adapters = () => [];
        Require(GpuInfo.PatchedRuntimeNote(true) is null, "unknown adapters: no note");
    }
    finally { GpuInfo.Adapters = previous; }
    // The Saved Games folder DCS uses comes from dcs_variant.txt.
    Make("variant/openbeta/dcs_variant.txt", "openbeta\r\n"); Make("variant/stable/bin/DCS.exe", "fixture");
    Require(WindowsInventory.DcsVariantFolder(Path.Combine(root, "variant/openbeta")) == "DCS.openbeta" && WindowsInventory.DcsVariantFolder(Path.Combine(root, "variant/stable")) is null && WindowsInventory.DcsVariantFolder(null) is null);
    // 3× at 72 Hz asks DCS for no less than its minimum.
    Require(FramePacing.RequestedCap(new() { FpsLimit = FpsLimitMode.MatchRefresh, HeadsetRefreshHz = 72, FrameGen = FrameGeneration.Nvidia, FrameGenFactor = 3 }) == 30);
    // A small CPU: background apps never land on DCS's render cores, the headset services are not squeezed.
    var small = CpuTopology.LimitToSystem(new CpuTopology(CoreRankingSource.DcsLog, "4 cores", 8, [0, 1, 2, 3], [4, 5], [3, 6, 7]), 1, 0xFF, 8);
    Require(small.HasRanking && !small.BackgroundCores.Contains(3) && small.VrRuntimeCores.Count == 0, "small CPU");
    // ... and the plan says they stay, instead of listing them for "Common cores (none)" (the helper moves none of them).
    var smallPlan = BoostPlanner.Compose(new VrProfile { CpuBoost = true }, small, BoostFixture());
    Require(!smallPlan.Processes.Any(p => p.Category == "VR runtime") && smallPlan.Notes.Any(n => n.StartsWith("Headset services stay on every CPU", StringComparison.Ordinal)), "small CPU plan");
    // A missing runtime names the route's own software: SteamVR cannot fix the Pimax route, nor Pimax Play the Sboys one.
    Require(HeadsetRoute.RuntimeMissing(RuntimeKind.Pimax).Contains("Pimax Play") && !HeadsetRoute.RuntimeMissing(RuntimeKind.Pimax).Contains("SteamVR") && HeadsetRoute.RuntimeMissing(RuntimeKind.Pimax).Contains("Optimizations only")
        && HeadsetRoute.RuntimeMissing(RuntimeKind.SboysSteamVr).Contains("SteamVR") && !HeadsetRoute.RuntimeMissing(RuntimeKind.SboysSteamVr).Contains("Pimax"), "runtime missing per route");
    // An 8.3 short name of the profile folder is removed from the diagnostic package too.
    Require(!Diagnostics.Redactor("Giuseppe", @"C:\Users\Giuseppe", "PC-01")(@"TEMP=C:\Users\GIUSEP~1\AppData\Local\Temp").Contains("GIUSEP"));
    // A PC named after its user becomes <pc>, not "<user>-PC" (GitHub #31).
    var namedPc = Diagnostics.Redactor("John", @"C:\Users\John", "JOHN-PC")("COMPUTERNAME=JOHN-PC USERNAME=John");
    Require(namedPc == "COMPUTERNAME=<pc> USERNAME=<user>", namedPc);
});
Test("Another program's dxgi.dll in DCS's bin is reported before Launch sets it aside; ours never is", () =>
{
    var distribution = Path.Combine(root, "dxgi/distribution");
    Make("dxgi/distribution/components/cheeky/dxgi.dll", "our loader");
    var service = new ControlService(distribution, Path.Combine(root, "dxgi/state"));
    var exe = Make("dxgi/game/bin/DCS.exe", "fixture");
    var inventory = new InventorySnapshot { DcsExecutable = exe };
    var dlss = new VrProfile { NeuralRendering = true, QuadViews = QuadProvider.QuadViewsFoveated };
    Require(service.ForeignDxgi(dlss, inventory) is null, "no dxgi.dll");
    Make("dxgi/game/bin/dxgi.dll", "ReShade bytes");
    Require(service.ForeignDxgi(dlss, inventory) is { Name: "another program" } found && found.Path.EndsWith("dxgi.dll"), "a foreign one");
    Require(service.ForeignDxgi(new VrProfile { QuadViews = QuadProvider.PimaxNative }, inventory) is null, "no loader needed, nothing to say");
    // Kept working: the pilot's own file is chained after the DLSS 5 loader as dxgi2.dll; never when off, and never over
    // another program's dxgi2.dll.
    Require(service.ChainedDxgi(dlss, inventory) is { } chained && Encoding.UTF8.GetString(chained) == "ReShade bytes", "chained");
    Require(service.ChainedDxgi(dlss with { KeepOtherDxgi = false }, inventory) is null, "set aside instead");
    Make("dxgi/game/bin/dxgi2.dll", "someone else's chained mod");
    Require(service.ChainedDxgi(dlss, inventory) is null, "another program's dxgi2.dll stays");
    File.Delete(Path.Combine(root, "dxgi/game/bin/dxgi2.dll"));
    Make("dxgi/game/bin/dxgi.dll", "our loader");
    Require(service.ForeignDxgi(dlss, inventory) is null, "our own loader");
});
Test("Writes survive a file held for a moment, keep read-only files read-only, and a protected folder is a warning Launch resolves", () =>
{
    // options.lua made read-only by the pilot: replaced, and still read-only.
    var file = Make("resilience/Config/options.lua", "old");
    File.SetAttributes(file, File.GetAttributes(file) | FileAttributes.ReadOnly);
    AtomicFile.WriteText(file, "new");
    Require(File.ReadAllText(file) == "new" && File.GetAttributes(file).HasFlag(FileAttributes.ReadOnly), "read-only kept");
    File.SetAttributes(file, FileAttributes.Normal);
    // Another program holding the file (an antivirus scan) for a moment: the write waits for it.
    var held = new FileStream(file, FileMode.Open, FileAccess.Read, FileShare.Read);
    var release = Task.Run(async () => { await Task.Delay(300); held.Dispose(); });
    AtomicFile.WriteText(file, "after the scan");
    release.Wait();
    Require(File.ReadAllText(file) == "after the scan", "retried until released");
    var tries = 0;
    Throws<UnauthorizedAccessException>(() => AtomicFile.Retry(() => { tries++; throw new UnauthorizedAccessException(); }));
    Require(tries == 8, "a real permission problem fails after the last try");
    // Folders that do not exist are left to their own checks; writable ones are not reported.
    Require(LaunchSafety.UnwritableFolders([Path.Combine(root, "resilience/Config"), Path.Combine(root, "no-such-folder")]).Count == 0);
    var exe = Make("resilience/game/bin/DCS.exe", "fixture");
    var inventory = new InventorySnapshot { DcsExecutable = exe, OptionsPath = file };
    Require(!ProfileValidation.Validate(new VrProfile(), inventory).Any(i => i.Code == "write-access"), "writable folders raise nothing");
    Require(LaunchSafety.WriteAccessAdvice.Contains("Grant access") && LaunchSafety.WriteAdvice().StartsWith(LaunchSafety.WriteAccessAdvice));
});
Test("Diagnostics explains DLSS 5 on the focus area from the last session of Cheeky's log", () =>
{
    const string start = "22:29:05.544 [T16224] Cheeky 0.5.3 Standalone initializing; runtime remains resident until game exit";
    const string init = "22:29:30.000 [T1] DLSS-NR 310.8 feature-18 runtime initialized";
    const string periphery = "22:30:14.011 [T10000] DCS quad focus: reject handle=0x247330A4030 count=2048 reason=no-proof matches=0 exact=0 copy=0 size_route=output-not-focus-size ngx=(0,0 816x804) resource=0x248068BB780";
    const string detail = "22:30:14.012 [T10000] DCS quad focus: detail handle=0x247330A4030 focusL=(0,0 1520x1480 arr=0 flags=0x7 res=0x1 chain=0x2 size=differ) focusR=(0,0 1520x1480 arr=1 flags=0x7 res=0x1 chain=0x2 size=differ) copy_edges=0 submitted_copies=0";
    const string accepted = "22:30:15.000 [T10000] DCS quad focus: mapped focus accepted handle=0x1 resource=0x2 route=size-bijection output=(0,0 1520x1480) census=focus2/peripheral2/other0";
    var applied = Diagnostics.DiagnoseDlssFocus([start, init, periphery, detail, accepted]);
    Require(applied.State == "applied" && applied.Accepted == 1 && applied.Rejected == 1 && applied.Version == "310.8" && applied.Explanation!.Contains("peripheral"), "peripheral rejections are normal");
    // An earlier session's acceptance does not count for the last one.
    var notApplied = Diagnostics.DiagnoseDlssFocus([start, accepted, start, init, periphery, detail, periphery]);
    Require(notApplied.State == "not-applied" && notApplied.Reason == "no-proof/output-not-focus-size" && notApplied.Rejected == 2 && notApplied.DlssSize == "816x804" && notApplied.FocusSize == "1520x1480");
    Require(notApplied.Explanation!.Contains("816×804") && notApplied.Explanation.Contains("1520×1480"), notApplied.Explanation);
    Require(Diagnostics.DiagnoseDlssFocus([start, init]).State == "no-dlss");
    Require(Diagnostics.DiagnoseDlssFocus(["x DCS quad focus: reject handle=0x1 count=1 reason=snapshot-unavailable layer_module=missing abi_compatible=0"]).Reason == "snapshot-unavailable");
    Require(Diagnostics.DiagnoseDlssFocus(Path.Combine(root, "no-dcs-bin")).State == "no-session");
});
Test("The diagnostic package collects DCS, component and headset logs as text, with the user and PC names removed", () =>
{
    var saved = Path.Combine(root, "diag/Saved Games/DCS"); var bin = Path.Combine(root, "diag/game/bin");
    var options = Make("diag/Saved Games/DCS/Config/options.lua", "options = { graphics = { } }");
    Make("diag/Saved Games/DCS/Logs/dcs.log", "=== Log opened by " + Environment.UserName + " on " + Environment.MachineName + " at " + Environment.GetFolderPath(Environment.SpecialFolder.UserProfile) + "\\Saved Games, contact someone@example.com");
    Make("diag/Saved Games/DCS/Scripts/Hooks/DcsQvCull.lua", "-- hook");
    var exe = Make("diag/game/bin/DCS.exe", "fixture");
    Make("diag/game/bin/CheekyFoveatedDLSS/CheekyFoveatedDLSS-Standalone.log", "Cheeky log");
    Make("diag/game/bin/CheekyFoveatedDLSS/nvngx_dlssnr.dll", "binary");
    var managed = Path.Combine(root, "diag/managed/profiles/p1");
    Make("diag/managed/profiles/p1/ofxr/ofxr-bridge-flight-1.log", "ofxr");
    Make("diag/managed/profiles/p1/ofxr/ofxr-bridge-flight-1.prev.log", "ofxr earlier segment");
    Make("diag/managed/profiles/p1/ofxr/XR_APILAYER_x.dll", "binary");
    var local = Path.Combine(root, "diag/local");
    Make("diag/local/Pimax/runtime/pvr_srv_log_26-10-10-14-12-32.txt", "[26-11-21 12:10:04.942][ 2752][info][PSRV] build time:Nov  6 2026 20:19:38\n[26-11-21 12:10:04.942][ 2752][info][PSRV] version detail: id_0a61d106_20261106\n[26-11-21 12:10:39.040][ 9692][info][PSRV] added hid device:13476:64:0-Pimax Crystal Super\n" + new string('a', 10) + "rendering fps:(a:90.0,c:89.99)");
    Make("diag/Saved Games/DCS/Scripts/DcsQvCull/DcsQvCull.log", "16:24:12.223 payload: started\n16:30:01.100 hotkey: engine optimizations OFF\n16:30:01.101 hotkey: switch took 3.0 ms on the worker\n16:30:01.102 toggle: engine OFF; the 10 s before (engine ON): fps 61.0 (10 s)\n16:30:13.600 toggle: the 10 s after (engine OFF, 2 s settle): fps 44.0 (10 s) (fps -27.9%)\n");
    Make("diag/managed/profiles/p1/pupilshift/PupilShift.log", "10:00:00.000 settings: enabled=1\n16:31:00.000 hotkey: correction OFF\n");
    var headsetState = Path.Combine(root, "diag/state"); Directory.CreateDirectory(headsetState);
    var firstSeen = HeadsetRuntime.Read("2.0.5.376", @"C:\Program Files\Pimax\Runtime\PiOpenXR_64.json", Path.Combine(local, "Pimax/runtime"), headsetState);
    Require(firstSeen is { RuntimeBuild: "Nov 6 2026 20:19:38", RuntimeId: "id_0a61d106_20261106", Headset: "Pimax Crystal Super", OpenXrRuntime: "PiOpenXR_64.json", Changed: false } && firstSeen.Line.Contains("Pimax Play 2.0.5.376"), firstSeen.Line);
    HeadsetRuntime.RememberFlight(firstSeen with { PimaxPlay = "2.0.4.100", RuntimeBuild = "Oct 1 2026 10:00:00" }, headsetState);
    // Written like the app's other state (AtomicFile): one file, no temporary one left beside it.
    Require(Directory.GetFiles(headsetState).Length == 1 && !Directory.GetFiles(headsetState).Any(f => f.Contains(".tmp", StringComparison.OrdinalIgnoreCase)), "the headset record is written atomically: " + string.Join(", ", Directory.GetFiles(headsetState).Select(Path.GetFileName)));
    var headsetNow = HeadsetRuntime.Read("2.0.5.376", null, Path.Combine(local, "Pimax/runtime"), headsetState);
    Require(headsetNow.Changed && headsetNow.Line.Contains("CHANGED since the last flight (was Pimax Play 2.0.4.100, runtime built Oct 1 2026 10:00:00)"), headsetNow.Line);
    Require(!(headsetNow with { PreviousPimaxPlay = "2.0.5.376", PreviousRuntimeBuild = null }).Changed, "an unknown earlier build is no change");
    // The Quest 3 VD route: Pimax's server log (an earlier Pimax session) and Pimax Play's version are not this flight's.
    var onVd = HeadsetRuntime.Read("2.0.5.376", @"C:\Program Files\Virtual Desktop Streamer\OpenXR\virtualdesktop-openxr.json", Path.Combine(local, "Pimax/runtime"), headsetState, RuntimeKind.VirtualDesktop);
    Require(onVd is { PimaxPlay: null, RuntimeBuild: null, Headset: null, Changed: false } && !onVd.Line.Contains("Pimax"), "VD route: nothing of Pimax's read: " + onVd.Line);
    // regress-07: the first hid device the Pimax server adds can be another vendor's (a Razer headset, VID 5426): the
    // headset is the Pimax one (VID 13476), and none without one.
    const string razer = "[26-11-22 09:00:01.000][ 9692][info][PSRV] added hid device:5426:1316:0-Razer Freyja\n";
    Require(HeadsetRuntime.ParseServerLog(razer + "[26-11-22 09:00:01.100][ 9692][info][PSRV] added hid device:13476:64:0-Pimax Crystal Super\n").Headset == "Pimax Crystal Super",
        "headset: a non-Pimax hid device first -> the Pimax one is named");
    Require(HeadsetRuntime.ParseServerLog(razer).Headset is null, "headset: only a non-Pimax hid device -> no headset name");
    Make("diag/local/Pimax/runtime/pvr_srv_log_26-10-09-14-12-32.txt", "older");
    File.SetLastWriteTimeUtc(Path.Combine(local, "Pimax/runtime/pvr_srv_log_26-10-09-14-12-32.txt"), DateTime.UtcNow.AddDays(-1));
    var zip = Path.Combine(root, "diag/package.zip");
    var entries = Diagnostics.CreatePackage(new(null, managed, options, exe, RuntimeKind.Pimax, local, Path.Combine(root, "diag/roaming")), "{\"report\":1}", zip, headsetNow);
    using var archive = System.IO.Compression.ZipFile.OpenRead(zip);
    var names = archive.Entries.Select(e => e.FullName).ToHashSet();
    foreach (var name in new[] { "report.json", "dcs/Logs/dcs.log", "dcs/Config/options.lua", "dcs/Scripts/Hooks.txt", "dcs/bin/CheekyFoveatedDLSS/CheekyFoveatedDLSS-Standalone.log", "dcs/bin/modules.txt",
        "dcs-control/applied-profile/ofxr/ofxr-bridge-flight-1.log", "dcs-control/applied-profile/ofxr/ofxr-bridge-flight-1.prev.log", "pimax/runtime/pvr_srv_log_26-10-10-14-12-32.txt", "openxr.txt", "system.txt", "README.txt" })
        Require(names.Contains(name), "missing " + name);
    Require(!names.Any(n => n.EndsWith(".dll")) && !names.Contains("pimax/runtime/pvr_srv_log_26-10-09-14-12-32.txt"), "text only, newest runtime log");
    // The Quest 3 VD route: Pimax's logs on this PC come from other sessions, so none goes into the package.
    var vdZip = zip + ".vd.zip";
    Diagnostics.CreatePackage(new(null, managed, options, exe, RuntimeKind.VirtualDesktop, local, Path.Combine(root, "diag/roaming")), "{\"report\":1}", vdZip, headsetNow);
    using (var vdArchive = System.IO.Compression.ZipFile.OpenRead(vdZip))
        Require(!vdArchive.Entries.Any(e => e.FullName.StartsWith("pimax/", StringComparison.OrdinalIgnoreCase)) && vdArchive.Entries.Any(e => e.FullName == "dcs/Logs/dcs.log"), "VD route: no Pimax logs, the rest as on Pimax");
    string Read(string name) { using var reader = new StreamReader(archive.GetEntry(name)!.Open()); return reader.ReadToEnd(); }
    var summary = Read("summary.txt");
    Require(summary.Contains("CHANGED since the last flight") && summary.Contains("[DcsQvCull.log] 16:30:01.100 hotkey: engine optimizations OFF") && summary.Contains("(fps -27.9%)")
        && summary.Contains("[PupilShift.log] 16:31:00.000 hotkey: correction OFF") && !summary.Contains("switch took") && !summary.Contains("payload: started"), summary);
    var log = Read("dcs/Logs/dcs.log");
    Require(log.Contains("<user>") && log.Contains("<pc>") && log.Contains("<e-mail>") && !log.Contains(Environment.UserName, StringComparison.OrdinalIgnoreCase) && !log.Contains("someone@example.com"), log);
    Require(!Read("README.txt").Contains(Environment.UserName, StringComparison.OrdinalIgnoreCase) && entries.Count == archive.Entries.Count);
    // Every spelling of the profile folder, a profile folder named differently from the user, short and non-ASCII
    // names, and what Pimax's service logs carry.
    var redact = Diagnostics.Redactor("Nicolò", @"C:\Users\Al", "RIG-01");
    var text = redact(@"C:\Users\Al\Saved Games | C:\\Users\\Al\\x | C:/Users/Al/y | ""C:\\Users\\Al"" | pilot Nicolò and Nicol\u00F2 on RIG-01 | Algebra stays"
        + "\n[RequestReportSn]   token: ECT:[[[AAAABBBBCCCCDDDDEE]]] | SetAccountInfo: userId=12345, isValid=1 | Pimax Crystal Super, serial number: X999TEST000000000001 | Serial:X999TEST000000000001 | map X999TEST000000000001platMap");
    Require(!text.Contains(@"Users\Al") && !text.Contains(@"Users\\Al") && !text.Contains("Users/Al") && !text.Contains("Nicol") && !text.Contains("RIG-01") && text.Contains("Algebra stays"), text);
    Require(!text.Contains("AAAABBBBCC") && !text.Contains("12345") && !text.Contains("X999TEST") && text.Contains("token: <token>") && text.Contains("userId=<id>") && text.Contains("serial number: <serial>"), text);
    // Steam IDs, as Steam's API prints them into DCS's output; other long numbers stay.
    // (Built from parts: scripts/check-personal-data.ps1 refuses a Steam ID in the sources.)
    var steamId = "7656119" + "8000000001";
    var steam = redact($"SteamInternal_SetMinidumpSteamID:  Caching Steam ID:  {steamId} [API loaded no] | [U:1:39734273] | frame {steamId}2 | 1234567890123456");
    Require(!steam.Contains(steamId + " ") && !steam.Contains("39734273") && steam.Contains("Steam ID:  <steam id> [API") && steam.Contains("[U:1:<id>]") && steam.Contains(steamId + "2") && steam.Contains("1234567890123456"), steam);
    // A placeholder or short "serial" is removed at its label only, never from every number in every file; a real one
    // is removed where it stands as a token, not inside a longer number.
    var serials = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
    var learnt = Diagnostics.Redactor("pilot", @"C:\Users\pilot", "RIG-01", serials);
    var placeholder = learnt("serial: 000000 | sn=1234567 | frame 1000000 took 12345678 us | build 2.9.31.1234567");
    Require(serials.Count == 0 && placeholder.Contains("serial: <serial>") && placeholder.Contains("sn=<serial>") && placeholder.Contains("frame 1000000 took 12345678 us") && placeholder.Contains("2.9.31.1234567"), placeholder);
    var real = learnt("serial: 20230417 | seen 20230417 | id 920230417 | 202304170 | map 20230417platMap");
    Require(serials.SetEquals(["20230417"]) && real == "serial: <serial> | seen <serial> | id 920230417 | 202304170 | map <serial>platMap", real);
    // A serial that starts or ends with a letter is removed also where it touches a word; words and longer numbers stay.
    var glued = learnt("serial: PSX7TEST0042A | devPSX7TEST0042A | PSX7TEST0042Aplatmap | 9PSX7TEST0042A | Testing stays | test0042 stays");
    Require(glued == "serial: <serial> | dev<serial> | <serial>platmap | 9<serial> | Testing stays | test0042 stays", glued);
});
Test("The diagnostic package removes a headset serial everywhere, also where it is bare and was written before its label, and network addresses", () =>
{
    // Pimax: the serial is labelled only in Pimax's logs, which the package writes last; DCS's log (written first) has it bare.
    var options = Make("diag-serial/Saved Games/DCS/Config/options.lua", "options = { }");
    Make("diag-serial/Saved Games/DCS/Logs/dcs.log", "INFO VR: headset PSX7TEST00042 found\nconnected to 203.0.113.7:443 from 192.168.1.23, adapter 0A-1B-2C-3D-4E-5F\nDCS 2.9.31.12345, nvngx 3.7.10.0, ip 127.0.0.1");
    var exe = Make("diag-serial/game/bin/DCS.exe", "fixture");
    var local = Path.Combine(root, "diag-serial/local");
    Make("diag-serial/local/Pimax/PiService/Log/PiService__1.log", "device info: serial number: PSX7TEST00042");
    var zip = Path.Combine(root, "diag-serial/package.zip");
    Diagnostics.CreatePackage(new(null, null, options, exe, RuntimeKind.Pimax, local, Path.Combine(root, "diag-serial/roaming")), "{}", zip);
    string Read(string file, string name) { using var archive = System.IO.Compression.ZipFile.OpenRead(file); using var reader = new StreamReader(archive.GetEntry(name)!.Open()); return reader.ReadToEnd(); }
    var log = Read(zip, "dcs/Logs/dcs.log");
    Require(!log.Contains("PSX7TEST") && log.Contains("headset <serial> found"), "bare serial before its label: " + log);
    Require(!log.Contains("203.0.113.7") && !log.Contains("192.168.1.23") && !log.Contains("0A-1B-2C") && log.Contains("<ip>:443") && log.Contains("<mac>"), "addresses: " + log);
    Require(log.Contains("2.9.31.12345") && log.Contains("3.7.10.0") && log.Contains("127.0.0.1"), "versions and loopback stay: " + log);
    Require(!Read(zip, "pimax/PiService/PiService__1.log").Contains("PSX7TEST"), "labelled serial");
    // Cheeky's crash log in DCS's %TEMP% and its rolled copy: start and last part only, redacted like the others.
    var profile = Environment.GetFolderPath(Environment.SpecialFolder.UserProfile);
    Make("diag-serial/local/Temp/CheekyFoveatedDLSS_crash.log", "header pid 1 exe " + profile + @"\DCS.exe headset PSX7TEST00042" + "\n"
        + string.Concat(Enumerable.Repeat("HOOKDBG first-chance 0xC0000005 at 0x7FF600001000\n", 40000)) + "last line\n");
    Make("diag-serial/local/Temp/CheekyFoveatedDLSS_crash.prev.log", "older storm\n");
    var withCrash = Path.Combine(root, "diag-serial/crash.zip");
    var crashEntries = Diagnostics.CreatePackage(new(null, null, options, exe, RuntimeKind.Pimax, local, Path.Combine(root, "diag-serial/roaming")), "{}", withCrash);
    var crash = Read(withCrash, "temp/CheekyFoveatedDLSS_crash.log");
    Require(crash.StartsWith("header pid 1") && crash.TrimEnd().EndsWith("last line") && crash.Contains("bytes left out by the diagnostic package") && crash.Length < 1200 * 1024
        && !crash.Contains(profile, StringComparison.OrdinalIgnoreCase) && !crash.Contains("PSX7TEST") && crashEntries.Single(e => e.Name == "temp/CheekyFoveatedDLSS_crash.log").Truncated, "crash log: " + crash[..200]);
    Require(Read(withCrash, "temp/CheekyFoveatedDLSS_crash.prev.log").Contains("older storm"), "the rolled crash log");
    // SteamVR (Sboys route): the active HMD and the serial property name it without a serial label.
    var steamSettings = Make("diag-serial/steam/config/steamvr.vrsettings", "{ }");
    Make("diag-serial/steam/logs/vrserver.txt", "Tue Nov 03 2026 10:00:00.000 - Active HMD set to lighthouse.LHR-9F00TEST\nProp_SerialNumber_String = 'TESTCTRL0071'\nActive HMD set to null.Null Serial Number");
    Make("diag-serial/steam/logs/vrcompositor.txt", "HMD LHR-9F00TEST ready, controller TESTCTRL0071, Null Serial Number");
    var steamZip = Path.Combine(root, "diag-serial/steam.zip");
    Diagnostics.CreatePackage(new(null, null, options, exe, RuntimeKind.SboysSteamVr, local, null, steamSettings), "{}", steamZip);
    var compositor = Read(steamZip, "steamvr/logs/vrcompositor.txt");
    Require(!compositor.Contains("9F00TEST") && !compositor.Contains("TESTCTRL") && compositor.Contains("Null Serial Number"), "SteamVR serials without a serial label: " + compositor);
    Require(!Read(steamZip, "dcs/Logs/dcs.log").Contains("PSX7TEST"), "the Pimax log is read on the Sboys route too");
    // Address forms and look-alikes, one by one.
    var redact = Diagnostics.Redactor("Pilot", @"C:\Users\Pilot", "RIG-01");
    var text = redact("host=10.0.0.5 | \"address\": \"100.70.1.2\" | mac: 0a1b2c3d4e5f | aa:bb:cc:dd:ee:ff | version 10.1.2.3 | 1.2.3.4.5 | 10.0.26100.1 | 0.0.0.0 | 4.0.1.2 in modules");
    Require(!text.Contains("10.0.0.5") && !text.Contains("100.70.1.2") && !text.Contains("0a1b2c3d4e5f") && !text.Contains("aa:bb") && text.Contains("mac: <mac>"), text);
    Require(text.Contains("version 10.1.2.3") && text.Contains("1.2.3.4.5") && text.Contains("10.0.26100.1") && text.Contains("0.0.0.0") && text.Contains("4.0.1.2 in modules"), text);
});
Test("The Diagnostic report (and the CLI's diagnostic) has the user's folder and name removed, as the package has", () =>
{
    var profileFolder = Environment.GetFolderPath(Environment.SpecialFolder.UserProfile);
    var service = new ControlService(Path.Combine(root, "report-redaction/distribution"), Path.Combine(root, "report-redaction/state"));
    var output = Path.Combine(root, "report-redaction/report.json");
    var inventory = new InventorySnapshot { DcsExecutable = Path.Combine(root, "report-redaction/game/bin/DCS.exe"), OptionsPath = Path.Combine(profileFolder, @"Saved Games\DCS\Config\options.lua") };
    service.ExportDiagnostic(inventory, new VrProfile(), output);
    var json = File.ReadAllText(output);
    Require(json.Contains(@"C:\\Users\\<user>\\Saved Games", StringComparison.Ordinal) && !json.Contains(profileFolder.Replace("\\", "\\\\"), StringComparison.OrdinalIgnoreCase)
        && (Environment.UserName.Length < 3 || !json.Contains(Environment.UserName, StringComparison.OrdinalIgnoreCase)), json);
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
    foreach (var off in new[] { on with { Gaze = GazeMode.Fixed }, on with { QuadViews = QuadProvider.None }, on with { DepthBoost = false }, on with { Desktop = true } })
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
    Require(realistic.UsesDepthBoost && realistic.UsesFixationDepth && realistic.UsesEngineModule && !(realistic with { DepthBoost = false }).UsesEngineModule, "Depth boost installs the module");
    var perceptionOnly = ConfigurationWriters.DcsQvCull(realistic with { EngineOptimizations = false }).ReplaceLineEndings("\n");
    Require(perceptionOnly.Contains("PerceptionOnly=1\n") && perceptionOnly.Contains("FixationDepth=1\n") && perceptionOnly.Contains("CockpitTrueIpd=1\n")
        && perceptionOnly.Contains("CockpitTrueIpdOwnship=2\n") && !perceptionOnly.Contains("CockpitTrueIpdOverlayPath") && !perceptionOnly.Contains("CockpitTrueIpdToggle"), "Perception-only with the dual camera (overlay path cpu and no pause key: the module's defaults)");
    var withEngine = ConfigurationWriters.DcsQvCull(realistic with { EngineOptimizations = true, OwnAircraftTrueDepth = false }).ReplaceLineEndings("\n");
    Require(withEngine.Contains("PerceptionOnly=0\n") && withEngine.Contains("CockpitTrueIpd=1\n") && withEngine.Contains("CockpitTrueIpdOwnship=0\n"), "with the engine; own aircraft off");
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
Test("DcsQvCull.ini trim: the module reads the same values as from the old full template", () =>
{
    // The keys the old template wrote as constants, dropped from the ini (R107 F07), with the default the payload uses for
    // a missing key (ConfigurationWriters.DcsQvCullConstantTable; each checked against its read). Retired keys are not
    // read at all; a missing one is the same as the old constant 0. Developer mode writes them all again.
    var dropped = ConfigurationWriters.DcsQvCullConstants.ToDictionary(c => (c.Section, c.Key), c => c.Value);
    Require(dropped.Count == 198, "197 constant keys and SwapProbe: " + dropped.Count);
    // GetPrivateProfile* reads the first key of a name in the first section of a name; a repeat would be a bug in either.
    Dictionary<(string, string), string> Parse(string ini)
    {
        var keys = new Dictionary<(string, string), string>(); var section = ""; var sections = new HashSet<string>();
        foreach (var raw in ini.ReplaceLineEndings("\n").Split('\n'))
        {
            var line = raw.Trim();
            if (line.Length == 0 || line.StartsWith(';')) continue;
            if (line.StartsWith('[')) { section = line[1..line.IndexOf(']')]; Require(sections.Add(section), "section twice: " + section); continue; }
            var eq = line.IndexOf('='); Require(eq > 0, "not a key: " + line);
            Require(keys.TryAdd((section, line[..eq]), line[(eq + 1)..]), "key twice: [" + section + "] " + line[..eq]);
        }
        return keys;
    }
    var qv = new VrProfile { QuadViews = QuadProvider.PimaxNative, Gaze = GazeMode.EyeTracked, EngineOptimizations = true };
    var profiles = new (string Name, VrProfile Profile)[]
    {
        ("Optimizations only", new VrProfile { EngineOptimizations = true }),
        ("VR stereo, tuned", new VrProfile { EngineOptimizations = true, EngineDiagnosticHooks = true, EngineBeeps = false, EngineShaderTimeCache = false, EngineTimerRefreshUs = 500, EngineToggleKey = "Off", BoostPrefetch = PrefetchFix.Observe, EngineShadowInstancing = false, EngineGBufferRecorder = false }),
        ("QV + FG + DLSS 5", qv with { FrameGen = FrameGeneration.Nvidia, NeuralRendering = true, FarDepth = true }),
        ("Depth boost alone", qv with { EngineOptimizations = false, DepthBoost = true }),
        ("Depth boost with the engine, own aircraft off", qv with { DepthBoost = true, OwnAircraftTrueDepth = false, FrameGen = FrameGeneration.FidelityFx }),
        ("Visual realism on", qv with { ColorMode = ColorMode.Enhanced, ColorModeKey = "120:6", NightVision = true, Glare = true, GazeDof = true, GVision = true, GVisionMode = GVisionMode.Full }),
        ("Sharp HUD", qv with { DepthBoost = true, FrameGen = FrameGeneration.Nvidia, FrameGenHudSymbology = true, FarDepth = true }),
        ("Developer mode", qv with { EngineDevMode = true, EngineDevPayloadPath = @"D:\dev\payload.dll", EngineDevIniPath = @"D:\dev\dev.ini" }),
        ("Developer mode with Visual realism", qv with { EngineDevMode = true, EngineDevPayloadPath = @"D:\dev\payload.dll", ColorMode = ColorMode.Fix, GazeDof = true }),
        ("Developer mode set, Engine Optimizations off", qv with { EngineOptimizations = false, DepthBoost = true, EngineDevMode = true }),
    };
    foreach (var (name, profile) in profiles)
    {
        var oldText = OldDcsQvCullTemplate.Ini(profile); var newText = ConfigurationWriters.DcsQvCull(profile);
        var old = Parse(oldText); var now = Parse(newText);
        foreach (var ((section, key), value) in old)
        {
            if (now.TryGetValue((section, key), out var kept)) { Require(kept == value, $"{name}: [{section}] {key}={kept}, was {value}"); continue; }
            Require(dropped.TryGetValue((section, key), out var dflt), $"{name}: [{section}] {key} dropped but not a default-equal key");
            Require(value == dflt, $"{name}: [{section}] {key} was {value}, the module's default is {dflt}");
        }
        Require(now.Keys.All(old.ContainsKey), name + ": a key the old template did not write: " + string.Join(", ", now.Keys.Where(k => !old.ContainsKey(k))));
        if (profile is { EngineOptimizations: true, EngineDevMode: true })
        {
            // A payload built elsewhere may be older than the vendored defaults: every constant is written, as the defaults.
            Require(dropped.All(d => now.TryGetValue(d.Key, out var written) && written == d.Value), name + ": constants missing or not the defaults: " + string.Join(", ", dropped.Where(d => now.GetValueOrDefault(d.Key) != d.Value).Select(d => d.Key)));
            Require(old.Keys.All(now.ContainsKey), name + ": every key of the old full file");
            continue;
        }
        Require(dropped.Keys.All(k => !now.ContainsKey(k)), name + ": a constant key is still written: " + string.Join(", ", dropped.Keys.Where(now.ContainsKey)));
        Require(newText.Length < oldText.Length / 2, $"{name}: {newText.Length} of {oldText.Length} characters");
    }
});
Test("Visual realism: all off writes the ini as before; each mode, the key and [VrFx] write their keys; the module for a visual feature alone", () =>
{
    var vr = new VrProfile { QuadViews = QuadProvider.PimaxNative, Gaze = GazeMode.EyeTracked };
    string Ini(VrProfile p) => ConfigurationWriters.DcsQvCull(p).ReplaceLineEndings("\n");
    // Everything off (or unable to run): [Color] exactly as before Visual realism, no new section, and no value leaks in.
    foreach (var off in new[] { new VrProfile(), vr with { EngineOptimizations = true }, vr with { DepthBoost = true }, vr with { GazeDof = true, Gaze = GazeMode.Fixed, Runtime = RuntimeKind.SboysSteamVr },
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
    Require(!new VrProfile().UsesEngineModule && !(vr with { GazeDof = true, Gaze = GazeMode.Fixed, Runtime = RuntimeKind.SboysSteamVr }).UsesEngineModule, "nothing installed while everything is off");
    // A fixed focus on the Pimax runtime: the layer reads the OpenXR eye gaze, so eye-focus blur runs and publishes it.
    Require((vr with { GazeDof = true, Gaze = GazeMode.Fixed }).UsesGazeDof && ConfigurationWriters.PupilShift(vr with { GazeDof = true, Gaze = GazeMode.Fixed }).Contains("QuadViewsFixedFocus=1")
        && !ConfigurationWriters.PupilShift(vr with { GazeDof = true }).Contains("QuadViewsFixedFocus"), "eye-focus blur with the layer's own gaze under a fixed focus");
    // Fix: Mode=1 and both modes' values (the module's defaults); the tuning curve, developer probes and [VrFx] are not written.
    var fix = Ini(vr with { ColorMode = ColorMode.Fix });
    Require(fix.Contains("\n[Color]\nMode=1\nModeKey=0:0\n\n; Color modes"), "Fix: [Color]");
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
        && gIni.Contains("\n[Color]\nModeKey=0:0\n\n; Gaze DoF"), "G vision alone");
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
    foreach (var p in new[] { vr with { PupilShift = true }, vr with { DepthBoost = true }, vr with { DepthBoost = true, GVision = true, GVisionUseGaze = false }, vr with { PupilShift = true, GazeDof = true, Gaze = GazeMode.Fixed, Runtime = RuntimeKind.SboysSteamVr } })
        Require(!p.UsesGazePublish && !Pupil(p).Contains("PublishGaze") && Pupil(p) == Pupil(p with { GazeDof = false, GVision = false }), "no PublishGaze line while no gaze is needed");
    foreach (var p in new[] { vr with { GazeDof = true }, vr with { GVision = true }, vr with { DepthBoost = true, GazeDof = true }, vr with { PupilShift = true, GVision = true } })
        Require(p.UsesGazePublish && p.UsesPerceptionLayer && Pupil(p).Contains("SimulateGazeYDeg=0\n\n; The gaze for the engine module's eye-focus blur and G vision, also without Depth boost.\nPublishGaze=1\n\n; Depth boost"), "PublishGaze=1");
    Require(!(vr with { GVision = true, GVisionUseGaze = false }).UsesPerceptionLayer && !(vr with { GazeDof = true, Gaze = GazeMode.Fixed, Runtime = RuntimeKind.SboysSteamVr }).UsesPerceptionLayer
        && !(vr with { GVision = true, QuadViews = QuadProvider.None, Runtime = RuntimeKind.SboysSteamVr }).UsesGazePublish && !(vr with { GazeDof = true, Desktop = true }).UsesPerceptionLayer, "no layer when no gaze is needed or there is none");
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
Test("The occlusion fill of the 0.7.1 development builds is gone: a profile with it (a mode, a bool, frameGenOcclusionFillOverHud) loads without it", () =>
{
    foreach (var json in new[] { "{\"frameGenOcclusionFill\":true}", "{\"frameGenOcclusionFill\":true,\"frameGenOcclusionFillOverHud\":true}",
        "{\"FrameGenOcclusionFillOverHud\":true,\"FRAMEGENOCCLUSIONFILL\":false}", "{\"frameGenOcclusionFill\":\"Always\"}", "{\"frameGenOcclusionFill\":\"WithSharpHud\",\"frameGenHudGuard\":true}" })
    {
        var loaded = JsonData.Deserialize<VrProfile>(json);
        var saved = JsonData.Serialize(loaded);
        Require(!saved.Contains("OcclusionFill", StringComparison.OrdinalIgnoreCase) && loaded.FrameGenHudGuard == json.Contains("frameGenHudGuard"), json + " -> " + saved);
    }
});
Test("Free unused DLSS memory is gone (0.7): an older profile with it loads, and [DLSS] ReleaseIdleSets is never written", () =>
{
    string Module(VrProfile p) => ConfigurationWriters.DcsQvCull(p).ReplaceLineEndings("\n");
    var engine = new VrProfile { EngineOptimizations = true };
    var qv = new VrProfile { QuadViews = QuadProvider.QuadViewsFoveated, Gaze = GazeMode.EyeTracked, EngineOptimizations = true };
    foreach (var json in new[] { "{\"engineOptimizations\":true,\"engineReleaseIdleDlss\":true}", "{\"engineOptimizations\":true,\"engineReleaseIdleDlss\":false,\"usesReleaseIdleDlss\":false}" })
    {
        var loaded = JsonData.Deserialize<VrProfile>(json)!;
        Require(Module(loaded) == Module(engine) && !JsonData.Serialize(loaded).Contains("ReleaseIdle", StringComparison.OrdinalIgnoreCase), "an older profile with the key loads, writes no ReleaseIdleSets and is saved without it");
    }
    foreach (var p in new[] { engine, engine with { Desktop = true }, qv, qv with { PeripheryDlssPreset = PeripheryDlssPreset.E }, qv with { EngineOptimizations = false, DepthBoost = true } })
        Require(!Module(p).Contains("ReleaseIdleSets"), "no ReleaseIdleSets: the module's default (0) applies");
    Require(!Module(engine).Contains("[DLSS]") && Module(qv with { PeripheryDlssPreset = PeripheryDlssPreset.E }).Split('\n').Count(l => l.Trim() == "[DLSS]") == 1, "[DLSS] only with the periphery preset, once");
});
Test("Developer options: without developerOptions the developer-only settings load at their safe values; with it they are kept", () =>
{
    var dev = new VrProfile { QuadViews = QuadProvider.QuadViewsFoveated, EngineOptimizations = true, QuadTurbo = true, QuadViewsLayerDirectory = "C:/qv", NeuralDepth = NeuralDepthMode.Reversed,
        NeuralMotionScaleX = 2, NeuralMotionScaleY = -1, BoostPrefetch = PrefetchFix.Observe, EngineDevMode = true, EngineDiagnosticHooks = true, EngineTimerRefreshUs = 500,
        EngineDevPayloadPath = "C:/dev/p.dll", EngineDevIniPath = "C:/dev/p.ini" };
    // A draft of an earlier build (no developerOptions key) with every one of them set.
    var json = JsonData.Serialize(dev);
    Require(!json.Contains("developerOptions", StringComparison.OrdinalIgnoreCase), "developerOptions is not written while off");
    var pilot = JsonData.Deserialize<VrProfile>(json)!;
    Require(!pilot.QuadTurbo && pilot.QuadViewsLayerDirectory is null && pilot.UsesBundledQuadViews && pilot.NeuralDepth == NeuralDepthMode.Game
        && pilot.NeuralMotionScaleX == 1 && pilot.NeuralMotionScaleY == 1 && pilot.BoostPrefetch == PrefetchFix.Off && !pilot.EngineDevMode
        && !pilot.EngineDiagnosticHooks && pilot.EngineTimerRefreshUs == 1000, "every developer-only setting at its safe value");
    Require(pilot.EngineDevPayloadPath == dev.EngineDevPayloadPath && pilot.EngineDevIniPath == dev.EngineDevIniPath, "the developer paths are kept (inert without Developer mode)");
    var ini = ConfigurationWriters.DcsQvCull(pilot).ReplaceLineEndings("\n");
    Require(ConfigurationWriters.QuadViews(pilot).Contains("turbo_mode=0") && ini.Contains("\nMode=off\n") && !ini.Contains("PayloadPath=C:") && ini.Contains("\nDiagnostics=0\n"), "and so written: turbo off, prefetch off, no developer paths, no hooks");
    Require(JsonData.Deserialize<VrProfile>(json.Replace("\"boostPrefetch\": \"Observe\"", "\"boostPrefetch\": \"Skip\""))!.BoostPrefetch == PrefetchFix.Skip, "Skip stays Skip");
    // With developerOptions (set by hand) everything is kept, and the key is written.
    var withDev = dev with { DeveloperOptions = true };
    var kept = JsonData.Deserialize<VrProfile>(JsonData.Serialize(withDev))!;
    Require(JsonData.Serialize(withDev).Contains("\"developerOptions\": true") && kept == withDev, "with developerOptions the profile round-trips unchanged");
});
Test("Periphery DLSS preset: Off, E and F are offered; a saved K or M loads as E", () =>
{
    foreach (var (saved, loaded) in new[] { ("Off", PeripheryDlssPreset.Off), ("E", PeripheryDlssPreset.E), ("F", PeripheryDlssPreset.F), ("K", PeripheryDlssPreset.E), ("M", PeripheryDlssPreset.E) })
    {
        var p = JsonData.Deserialize<VrProfile>("{\"quadViews\":\"QuadViewsFoveated\",\"engineOptimizations\":true,\"peripheryDlssPreset\":\"" + saved + "\"}")!;
        Require(p.PeripheryDlssPreset == loaded && (loaded == PeripheryDlssPreset.Off || ConfigurationWriters.DcsQvCull(p).ReplaceLineEndings("\n").Contains("\nPeripheryPreset=" + loaded + "\n")), "periphery preset " + saved + " loads as " + loaded);
    }
});
Test("Periphery DLSS preset: [DLSS] and the layer's [DlssPreset] only while it runs, the focus preset fallback, and off every file as before", () =>
{
    var qv = new VrProfile { QuadViews = QuadProvider.QuadViewsFoveated, Gaze = GazeMode.Fixed, EngineOptimizations = true };
    string Module(VrProfile p) => ConfigurationWriters.DcsQvCull(p).ReplaceLineEndings("\n");
    string Layer(VrProfile p) => ConfigurationWriters.PupilShift(p).ReplaceLineEndings("\n");
    // Off (the default), and set where it cannot run: the files exactly as without the setting.
    Require(new VrProfile().PeripheryDlssPreset == PeripheryDlssPreset.Off && JsonData.Deserialize<VrProfile>("{\"engineOptimizations\":true}")!.PeripheryDlssPreset == PeripheryDlssPreset.Off, "off by default, also for an older profile");
    var eyeQv = qv with { Gaze = GazeMode.EyeTracked };
    foreach (var p in new[] { qv, eyeQv with { PupilShift = true }, eyeQv with { DepthBoost = true }, eyeQv with { GazeDof = true }, new VrProfile(), qv with { EngineDevMode = true }, qv with { FocusDlssPreset = 11 } })
    {
        Require(!p.UsesPeripheryDlssPreset && !Module(p).Contains("[DLSS]") && !Module(p).Contains("IgnoreDriverPreset") && !Layer(p).Contains("DlssPreset") && !Layer(p).Contains("OpenXrEyeGaze"), "off: no new keys");
        foreach (var set in new[] { p with { PeripheryDlssPreset = PeripheryDlssPreset.E, EngineOptimizations = false }, p with { PeripheryDlssPreset = PeripheryDlssPreset.K, QuadViews = QuadProvider.PimaxNative }, p with { PeripheryDlssPreset = PeripheryDlssPreset.M, Desktop = true } })
        {
            var plain = set with { PeripheryDlssPreset = PeripheryDlssPreset.Off };
            Require(!set.UsesPeripheryDlssPreset && Module(set) == Module(plain) && Layer(set) == Layer(plain) && set.UsesPerceptionLayer == plain.UsesPerceptionLayer && set.UsesEngineModule == plain.UsesEngineModule, "set but not running: byte-identical files, nothing more deployed");
        }
    }
    // On: the module's three keys after [Perception]; with them removed, the file as before.
    var on = qv with { PeripheryDlssPreset = PeripheryDlssPreset.E };
    Require(on.UsesPeripheryDlssPreset && on.UsesPerceptionLayer && !on.UsesLayerEyeDistance && on.UsesEngineModule, "it runs, with the layer and the module");
    const string intro = "\n\n; Periphery DLSS preset (applies at the next mission load): a lighter preset outside the Quad Views focus, the focus\n; keeps its own. The pupil shift layer hides the driver profile's forced preset from DLSS (read-only).\n[DLSS]\n";
    string Block(string periphery, string focus) => intro + "PeripheryPreset=" + periphery + "\nFocusPreset=" + focus + "\nIgnoreDriverPreset=1";
    Require(Module(on).Contains(Block("E", "M") + "\n\n[Dev]\n") && Module(on).Replace(Block("E", "M"), "") == Module(qv), "[DLSS] PeripheryPreset=E FocusPreset=M IgnoreDriverPreset=1, nothing else changed");
    // FocusPreset: the Focus DLSS preset's letter, else M (always written: the driver's preset is hidden from DLSS).
    foreach (var (focus, letter) in new[] { (0, "M"), (5, "E"), (11, "K"), (12, "L"), (13, "M") })
        Require(Module(on with { FocusDlssPreset = focus }).Contains(Block("E", letter)) && ConfigurationWriters.FocusPresetLetter(on with { FocusDlssPreset = focus }) == letter, $"focus preset {focus}: {letter}");
    foreach (var preset in new[] { PeripheryDlssPreset.F, PeripheryDlssPreset.K, PeripheryDlssPreset.M })
        Require(Module(on with { PeripheryDlssPreset = preset }).Contains(Block(preset.ToString(), "M")), "periphery " + preset);
    // The layer: [DlssPreset] IgnoreDriverPreset=1 at the end; alone it needs no eye gaze ([PupilShift] OpenXrEyeGaze=0).
    const string layerBlock = "\n\n; Periphery DLSS preset: the NVIDIA driver profile's forced DLSS preset is hidden from DLSS inside DCS only, so the\n; engine module's per-view presets apply (read-only: nothing in the NVIDIA settings changes). Needs a DCS restart.\n[DlssPreset]\nIgnoreDriverPreset=1";
    const string gazeOff = "\n\n; The layer runs only for the Periphery DLSS preset: no eye gaze.\nOpenXrEyeGaze=0";
    var layerOn = Layer(on);
    Require(layerOn.EndsWith(layerBlock + "\n", StringComparison.Ordinal) && layerOn.Contains("SimulateGazeYDeg=0" + gazeOff + "\n\n; Depth boost") && layerOn.Contains("[PupilShift]\nEnabled=0\n") && layerOn.Contains("[DepthBoost]\nEnabled=0\n"), "layer: [DlssPreset] and no gaze, Pupil shift and Depth boost off");
    Require(layerOn.Replace(layerBlock, "").Replace(gazeOff, "") == Layer(qv), "layer: nothing else changed");
    var withPupil = on with { Gaze = GazeMode.EyeTracked, PupilShift = true };
    Require(Layer(withPupil).Contains(layerBlock) && !Layer(withPupil).Contains("OpenXrEyeGaze") && Layer(withPupil).Replace(layerBlock, "") == Layer(withPupil with { PeripheryDlssPreset = PeripheryDlssPreset.Off }), "with Pupil shift the layer keeps its gaze");
    // Deployment: the layer first (even with Pupil shift and Depth boost off), the module with [DLSS]; off: no layer.
    var exe = Make("periphery/game/bin/DCS.exe", "fixture"); var runtime = Make("periphery/runtime.json", "{\"runtime\":{\"library_path\":\"runtime.dll\"}}"); Make("periphery/runtime.dll", "fixture");
    var engine = Path.GetDirectoryName(Make("periphery/components/dcsqvcull/DcsQvCull.dll", "loader"))!;
    Make("periphery/components/dcsqvcull/DcsQvCullPayload.dll", "payload"); Make("periphery/components/dcsqvcull/DcsQvCull.lua", "-- hook");
    var planner = new DeploymentPlanner(new(null, null, null, Path.Combine(workspace, "external/quadviews/bin/x64/Release"), PupilShiftDll: Make("periphery/components/pupilshift/XR_APILAYER_DCSVR_pupil_shift.dll", "layer"), EngineDirectory: engine));
    var inventory = new InventorySnapshot { DcsExecutable = exe, OptionsPath = Make("periphery/sg/DCS/Config/options.lua", "options = {\n\t[\"VR\"] = {\n\t\t[\"enable\"] = true,\n\t},\n}\n"), PimaxRuntime = runtime };
    var plan = planner.Build(on, inventory, Path.Combine(root, "periphery/managed"));
    var planIni = Encoding.UTF8.GetString(plan.Files.Single(f => f.Path.EndsWith("PupilShift.ini")).Content).ReplaceLineEndings("\n");
    var planModule = Encoding.Unicode.GetString(plan.Files.Single(f => f.Path.EndsWith("DcsQvCull.ini")).Content.AsSpan(2)).ReplaceLineEndings("\n");
    Require(plan.LaunchEnvironment["XR_ENABLE_API_LAYERS"].Split(';')[0] == "XR_APILAYER_DCSVR_pupil_shift" && planIni.Contains("[DlssPreset]\nIgnoreDriverPreset=1\n") && planModule.Contains(Block("E", "M")), "layer deployed first with the key, module with [DLSS]");
    Require(!(plan.Files.SingleOrDefault(f => f.Path.EndsWith("options.lua"))?.LuaChanges ?? []).Any(c => c.Path.StartsWith("graphics.") || c.Path.StartsWith("VR.custom_IPD")), "DCS's Upscaling and IPD left alone");
    var offPlan = planner.Build(qv, inventory, Path.Combine(root, "periphery/managed-off"));
    Require(!offPlan.Files.Any(f => f.Path.Contains("pupilshift")) && !offPlan.LaunchEnvironment["XR_ENABLE_API_LAYERS"].Contains("pupil_shift"), "off: no layer");
    // Validation: what it needs, DCS's DLSS, and a value that is not a preset.
    bool Has(VrProfile p, string code, InventorySnapshot? inv = null) => ProfileValidation.Validate(p, inv).Any(i => i.Code == code);
    Require(Has(on with { EngineOptimizations = false }, "periphery-preset-needs") && Has(on with { QuadViews = QuadProvider.PimaxNative }, "periphery-preset-needs") && !Has(on, "periphery-preset-needs") && !Has(on with { Desktop = true }, "periphery-preset-needs"), "needs Quad Views-Foveated and Engine Optimizations");
    Require(ProfileValidation.Validate(on with { PeripheryDlssPreset = (PeripheryDlssPreset)9 }).Any(i => i.Code == "periphery-preset" && i.Severity == IssueSeverity.Error) && !(on with { PeripheryDlssPreset = (PeripheryDlssPreset)9 }).UsesPeripheryDlssPreset, "not a preset: refused");
    InventorySnapshot With(string? upscaling) => inventory with { DcsSettings = upscaling is null ? new Dictionary<string, string>() : new Dictionary<string, string> { ["graphics.Upscaling"] = upscaling } };
    Require(Has(on, "periphery-preset-dlss", With("\"TAA\"")) && !Has(on, "periphery-preset-dlss", With("\"DLSS\"")) && !Has(on, "periphery-preset-dlss", With(null)), "warned only when DCS's Upscaling is known not to be DLSS");
    // The Checks note through the seam: a forced preset, DLSS in use, VR.
    var previous = NvidiaSettings.DlssPresetForDcs;
    try
    {
        NvidiaSettings.DlssPresetForDcs = () => new(13, true, true);
        var note = ProfileValidation.Validate(qv, With("\"DLSS\"")).SingleOrDefault(i => i.Code == "nvidia-dlss-preset");
        Require(note is { Severity: IssueSeverity.Info } && note.Message == "The NVIDIA App forces DLSS preset M for DCS. At Quad Views sizes, K costs about 0.6 ms less; the Periphery DLSS preset option (DLSS page) can lighten the periphery without changing NVIDIA settings.", note?.Message ?? "no note");
        Require(ProfileValidation.Validate(on, With("\"DLSS\"")).Single(i => i.Code == "nvidia-dlss-preset").Message.EndsWith("the Periphery DLSS preset you turned on lightens the periphery without changing NVIDIA settings.", StringComparison.Ordinal), "with the option on");
        Require(!Has(qv, "nvidia-dlss-preset", With("\"TAA\"")) && !Has(qv, "nvidia-dlss-preset", With(null)) && !Has(qv with { Desktop = true }, "nvidia-dlss-preset", With("\"DLSS\"")) && !Has(qv, "nvidia-dlss-preset"), "only while DCS uses DLSS in VR");
        Require(Has(qv with { NeuralRendering = true }, "nvidia-dlss-preset", With(null)), "DLSS 5 sets DCS's DLSS itself");
        foreach (var notForced in new DlssPresetSetting?[] { new(DlssPresetSetting.Off, true), new(DlssPresetSetting.Default, false), null })
        {
            NvidiaSettings.DlssPresetForDcs = () => notForced;
            Require(!Has(qv, "nvidia-dlss-preset", With("\"DLSS\"")), "no note when nothing is forced: " + notForced);
        }
        NvidiaSettings.DlssPresetForDcs = () => new(11, false);
        Require(ProfileValidation.Validate(qv, With("\"DLSS\"")).Single(i => i.Code == "nvidia-dlss-preset").Message == "The NVIDIA App forces DLSS preset K for DCS; the Periphery DLSS preset option (DLSS page) can lighten the periphery without changing NVIDIA settings.", "K: no cost sentence");
        Require(new DlssPresetSetting(5, true).Name == "E" && new DlssPresetSetting(DlssPresetSetting.Latest, true) is { Name: "latest", Forced: true } && !new DlssPresetSetting(DlssPresetSetting.Default, true).Forced, "names");
    }
    finally { NvidiaSettings.DlssPresetForDcs = previous; }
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
    Require(ProfileValidation.Validate(vr with { GazeDof = true, Gaze = GazeMode.Fixed, Runtime = RuntimeKind.SboysSteamVr }).Any(i => i.Code == "visual-gaze" && i.Severity == IssueSeverity.Warning)
        && ProfileValidation.Validate(vr with { GazeDof = true, QuadViews = QuadProvider.None, Runtime = RuntimeKind.SboysSteamVr }).Any(i => i.Code == "visual-gaze")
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
    Require(PupilShiftStatus.Read(folder, false).Warnings.Any(w => w.Contains("twice")));
});
Test("DCS engine optimizations install in Saved Games Scripts with the profile's ini keys, and restore removes them and what they wrote", () =>
{
    var exe = Make("engine/game/bin/DCS.exe", "fixture"); var options = Make("engine/sg/DCS/Config/options.lua", Lua);
    var runtime = Make("engine/runtime.json", "{\"runtime\":{\"library_path\":\"runtime.dll\"}}"); Make("engine/runtime.dll", "fixture");
    var components = Path.GetDirectoryName(Make("engine/components/dcsqvcull/DcsQvCull.dll", "loader"))!;
    Make("engine/components/dcsqvcull/DcsQvCullPayload.dll", "payload"); Make("engine/components/dcsqvcull/DcsQvCull.lua", "-- hook");
    var otherHook = Make("engine/sg/DCS/Scripts/Hooks/OtherHook.lua", "-- user's own hook");
    var inventory = new InventorySnapshot { DcsExecutable = exe, OptionsPath = options, PimaxRuntime = runtime };
    var planner = new DeploymentPlanner(new(null, null, null, EngineDirectory: components));
    var scripts = Path.GetFullPath(Path.Combine(root, "engine/sg/DCS/Scripts")); var module = Path.Combine(scripts, "DcsQvCull");
    var off = new VrProfile { QuadViews = QuadProvider.None };
    Require(planner.Build(off, inventory, Path.Combine(root, "engine/managed-off")).Files.All(f => !f.Path.StartsWith(scripts, StringComparison.OrdinalIgnoreCase)));
    var on = off with { EngineOptimizations = true };
    var plan = planner.Build(on, inventory, Path.Combine(root, "engine/managed"));
    var engineFiles = plan.Files.Where(f => f.Path.StartsWith(scripts, StringComparison.OrdinalIgnoreCase)).Select(f => Path.GetRelativePath(scripts, f.Path)).ToArray();
    // The hook is written last, so restore removes it first; nothing goes to the DCS install.
    Require(engineFiles.SequenceEqual([@"DcsQvCull\DcsQvCull.dll", @"DcsQvCull\payload\DcsQvCullPayload.dll", @"DcsQvCull\DcsQvCull.ini", @"Hooks\DcsQvCull.lua"]));
    Require(plan.Files.All(f => !f.Path.StartsWith(Path.GetDirectoryName(exe)!, StringComparison.OrdinalIgnoreCase)));
    var ini = new StreamReader(new MemoryStream(plan.Files.Single(f => f.Path.EndsWith("DcsQvCull.ini")).Content), Encoding.UTF8, true).ReadToEnd();
    foreach (var line in new[] { "[General]\n", "PerceptionOnly=0\nDiagnostics=0", "[Timing]\nShaderTimeCache=1\nTaskQueueClock=1\nCacheUs=1000", "[Scene]\nPartitionBoost=1\nCostWeights=1\n", "[D3D]\nSplitFilter=1\n" })
        Require(ini.ReplaceLineEndings("\n").Contains(line), "DcsQvCull.ini lacks " + line);
    // The constant keys are left to the module's defaults (equal to what was written; test "DcsQvCull.ini trim").
    foreach (var section in new[] { "[Cull]", "[Shadow]", "[Threads]", "[Log]", "[Governor]", "[Bench]", "[Suite]" })
        Require(!ini.Contains(section + "\r\n") && !ini.Contains(section + "\n"), "no constant-only section: " + section);
    var tuned = ConfigurationWriters.DcsQvCull(on with { EngineShaderTimeCache = false, EnginePartitionBoost = false, EngineTimerRefreshUs = 500, EngineDiagnosticHooks = true });
    Require(tuned.Contains("ShaderTimeCache=0") && tuned.Contains("PartitionBoost=0") && tuned.Contains("CacheUs=500") && tuned.Contains("Diagnostics=1"));
    Require(ProfileValidation.Validate(on with { EngineTimerRefreshUs = 100 }).Any(i => i.Code == "engine-timer") && !ProfileValidation.Validate(on).Any(i => i.Code == "engine-timer"));
    // The in-flight switch: Alt+Shift+F11 by default, Off writes 0:0; the module's own developer keys stay off.
    Require(ini.Contains("Toggle=122:6") && !ini.Contains("DeveloperKeys") && ConfigurationWriters.DcsQvCull(on with { EngineToggleKey = "Off" }).Contains("Toggle=0:0"));
    Require(!ProfileValidation.Validate(on).Any(i => i.Code is "engine-hotkey" or "hotkey-conflict"));
    Require(ProfileValidation.Validate(on with { EngineToggleKey = "120:3" }).Any(i => i.Code == "engine-hotkey" && i.Severity == IssueSeverity.Error));
    Require(ProfileValidation.Validate(on with { EngineToggleKey = "119:3" }).Any(i => i.Code == "engine-hotkey"));
    foreach (var key in new[] { "AllocSlabs=1", "PlainTriangleCounter=1", "[Texture]", "StreamDedupe=1", "[Effects]", "SkipSameConstantBuffer=1", "CostWeights=1", "Beeps=1", "FrameHeapSlabs=1", "TaskQueueClock=1", "BigModelPages=1", "ShadowInstancing=1", "ShadowBatching=1", "ShadowPlanAsync=1", "ShadowTextureSkip=1", "SplitFilter=1", "ShadowRecorder=1", "GBufferRecorder=1", $"ShadowRecorderHelpers={(Environment.ProcessorCount <= 8 ? 1 : 3)}", "[Prefetch]", "Mode=skip", "[Perception]", "FixationDepth=0", "FarDepthExport=0" })
        Require(ini.Contains(key), "DcsQvCull.ini lacks " + key);
    // The terrain prefetch fix is an engine optimization: the profile's mode, off when the option is off.
    Require(ConfigurationWriters.DcsQvCull(on with { BoostPrefetch = PrefetchFix.Observe }).Contains("\nMode=observe") && ConfigurationWriters.DcsQvCull(on with { BoostPrefetch = PrefetchFix.Off }).Contains("\nMode=off")
        && ConfigurationWriters.DcsQvCull(on with { EngineOptimizations = false }).Contains("\nMode=off") && on.UsesPrefetchFix && !(on with { EngineOptimizations = false, CpuBoost = true }).UsesPrefetchFix
        && (on with { Desktop = true }).ForLaunch().UsesPrefetchFix);
    var trimmed = ConfigurationWriters.DcsQvCull(on with { EngineModelAllocator = false, EngineTextureDedupe = false, EngineEffectBufferSkip = false, EnginePlainCounter = false, EngineCostWeights = false, EngineBeeps = false, EngineFrameHeap = false, EngineShadowInstancing = false, EngineStateFilter = false, EngineShadowRecorder = false, EngineGBufferRecorder = false });
    Require(trimmed.Contains("SplitFilter=0") && trimmed.Contains("ShadowRecorder=0") && trimmed.Contains("GBufferRecorder=0") && !trimmed.Contains("\nAllocSlabs=1") && trimmed.Contains("PlainTriangleCounter=0") && trimmed.Contains("StreamDedupe=0") && trimmed.Contains("SkipSameConstantBuffer=0") && trimmed.Contains("CostWeights=0") && trimmed.Contains("Beeps=0") && trimmed.Contains("FrameHeapSlabs=0") && trimmed.Contains("BigModelPages=0") && trimmed.Contains("ShadowInstancing=0") && trimmed.Contains("ShadowBatching=0") && trimmed.Contains("ShadowPlanAsync=0") && trimmed.Contains("ShadowTextureSkip=0")
        && ConfigurationWriters.DcsQvCull(on with { EngineShaderTimeCache = false }).Contains("TaskQueueClock=0"));
    // GitHub #28: Faster terrain and shader paths ([D3D] ChainFast / ShaderFast, module defaults 7 / 3): on (default)
    // writes nothing, so the ini is unchanged; off writes both keys 0 under [D3D]. Live like its siblings.
    var fastOff = ConfigurationWriters.DcsQvCull(on with { EngineFastShaderPaths = false }).ReplaceLineEndings("\n");
    var d3dSection = fastOff[fastOff.IndexOf("\n[D3D]\n", StringComparison.Ordinal)..];
    d3dSection = d3dSection[..d3dSection.IndexOf("\n[", 1, StringComparison.Ordinal)];
    Require(new VrProfile().EngineFastShaderPaths && !ini.Contains("ChainFast") && !ini.Contains("ShaderFast")
        && d3dSection.Contains("\nChainFast=0\n") && d3dSection.Contains("\nShaderFast=0"), "ChainFast / ShaderFast off under [D3D] only when the toggle is off");
    Require(LiveSettings.Find("engineFastShaderPaths") is { Kind: LiveSettings.Kind.Engine } && LiveSettings.IsLiveKey(LiveSettings.EngineFile, "D3D.ChainFast", null, "0")
        && LiveSettings.IsLiveKey(LiveSettings.EngineFile, "D3D.ShaderFast", "0", null), "Faster terrain and shader paths is live");
    // Developer mode: [Dev] paths only while it is on; full paths to existing files, otherwise refused or flagged.
    Require(ini.Contains("PayloadPath=\r\n") || ini.Contains("PayloadPath=\n"));
    var devPayload = Make("engine/dev/build/DcsQvCullPayload.dll", "dev"); var devIni = Make("engine/dev/DcsQvCull.dev.ini", "[Timing]");
    var dev = on with { EngineDevMode = true, EngineDevPayloadPath = devPayload, EngineDevIniPath = devIni };
    var devText = ConfigurationWriters.DcsQvCull(dev);
    Require(devText.ReplaceLineEndings("\n").Contains("\n[Governor]\nEnabled=1\n") && devText.Contains("SigScan=1") && !ini.Contains("SigScan") && !ini.Contains("[Governor]"), "developer mode writes the constants explicitly, the normal ini does not");
    Require(devText.Contains("PayloadPath=" + devPayload) && devText.Contains("IniPath=" + devIni) && !ConfigurationWriters.DcsQvCull(dev with { EngineDevMode = false }).Contains(devPayload));
    Require(!ProfileValidation.Validate(dev).Any(i => i.Code.StartsWith("engine-dev")));
    Require(ProfileValidation.Validate(dev with { EngineDevIniPath = null }).Any(i => i.Code == "engine-dev" && i.Severity == IssueSeverity.Error));
    Require(ProfileValidation.Validate(dev with { EngineDevPayloadPath = "relative.dll" }).Any(i => i.Code == "engine-dev"));
    Require(ProfileValidation.Validate(dev with { EngineDevPayloadPath = devPayload + "\nx.dll" }).Any(i => i.Code == "engine-dev"));
    Require(ProfileValidation.Validate(dev with { EngineDevPayloadPath = Path.Combine(root, "engine/none.dll") }).Any(i => i.Code == "engine-dev-missing" && i.Severity == IssueSeverity.Warning));
    Require(ProfileValidation.Validate(on with { NeuralRendering = true, EngineToggleKey = NeuralHotkeys.Default }).Any(i => i.Code == "hotkey-conflict"));
    Require(!ProfileValidation.Validate(on with { EngineOptimizations = false, NeuralRendering = true, EngineToggleKey = NeuralHotkeys.Default }).Any(i => i.Code == "hotkey-conflict"));
    // Without the bundled component the profile cannot be planned.
    Throws<InvalidDataException>(() => new DeploymentPlanner(new(null, null, null)).Build(on, inventory, Path.Combine(root, "engine/managed-missing")));

    var store = new OriginalsStore(Path.Combine(root, "originals/engine"));
    store.Apply(plan);
    Require(File.ReadAllText(Path.Combine(scripts, "Hooks", "DcsQvCull.lua")) == "-- hook" && File.ReadAllText(Path.Combine(module, "payload", "DcsQvCullPayload.dll")) == "payload");
    // Status before DCS ran: installed, not loaded.
    var dcsLog = Make("engine/sg/DCS/Logs/dcs.log", "");
    Require(EngineOptimizations.Read(options, dcsLog, dcsRunning: false) is { State: "installed" });
    // DCS reported a load failure after the install.
    File.WriteAllText(dcsLog, "2026-10-07 21:00:00.000 ERROR   DcsQvCull (Main): failed to load native module: error loading module\n");
    File.SetLastWriteTimeUtc(dcsLog, DateTime.UtcNow.AddMinutes(1));
    Require(EngineOptimizations.Read(options, dcsLog, false) is { State: "failed" } failed && failed.Summary.Contains("failed to load native module"));
    // What the module writes while DCS runs.
    var log = Path.Combine(module, "DcsQvCull.log");
    File.WriteAllText(log, string.Join("\n", "21:00:00.000 loader: starting payload active_1.dll (generation 1)", "21:00:00.100 timer cache: dx11backend!ED_get_time redirected (refresh every 1000 us)",
        "21:00:01.000 scene: DCSScene at 0000", "21:00:02.000 partition boost: unexpected scene layout (value 7); disabled", "21:00:03.000 stats: OFF timer=cache refresh/s=1000",
        @"21:00:03.500 loader: payload source C:\dev\build\DcsQvCullPayload.dll", @"21:00:03.600 config: dev mode, settings from C:\dev\DcsQvCull.dev.ini",
        "21:00:04.000 ==== DcsQvCull test suite 2026-10-07 21:00 ====", "21:00:05.000 stats: OFF timer=cache refresh/s=1000"));
    File.SetLastWriteTimeUtc(log, DateTime.UtcNow.AddMinutes(1));
    var status = EngineOptimizations.Read(options, dcsLog, dcsRunning: true);
    Require(status is { State: "loaded", TimerCacheAvailable: true, TimerCacheActive: true, SceneHooked: true, SuiteRunning: true } && status.Warnings.Count == 1 && status.Warnings[0].Contains("partition boost")
        && status.Summary.Contains(@"developer payload C:\dev\build\DcsQvCullPayload.dll") && status.Summary.Contains(@"developer settings C:\dev\DcsQvCull.dev.ini"));
    File.AppendAllText(log, "\n21:07:00.000 suite: report written to report_20261007_210000.txt\n21:07:01.000 stats: OFF timer=real refresh/s=0");
    Make("engine/sg/DCS/Scripts/DcsQvCull/report_20261007_210000.txt", "==== suite finished ====");
    status = EngineOptimizations.Read(options, dcsLog, dcsRunning: true);
    Require(status is { SuiteRunning: false, TimerCacheActive: false } && status.LastReport == Path.Combine(module, "report_20261007_210000.txt"));
    // The suite needs a running DCS and the installed module; the flag is what the module watches for.
    Throws<InvalidOperationException>(() => EngineOptimizations.StartSuite(options, dcsRunning: false));
    EngineOptimizations.StartSuite(options, dcsRunning: true);
    Require(File.Exists(Path.Combine(module, "run_suite.flag")));
    Make("engine/sg/DCS/Scripts/DcsQvCull/bench_20261007_210000.csv", "block"); Make("engine/sg/DCS/Scripts/DcsQvCull/payload/active_1.dll", "copy");
    Make("engine/sg/DCS/Scripts/DcsQvCull/payload/active_2.dll", "copy");
    // The previous session's logs the module keeps at each start, and its rotated prefetch log.
    Make("engine/sg/DCS/Scripts/DcsQvCull/DcsQvCull.prev.log", "earlier"); Make("engine/sg/DCS/Scripts/DcsQvCull/DcsQvCullPrefetch.prev.log", "earlier");
    // The shadow shader cache, including a temp file left by a write that was cut short.
    Make("engine/sg/DCS/Scripts/DcsQvCull/cache/s_0123456789abcdef.qvc", "entry"); Make("engine/sg/DCS/Scripts/DcsQvCull/cache/g_0123456789abcdef.qvc.12345.tmp", "partial");
    // What the 0.7 checks write next to the log (water skip verify and timing, early census, three views timing / log).
    foreach (var written in new[] { "DcsQvCull_water.csv", "water_timing_20261122_101500.csv", "early_census_4242.csv", "three_views_timing_20261122_101500.csv", "three_views.log" })
        Make("engine/sg/DCS/Scripts/DcsQvCull/" + written, "written by the module");
    File.AppendAllText(log, "\n21:07:30.000 cockpit ipd: ownship matching off (SceneRenderable vtable not in this NGModel build)");
    Require(EngineOptimizations.Read(options, dcsLog, dcsRunning: true).Warnings.Any(w => w.Contains("recognise your own aircraft", StringComparison.Ordinal)), "Ownship matching off is reported");
    // A DCS build the timing helpers were not analysed for (a future DCS): one plain line, once, whichever helpers said so.
    Require(!EngineOptimizations.Read(options, dcsLog, dcsRunning: true).Warnings.Any(w => w.Contains("not been checked", StringComparison.Ordinal)), "no unknown-build line before the module says so");
    File.AppendAllText(log, "\n21:07:40.000   frame start: Visualizer.dll is not an analysed build; OpenXR calls not timed\n21:07:41.000   view profile: Visualizer.dll is not an analysed build; pacer wait not read");
    Require(EngineOptimizations.Read(options, dcsLog, dcsRunning: true).Warnings.Count(w => w.Contains("not been checked against this DCS version", StringComparison.Ordinal)) == 1, "an unknown DCS build is reported once");
    // A later payload that failed to start (a reload): the last loader outcome counts.
    File.AppendAllText(log, "\n21:08:00.000 loader: payload start reported an error (Start returned 0)\n");
    Require(EngineOptimizations.Read(options, dcsLog, dcsRunning: true) is { State: "failed" } startFailed && startFailed.Summary.Contains("payload start reported an error"));
    // A second DCS writes DcsQvCull.<pid>.log while the first holds DcsQvCull.log: the newer one is read.
    var pidLog = Path.Combine(module, "DcsQvCull.4242.log");
    File.WriteAllText(pidLog, "21:09:00.000 loader: starting payload active_3.dll (generation 1)\n"); File.SetLastWriteTimeUtc(pidLog, DateTime.UtcNow.AddMinutes(2));
    Require(EngineOptimizations.ModuleLog(module) == pidLog && EngineOptimizations.Read(options, dcsLog, dcsRunning: true) is { State: "loaded" });
    // A re-apply leaves the unchanged DcsQvCull.dll as it is (only an INI changed): the status goes by the apply's time,
    // so the previous DCS start's log no longer counts and the page says DCS loads it at its next start.
    var loaderDll = Path.Combine(module, "DcsQvCull.dll");
    File.SetLastWriteTimeUtc(loaderDll, DateTime.UtcNow.AddMinutes(-30));
    foreach (var earlier in new[] { log, pidLog, dcsLog }) File.SetLastWriteTimeUtc(earlier, DateTime.UtcNow.AddMinutes(-10));
    var loaderWritten = File.GetLastWriteTimeUtc(loaderDll);
    store.Apply(plan);
    Require(File.GetLastWriteTimeUtc(loaderDll) == loaderWritten, "an unchanged engine module is not rewritten by a re-apply");
    Require(EngineOptimizations.Read(options, dcsLog, dcsRunning: false) is { State: "loaded" }, "by the module's write time alone the old log still counts");
    var reapplied = EngineOptimizations.AppliedAt(store.ReadCurrent(), options);
    Require(reapplied is { } at && at > DateTime.UtcNow.AddMinutes(-1), "the applied profile that installed the module gives its time");
    Require(EngineOptimizations.Read(options, dcsLog, dcsRunning: false, reapplied) is { State: "installed", Summary: "Installed. DCS loads it at its next start.", LogPath: null },
        "after a re-apply the previous run's log is not shown");
    Require(EngineOptimizations.AppliedAt(store.ReadCurrent(), Make("engine/other/DCS/Config/options.lua", Lua)) is null, "another Saved Games folder's module is not this apply's");
    // DCS started after the re-apply: its log counts again.
    File.SetLastWriteTimeUtc(pidLog, DateTime.UtcNow.AddMinutes(2));
    Require(EngineOptimizations.Read(options, dcsLog, dcsRunning: true, reapplied) is { State: "loaded" }, "a DCS start after the re-apply is read");

    Require(store.RestoreOriginals().Complete);
    Require(!Directory.Exists(module) && !File.Exists(Path.Combine(scripts, "Hooks", "DcsQvCull.lua")) && File.ReadAllText(otherHook) == "-- user's own hook");
    Require(EngineOptimizations.Read(options, dcsLog, false) is { State: "not-installed" });
});
Test("Engine shader cache: kept in the state folder across Back to stock DCS, adopted from the module's folder, cleared on request", () =>
{
    var exe = Make("shader-cache/game/bin/DCS.exe", "fixture"); var options = Make("shader-cache/sg/DCS/Config/options.lua", Lua);
    var runtime = Make("shader-cache/runtime.json", "{\"runtime\":{\"library_path\":\"runtime.dll\"}}"); Make("shader-cache/runtime.dll", "fixture");
    var components = Path.GetDirectoryName(Make("shader-cache/components/dcsqvcull/DcsQvCull.dll", "loader"))!;
    Make("shader-cache/components/dcsqvcull/DcsQvCullPayload.dll", "payload"); Make("shader-cache/components/dcsqvcull/DcsQvCull.lua", "-- hook");
    var inventory = new InventorySnapshot { DcsExecutable = exe, OptionsPath = options, PimaxRuntime = runtime };
    var planner = new DeploymentPlanner(new(null, null, null, EngineDirectory: components));
    var state = Path.GetFullPath(Path.Combine(root, "shader-cache/state")); var cache = EngineShaderCache.DirectoryIn(state, options)!;
    var module = Path.GetFullPath(Path.Combine(root, "shader-cache/sg/DCS/Scripts/DcsQvCull"));
    var on = new VrProfile { QuadViews = QuadProvider.None, EngineOptimizations = true };
    string Ini(ApplyPlan plan) => new StreamReader(new MemoryStream(plan.Files.Single(f => f.Path.EndsWith("DcsQvCull.ini")).Content), Encoding.UTF8, true).ReadToEnd().ReplaceLineEndings("\n");

    // One folder per Saved Games variant: DCS stable and Open Beta would otherwise recompile and overwrite each other's
    // entries (names come from the variant's identity only).
    Require(cache == Path.Combine(state, "engine-shader-cache", "DCS") && EngineShaderCache.RootIn(state) == Path.Combine(state, "engine-shader-cache"), "The variant's own folder");
    Require(EngineShaderCache.DirectoryIn(state, @"C:\Users\x\Saved Games\DCS.openbeta\Config\options.lua") == Path.Combine(state, "engine-shader-cache", "DCS.openbeta")
        && EngineShaderCache.Variant(@"C:\Users\x\Saved Games\DCS.openbeta\Config\options.lua") != EngineShaderCache.Variant(options), "Open Beta has its own folder");
    Require(EngineShaderCache.Variant(@"C:\sg\DCS beta (2)\Config\options.lua") == "DCS_beta__2" && EngineShaderCache.Variant(@"C:\sg\..\Config\options.lua") is not ".." and not "."
        && EngineShaderCache.Variant(null) is null && EngineShaderCache.DirectoryIn(state, null) is null && EngineShaderCache.Variant(@"C:\sg\" + new string('v', 80) + @"\Config\options.lua")!.Length == 40, "Folder names are made safe and short");

    // The key: under [Model], the state folder; left out without a folder, for a folder the module would refuse, and
    // when only the perception features run (no shader variants are compiled then).
    Require(EngineShaderCache.ForIni(cache) == cache && EngineShaderCache.ForIni(cache + @"\") == cache);
    var withKey = ConfigurationWriters.DcsQvCull(on, cache).ReplaceLineEndings("\n");
    Require(IniFile.Parse(withKey).GetValueOrDefault("Model.ShaderCacheDir") == cache && withKey.IndexOf("\nShaderCacheDir=", StringComparison.Ordinal) is var at && at > withKey.IndexOf("[Model]", StringComparison.Ordinal)
        && at < withKey.IndexOf("[Texture]", StringComparison.Ordinal), "[Model] ShaderCacheDir names the state folder");
    Require(!ConfigurationWriters.DcsQvCull(on).Contains("ShaderCacheDir") && !ConfigurationWriters.DcsQvCull(on, " ").Contains("ShaderCacheDir"), "No folder: the key is left out (module's own folder)");
    Require(!ConfigurationWriters.DcsQvCull(on with { EngineOptimizations = false, DepthBoost = true }, cache).Contains("ShaderCacheDir"), "Perception only: no shader cache");
    var longFolder = Path.Combine(state, new string('x', 260));
    Require(EngineShaderCache.ForIni(longFolder) is null && EngineShaderCache.ForIni(@"C:\" + new string('y', EngineShaderCache.MaxDirectoryLength - 3)) is not null
        && EngineShaderCache.ForIni(@"C:\" + new string('y', EngineShaderCache.MaxDirectoryLength - 2)) is null && !ConfigurationWriters.DcsQvCull(on, longFolder).Contains("ShaderCacheDir"), "A folder too long for DCS.exe is not written");
    Require(EngineShaderCache.ForIni("relative") is not null && Path.IsPathFullyQualified(EngineShaderCache.ForIni("relative")!) && EngineShaderCache.ForIni(null) is null && EngineShaderCache.ForIni("C:\\a\nb") is null);
    // Developer mode writes the module's constants too; the key stays, once.
    var devIni = ConfigurationWriters.DcsQvCull(on with { EngineDevMode = true, EngineDevPayloadPath = @"D:\dev\payload.dll", EngineDevIniPath = @"D:\dev\dev.ini" }, cache);
    Require(devIni.Split("ShaderCacheDir=").Length == 2 && IniFile.Parse(devIni).GetValueOrDefault("Model.ShaderCacheDir") == cache);

    // The planner writes it only when told the folder; ControlService tells it its state folder.
    Require(!Ini(planner.Build(on, inventory, Path.Combine(state, "managed"))).Contains("ShaderCacheDir"));
    var plan = planner.Build(on, inventory, Path.Combine(state, "managed"), shaderCacheDirectory: cache);
    Require(Ini(plan).Contains("\nShaderCacheDir=" + cache + "\n") && new ControlService(root, state).ShaderCacheDirectoryFor(options) == cache);
    // The manual opt-in flag goes with the module on Back to stock DCS (it would otherwise override the app's off).
    Require(plan.Files.Single(f => f.Path.EndsWith("DcsQvCull.dll")).RuntimeLogs!.Contains(Path.Combine(module, "recorders_emulated_lists.flag")), "recorders_emulated_lists.flag is a module runtime file");

    // An earlier version's entries in the module's folder are adopted: moved, an entry the state folder already has
    // stays (the leftover goes), unfinished writes are deleted, other files and the folder holding them are kept.
    var store = new OriginalsStore(Path.Combine(state, "originals"));
    store.Apply(plan);
    Make("shader-cache/sg/DCS/Scripts/DcsQvCull/cache/s_0000000000000001.qvc", "one"); Make("shader-cache/sg/DCS/Scripts/DcsQvCull/cache/g_0000000000000002.qvc", "two-old");
    Make("shader-cache/sg/DCS/Scripts/DcsQvCull/cache/g_0000000000000003.qvc.4242.tmp", "partial"); Make("shader-cache/sg/DCS/Scripts/DcsQvCull/cache/notes.txt", "user");
    File.SetAttributes(Path.Combine(module, "cache", "s_0000000000000001.qvc"), FileAttributes.ReadOnly);
    Make("shader-cache/state/engine-shader-cache/DCS/g_0000000000000002.qvc", "two-new");
    Require(EngineShaderCache.Adopt(Path.Combine(module, "cache"), cache) == 1, "One entry moved");
    Require(File.ReadAllText(Path.Combine(cache, "s_0000000000000001.qvc")) == "one" && File.ReadAllText(Path.Combine(cache, "g_0000000000000002.qvc")) == "two-new"
        && Directory.GetFiles(Path.Combine(module, "cache")).Select(Path.GetFileName).SequenceEqual(["notes.txt"]) && Directory.GetFiles(cache).Length == 2, "Adopted without replacing a newer entry");
    File.Delete(Path.Combine(module, "cache", "notes.txt"));
    Make("shader-cache/sg/DCS/Scripts/DcsQvCull/cache/s_0000000000000004.qvc", "four");
    Require(EngineShaderCache.Adopt(Path.Combine(module, "cache"), cache) == 1 && !Directory.Exists(Path.Combine(module, "cache")) && EngineShaderCache.Adopt(Path.Combine(module, "cache"), cache) == 0, "The emptied folder goes; nothing to adopt is fine");
    Require(EngineShaderCache.Adopt(cache, cache) == 0 && Directory.GetFiles(cache).Length == 3, "The same folder is never emptied into itself");

    // Back to stock DCS: the module folder and everything in it goes (also entries a module without the key wrote
    // there); the state folder's cache stays.
    Make("shader-cache/sg/DCS/Scripts/DcsQvCull/cache/s_0000000000000005.qvc", "left by an old module"); Make("shader-cache/sg/DCS/Scripts/DcsQvCull/DcsQvCull.log", "log"); Make("shader-cache/sg/DCS/Scripts/DcsQvCull/warmup.json", "{}"); Make("shader-cache/sg/DCS/Scripts/DcsQvCull/warmup.json.tmp", "{");
    Make("shader-cache/sg/DCS/Scripts/DcsQvCull/recorders_emulated_lists.flag", "");
    Require(store.RestoreOriginals().Complete && !Directory.Exists(module), "Restore removes the module folder with its own cache, warmup.json and the emulated-lists flag");
    Require(Directory.GetFiles(cache).Length == 3 && File.ReadAllText(Path.Combine(cache, "s_0000000000000004.qvc")) == "four", "Restore keeps the state folder's cache");

    // Applying again finds it; clearing deletes the entries and unfinished writes, nothing else.
    store.Apply(planner.Build(on, inventory, Path.Combine(state, "managed"), shaderCacheDirectory: cache));
    Require(Directory.GetFiles(cache).Length == 3 && store.RestoreOriginals().Complete);
    Make("shader-cache/state/engine-shader-cache/DCS/s_0000000000000006.qvc.77.tmp", "partial"); var kept = Make("shader-cache/state/engine-shader-cache/DCS/readme.txt", "user");
    var beta = Make("shader-cache/state/engine-shader-cache/DCS.openbeta/s_0000000000000007.qvc", "beta");
    Require(EngineShaderCache.Stats(cache) == (3, (long)("one".Length + "two-new".Length + "four".Length)), "Stats counts finished entries only (Engine page), this variant's");
    var cleared = EngineShaderCache.Clear(cache);
    Require(cleared.Files == 4 && cleared.Bytes == "one".Length + "two-new".Length + "four".Length + "partial".Length && Directory.GetFiles(cache).SequenceEqual([kept]), "Clear deletes entries and unfinished writes only");
    Require(File.Exists(beta), "Clearing one variant leaves the other's");
    File.Delete(kept);
    Require(EngineShaderCache.Clear(cache) == (0, 0L) && !Directory.Exists(cache) && EngineShaderCache.Clear(cache) == (0, 0L), "An empty cache folder is removed; clearing nothing is fine");
    Require(EngineShaderCache.Stats(cache) == (0, 0L) && EngineShaderCache.Stats(null) == (0, 0L), "No cache folder: 0 variants");
    Make("shader-cache/state/engine-shader-cache/s_0000000000000008.qvc", "root");
    Require(EngineShaderCache.ClearAll(state) == (2, (long)("beta".Length + "root".Length)) && !Directory.Exists(EngineShaderCache.RootIn(state)), "clear-shader-cache: every variant's");

    // The module refused the folder at its last start: its log line names the folder and why. The Engine page then shows
    // (and clears) the module's own folder and says why.
    string[] refusedLog = ["08:00:00.000 shadow inst: ready (compiler x; DCS process had y; sources z; 2 compile workers)",
        $"08:00:00.001 shadow inst: cache: [Model] ShaderCacheDir={cache} not used (folder missing and not creatable); the module's own folder instead"];
    Require(EngineShaderCache.ModuleRefused(refusedLog) == "folder missing and not creatable" && EngineShaderCache.ModuleRefused(refusedLog, cache + @"\") == "folder missing and not creatable"
        && EngineShaderCache.ModuleRefused(refusedLog, Path.Combine(state, "other")) is null && EngineShaderCache.ModuleRefused(["shadow inst: cache: C:\\x (format 3)"]) is null && EngineShaderCache.ModuleRefused(null) is null, "The module's refusal line");
    Directory.CreateDirectory(module); File.WriteAllLines(Path.Combine(module, "DcsQvCull.log"), refusedLog);
    Require(EngineShaderCache.InUse(state, options) == (Path.Combine(module, "cache"), "folder missing and not creatable"), "Refused: the module's own folder, with the reason");
    File.WriteAllLines(Path.Combine(module, "DcsQvCull.log"), [$"08:00:00.001 shadow inst: cache: {cache}\\ (format 3, edit version 1; prewarm on)"]);
    Require(EngineShaderCache.InUse(state, options) == (cache, null) && EngineShaderCache.InUse(state, null) == (null, null), "Used: the state folder");
    Directory.Delete(module, true);
});
Test("Recorders on emulated command lists: automatic (on with AMD-only graphics), [Model] RecordersEmulatedLists only where it can matter, not live, shown only where it can matter", () =>
{
    var auto = new VrProfile { QuadViews = QuadProvider.None, EngineOptimizations = true };
    var on = auto with { EngineRecordersEmulatedLists = true };
    // The tests' adapter is an RTX 4090: automatic is off there, as in 0.7.0; the pilot can turn it on.
    Require(auto.EngineRecordersEmulatedLists is null && !auto.RecordersEmulatedListsOn && !auto.UsesRecordersEmulatedLists && JsonData.Deserialize<VrProfile>("{\"engineOptimizations\":true}")!.EngineRecordersEmulatedLists is null, "automatic by default, also for a profile without the key; off on NVIDIA");
    Require(on.UsesRecordersEmulatedLists && JsonData.Deserialize<VrProfile>("{\"engineOptimizations\":true,\"engineRecordersEmulatedLists\":false}")!.EngineRecordersEmulatedLists == false, "the pilot's choice either way (an explicit false loads as false; the one-time migration makes 0.7.0's automatic)");
    Require(!JsonData.Serialize(auto).Contains("engineRecordersEmulatedLists", StringComparison.Ordinal) && JsonData.Serialize(on).Contains("\"engineRecordersEmulatedLists\": true", StringComparison.Ordinal)
        && JsonData.Serialize(on with { EngineRecordersEmulatedLists = false }).Contains("\"engineRecordersEmulatedLists\": false", StringComparison.Ordinal), "automatic: not saved; a choice: saved under the key 0.7.0 knows");
    { var gpus = GpuInfo.Adapters; try { GpuInfo.Adapters = () => [new("AMD Radeon RX 7900 XTX", "AMD", "31.0")]; Require(auto.RecordersEmulatedListsOn && auto.UsesRecordersEmulatedLists && !(auto with { EngineRecordersEmulatedLists = false }).RecordersEmulatedListsOn, "AMD only: automatic is on, the pilot's off stays off"); }
      finally { GpuInfo.Adapters = gpus; } }
    // On a PC with driver command lists (the default of the writer, Launch passes EmulatedListsMatter) the file is as before.
    var off = on with { EngineRecordersEmulatedLists = false };
    Require(!ConfigurationWriters.DcsQvCull(auto, emulatedListsMatter: true).Contains("RecordersEmulatedLists", StringComparison.Ordinal), "NVIDIA without lists, automatic: not written (0.7.0's off and advice)");
    Require(ConfigurationWriters.DcsQvCull(on) == ConfigurationWriters.DcsQvCull(off) && !ConfigurationWriters.DcsQvCull(on).Contains("RecordersEmulatedLists", StringComparison.Ordinal), "driver command lists: on writes nothing, the file equals off's");
    Require(!ConfigurationWriters.DcsQvCull(off, emulatedListsMatter: true).Contains("RecordersEmulatedLists", StringComparison.Ordinal), "off: the key is not written");
    var text = ConfigurationWriters.DcsQvCull(on, emulatedListsMatter: true);
    Require(IniFile.Parse(text).GetValueOrDefault("Model.RecordersEmulatedLists") == "1"
        && text.IndexOf("RecordersEmulatedLists=1", StringComparison.Ordinal) > text.IndexOf("[Model]", StringComparison.Ordinal)
        && text.IndexOf("RecordersEmulatedLists=1", StringComparison.Ordinal) < text.IndexOf("[Texture]", StringComparison.Ordinal), "on where it matters: RecordersEmulatedLists=1 under [Model]");
    Require(!ConfigurationWriters.DcsQvCull(on with { EngineShadowRecorder = false, EngineGBufferRecorder = false }, emulatedListsMatter: true).Contains("RecordersEmulatedLists", StringComparison.Ordinal), "both recorders off: nothing to write");
    Require(!ConfigurationWriters.DcsQvCull(on with { EngineOptimizations = false, DepthBoost = true }, emulatedListsMatter: true).Contains("RecordersEmulatedLists", StringComparison.Ordinal), "Perception only: not written");
    Require(LiveSettings.Find("engineRecordersEmulatedLists") is null && !LiveSettings.IsLiveKey(LiveSettings.EngineFile, "Model.RecordersEmulatedLists", "1", "0"), "read when a recorder installs: waits for the next launch");
    Require(!ProfileValidation.Validate(on).Any(i => i.Message.Contains("emulated", StringComparison.OrdinalIgnoreCase) || i.Message.Contains("EXPERIMENTAL", StringComparison.Ordinal)), "no warning for it");

    GpuAdapter nvidia = new("NVIDIA GeForce RTX 5090", "NVIDIA", "32.0.16.2114"), radeon = new("AMD Radeon RX 7900 XTX", "AMD", "32.0.12011.1036"), apu = new("AMD Radeon(TM) Graphics", "AMD", "31.0"), intel = new("Intel(R) UHD Graphics", "Intel", "31.0");
    Require(!EngineOptimizations.ShowsEmulatedListsOption([nvidia], false) && !EngineOptimizations.ShowsEmulatedListsOption([apu, nvidia], false), "hidden on NVIDIA with command lists (also while on), also next to an AMD integrated GPU");
    Require(EngineOptimizations.ShowsEmulatedListsOption([radeon], false) && EngineOptimizations.ShowsEmulatedListsOption([apu, radeon], false), "shown on an AMD-only PC");
    Require(EngineOptimizations.ShowsEmulatedListsOption([nvidia], true) && EngineOptimizations.ShowsEmulatedListsOption([intel], true) && !EngineOptimizations.ShowsEmulatedListsOption([intel], false), "shown when the module's log says DriverCommandLists=0");
    Require(!EngineOptimizations.ShowsEmulatedListsOption([], false), "unknown adapters: hidden");
    Require(EngineOptimizations.AutoEmulatedLists([radeon]) && EngineOptimizations.AutoEmulatedLists([intel]) && EngineOptimizations.AutoEmulatedLists([apu, radeon])
        && !EngineOptimizations.AutoEmulatedLists([intel, nvidia]) && !EngineOptimizations.AutoEmulatedLists([nvidia]) && !EngineOptimizations.AutoEmulatedLists([]),
        "automatic: on with AMD-only or Intel-only graphics, off with an NVIDIA card or unknown adapters");
    Require(EngineOptimizations.EmulatedListsMatter([radeon], false) && EngineOptimizations.EmulatedListsMatter([nvidia], true) && EngineOptimizations.EmulatedListsMatter([], false)
        && !EngineOptimizations.EmulatedListsMatter([nvidia], false) && !EngineOptimizations.EmulatedListsMatter([apu, nvidia], false), "the ini key: AMD only, log without lists, or unknown adapters (inert with lists); never on NVIDIA with lists");
    Require(EngineOptimizations.HasNoDriverCommandLists(["08:00:00.000 env: GPU AMD Radeon RX 7900 XTX (DCS's device, vendor 0x1002), driver 32.0.12011.1036; DriverCommandLists=0 (the recorders do not run); feature level b100"])
        && EngineOptimizations.HasNoDriverCommandLists(["shadow recorder: the driver lacks command lists; unavailable"])
        && EngineOptimizations.HasNoDriverCommandLists(["gbuffer recorder: no driver command lists; RecordersEmulatedLists on (ini key or flag file): recording on the runtime's emulated lists"])
        && !EngineOptimizations.HasNoDriverCommandLists(["09:08:42.087 env: GPU NVIDIA GeForce RTX 5090 (DCS's device, vendor 0x10de); DriverCommandLists=1; feature level b100"]), "the module log's DriverCommandLists");

    // The Engine page's status carries the log's answer.
    var options = Path.GetFullPath(Path.Combine(root, "emulated-lists/Saved Games/DCS/Config/options.lua")); Directory.CreateDirectory(Path.GetDirectoryName(options)!);
    var module = EngineOptimizations.ModuleDirectory(options); Directory.CreateDirectory(module); Directory.CreateDirectory(Path.Combine(Path.GetDirectoryName(module)!, "Hooks"));
    File.WriteAllBytes(Path.Combine(module, "DcsQvCull.dll"), []); File.WriteAllText(Path.Combine(Path.GetDirectoryName(module)!, "Hooks", "DcsQvCull.lua"), "");
    var log = Path.Combine(module, "DcsQvCull.log");
    File.WriteAllText(log, "loader: starting payload\nenv: GPU AMD Radeon RX 7900 XTX (DCS's device, vendor 0x1002); DriverCommandLists=0 (the recorders do not run)\n");
    File.SetLastWriteTimeUtc(log, DateTime.UtcNow.AddMinutes(1));
    Require(EngineOptimizations.Read(options, null, false).NoDriverCommandLists, "status: no driver command lists");
    // Launch's ini on this PC: the tests' adapter is an RTX 4090, so the log decides.
    Require(EngineOptimizations.EmulatedListsMatter(module) && !EngineOptimizations.EmulatedListsAutoOn(), "NVIDIA whose log says DriverCommandLists=0: the key is written when the pilot turned it on (not automatic there)");
    Require(EngineOptimizations.NoCommandListsAdvice().Contains("Or turn on Multi-threading without driver support", StringComparison.Ordinal) && EngineOptimizations.NoCommandListsAdvice().Contains("not tested on NVIDIA", StringComparison.Ordinal), "NVIDIA without lists: the advice names the option, the pilot's to turn on");
    File.WriteAllText(log, "loader: starting payload\nenv: GPU NVIDIA GeForce RTX 5090 (DCS's device, vendor 0x10de); DriverCommandLists=1\n");
    File.SetLastWriteTimeUtc(log, DateTime.UtcNow.AddMinutes(2));
    Require(!EngineOptimizations.Read(options, null, false).NoDriverCommandLists, "status: driver command lists");
    Require(!EngineOptimizations.EmulatedListsMatter(module) && !EngineOptimizations.EmulatedListsMatter((string?)null), "NVIDIA with lists, or no module folder: not written");
    Require(!EngineOptimizations.Read(options, null, false).Warnings.Any(w => w.Contains("emulates", StringComparison.Ordinal)), "driver command lists: no emulated-lists note");
    // The recorders ran on emulated lists on a PC with an NVIDIA card (DCS on the iGPU here): the page says what gives the full gain.
    File.WriteAllText(log, "loader: starting payload\nenv: GPU Intel(R) UHD Graphics 770 (DCS's device, vendor 0x8086), driver 31.0; DriverCommandLists=0 (recorders on emulated lists)\n"
        + "gbuffer recorder: no driver command lists; RecordersEmulatedLists on (ini key or flag file): recording on the runtime's emulated lists\n");
    File.SetLastWriteTimeUtc(log, DateTime.UtcNow.AddMinutes(3));
    var emulatedStatus = EngineOptimizations.Read(options, null, false);
    Require(emulatedStatus.NoDriverCommandLists && emulatedStatus.Warnings.Count(w => w.Contains("emulates", StringComparison.Ordinal)) == 1
        && emulatedStatus.Warnings.Any(w => w.Contains("DCS runs on Intel(R) UHD Graphics 770, not on the NVIDIA card", StringComparison.Ordinal)), "NVIDIA PC on emulated lists: why, and the fix");
    var adapters = GpuInfo.Adapters;
    try
    {
        GpuInfo.Adapters = () => [radeon];
        Require(!EngineOptimizations.Read(options, null, false).Warnings.Any(w => w.Contains("emulates", StringComparison.Ordinal)), "AMD only on emulated lists: nothing to fix, no note");
        Require(EngineOptimizations.EmulatedListsMatter(module) && EngineOptimizations.EmulatedListsMatter((string?)null) && EngineOptimizations.EmulatedListsAutoOn(), "AMD only: written, whatever the log says, and automatic is on");
        GpuInfo.Adapters = () => []; Require(EngineOptimizations.EmulatedListsMatter(module), "adapters unknown: written (inert with lists)");
    }
    finally { GpuInfo.Adapters = adapters; }
});
Test("Live mode: [Model] RecordersEmulatedLists following the module's log does not hold back live engine settings", () =>
{
    var applied = new VrProfile { EngineOptimizations = true };
    string[] changed = ["Model.RecordersEmulatedLists", "Prefetch.Mode"];
    Require(LiveSettings.ProfileChanges(LiveSettings.EngineFile, changed, applied, applied).SequenceEqual(["Prefetch.Mode"]), "the setting unchanged: the key is not a change");
    Require(LiveSettings.ProfileChanges(LiveSettings.EngineFile, changed, applied with { EngineRecordersEmulatedLists = true }, applied).SequenceEqual(changed), "the setting changed: it is (and waits for the next launch)");
    Require(LiveSettings.ProfileChanges(LiveSettings.PupilFile, changed, applied, applied).SequenceEqual(changed), "other files: unchanged");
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
    Require(ran.SequenceEqual([ProfileMigrations.EmulatedListsOn]), "runs once on a state folder without the record");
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
    Require(ProfileMigrations.Run(fresh).Count == 1 && File.Exists(ProfileMigrations.MarkerPath(fresh)) && ProfileMigrations.Run(fresh).Count == 0, "a new installation: recorded, nothing else");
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
    Require(ProfileMigrations.Run(state).SequenceEqual([ProfileMigrations.EmulatedListsOn]) && JsonData.Deserialize<VrProfile>(File.ReadAllText(presets.PathOf("Locked"))).EngineRecordersEmulatedLists is null
        && File.ReadAllText(presets.PathOf("Hand")) == oldJson, "the next start: only the file left over, the pilot's off elsewhere stays");
    // A record that cannot be written: nothing changes at all this start.
    var blocked = Path.GetFullPath(Path.Combine(root, "migration-blocked")); if (Directory.Exists(blocked)) Directory.Delete(blocked, true);
    Directory.CreateDirectory(Path.Combine(blocked, "presets")); File.WriteAllText(Path.Combine(blocked, "presets", "Day.json"), oldJson);
    Directory.CreateDirectory(ProfileMigrations.MarkerPath(blocked)); // a folder where the record goes: it cannot be written
    Require(ProfileMigrations.Run(blocked).Count == 0 && File.ReadAllText(Path.Combine(blocked, "presets", "Day.json")) == oldJson, "no record, no change");
    Directory.Delete(ProfileMigrations.MarkerPath(blocked));
    Require(ProfileMigrations.Run(blocked).Count == 1 && JsonData.Deserialize<VrProfile>(File.ReadAllText(Path.Combine(blocked, "presets", "Day.json"))).EngineRecordersEmulatedLists is null, "next start: done");
    Directory.Delete(state, true); Directory.Delete(blocked, true);
});
Test("Start profile: the applied profile, the draft, and the one-time update of Multi-threading without driver support", () =>
{
    var applied = new VrProfile { EngineOptimizations = true, EngineRecordersEmulatedLists = false };
    var on = applied with { EngineRecordersEmulatedLists = null }; // automatic: on with AMD-only graphics
    SavedDraft Draft(VrProfile p, string? dcs = @"C:\DCS\bin\DCS.exe") => new(p, dcs, @"C:\SG\Config\options.lua", DateTimeOffset.UtcNow);
    const string exe = @"C:\DCS\bin\DCS.exe", lua = @"C:\SG\Config\options.lua";
    Require(StartProfile.Choose(null, null, null, null, true) is null, "nothing saved: the defaults");
    // Without a usable draft (none, damaged or newer): the update ran now, so the applied profile gets it and is kept as the draft.
    Require(StartProfile.Choose(applied, exe, lua, null, true) is { SaveDraft: true, Status: StartProfile.AppliedStatus, Dcs: exe } s1 && s1.Profile == on, "applied without a draft: automatic, saved as the draft (NVIDIA: nothing changes, the applied line)");
    { var gpus = GpuInfo.Adapters; try { GpuInfo.Adapters = () => [new("AMD Radeon RX 7900 XTX", "AMD", "31.0")];
        Require(StartProfile.Choose(applied, exe, lua, null, true) is { SaveDraft: true, Status: StartProfile.EmulatedListsStatus } && StartProfile.Choose(applied, exe, lua, Draft(on), true) is { Status: StartProfile.EmulatedListsStatus, SaveDraft: false }, "AMD only: it turns on, said plainly"); }
      finally { GpuInfo.Adapters = gpus; } }
    Require(StartProfile.Choose(applied, exe, lua, null, false) is { SaveDraft: false, Status: StartProfile.AppliedStatus } s2 && s2.Profile == applied, "the update ran earlier: the applied profile as it is");
    Require(StartProfile.Choose(on, exe, lua, null, true) is { SaveDraft: false } s3 && s3.Profile == on, "applied already automatic: nothing to save");
    // The migrated draft equals the applied profile but for this setting: said plainly, not "differs".
    Require(StartProfile.Choose(applied, exe, lua, Draft(on), true) is { Status: StartProfile.AppliedStatus, SaveDraft: false } s4 && s4.Profile == on, "only the update differs: not \"differs\"");
    Require(StartProfile.Choose(applied, exe, lua, Draft(on with { FrameGen = FrameGeneration.Nvidia }), true)!.Status.Contains("differs", StringComparison.Ordinal), "other changes too: the draft differs");
    Require(StartProfile.Choose(applied, exe, lua, Draft(applied), false) is { Status: StartProfile.AppliedStatus } s5 && s5.Profile == applied, "a draft equal to the applied profile: the applied one");
    Require(StartProfile.Choose(null, null, null, Draft(on, null), false) is { Dcs: null, Status: "Your last draft is back. Launch DCS applies it." }, "no applied profile: the draft");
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
    Require(new Rollback(state, target, "0.6.7-preview", () => now).Reconcile(settings).ReturnedPresets.Count == 0 && ProfileMigrations.Run(state).Count == 1 && On("draft.json") && On("presets/Day.json"), "updated");
    File.WriteAllText(Path.Combine(state, "presets", "Night.json"), old);
    // Go back: the earlier version gets its own files (no record), this version's are set aside with the record.
    new Rollback(state, target, "0.6.7-preview", () => now.AddDays(1)).Prepare("0.6.6-preview", settings);
    Require(!File.Exists(ProfileMigrations.MarkerPath(state)) && File.Exists(Path.Combine(state, "versions", "0.6.7-preview", ProfileMigrations.FileName)) && !On("draft.json") && !On("presets/Day.json"), "the earlier version: its files, no record");
    installer.Install(six);
    Require(new Rollback(state, target, "0.6.6-preview", () => now.AddDays(2)).Reconcile(settings).Undone == false, "the earlier version runs");
    // Update again: the earlier version's files are updated; Night (saved by this version, off) comes back as it was.
    installer.Install(seven, stateRoot: state);
    var returned = new Rollback(state, target, "0.6.7-preview", () => now.AddDays(3)).Reconcile(settings).ReturnedPresets;
    Require(returned.SequenceEqual(["Night"]) && ProfileMigrations.Run(state, skipPresets: returned).Count == 1, "the update runs again on return");
    Require(On("draft.json") && On("presets/Day.json") && !On("presets/Night.json"), "the earlier version's files on; the returned preset keeps the pilot's off");
});
Test("Engine shader warm-up: settings in DcsQvCull.ini and warmup.json for the Engine page", () =>
{
    var on = new VrProfile { QuadViews = QuadProvider.None, EngineOptimizations = true };
    var defaults = IniFile.Parse(ConfigurationWriters.DcsQvCull(on));
    Require(on.EngineShaderCachePrewarm && on.EngineShaderCompileWorkers == 0 && !defaults.ContainsKey("Model.ShaderCachePrewarm") && !defaults.ContainsKey("Model.ShaderCompileWorkers"),
        "Defaults (menu prep on, Auto threads) leave the keys out: the module's own defaults");
    var tuned = ConfigurationWriters.DcsQvCull(on with { EngineShaderCachePrewarm = false, EngineShaderCompileWorkers = 4 });
    var parsed = IniFile.Parse(tuned);
    Require(parsed.GetValueOrDefault("Model.ShaderCachePrewarm") == "0" && parsed.GetValueOrDefault("Model.ShaderCompileWorkers") == "4"
        && tuned.IndexOf("ShaderCompileWorkers=", StringComparison.Ordinal) > tuned.IndexOf("[Model]", StringComparison.Ordinal)
        && tuned.IndexOf("ShaderCompileWorkers=", StringComparison.Ordinal) < tuned.IndexOf("[Texture]", StringComparison.Ordinal), "Changed values go under [Model]");
    Require(!ConfigurationWriters.DcsQvCull(on with { EngineOptimizations = false, DepthBoost = true, EngineShaderCachePrewarm = false, EngineShaderCompileWorkers = 2 }).Contains("ShaderC"), "Perception only: no shader keys");
    Require(ProfileValidation.Validate(on with { EngineShaderCompileWorkers = 3 }).Any(i => i.Code == "engine-compile-threads")
        && VrProfile.EngineShaderCompileWorkerChoices.All(n => !ProfileValidation.Validate(on with { EngineShaderCompileWorkers = n }).Any(i => i.Code == "engine-compile-threads")), "Compile threads: Auto, 2, 4 or 6");
    Require(LiveSettings.Find("engineShaderCachePrewarm") is null && LiveSettings.Find("engineShaderCompileWorkers") is null, "Read at payload start: they wait for the next launch");

    var module = Path.GetFullPath(Path.Combine(root, "warmup/DcsQvCull")); Directory.CreateDirectory(module);
    var file = Path.Combine(module, EngineOptimizations.WarmupFile);
    Require(EngineOptimizations.ReadWarmup(module, true) is null, "No file: no warm-up row");
    File.WriteAllText(file, "{\"version\":1,\"state\":\"warming\",\"done\":120,\"total\":200,\"hits\":80,\"compiled\":40,\"seconds\":35}\n");
    Require(EngineOptimizations.ReadWarmup(module, true) == new EngineWarmup("warming", 120, 200, 80, 40, 35), "Warming: the module's numbers");
    Require(EngineOptimizations.ReadWarmup(module, false) is null, "DCS not running: no row");
    Require(EngineOptimizations.ReadWarmup(module, true, DateTime.UtcNow + EngineOptimizations.WarmupFresh + TimeSpan.FromSeconds(5)) is null, "A file the module stopped updating is stale");
    File.WriteAllText(file, "{\"state\":\"prewarm\",\"done\":9,\"total\":3}");
    Require(EngineOptimizations.ReadWarmup(module, true) == new EngineWarmup("prewarm", 9, 9, 0, 0, 0), "Prewarm; total never below done; missing numbers are 0");
    foreach (var other in new[] { "{\"state\":\"done\",\"done\":5,\"total\":5}", "{\"state\":\"idle\"}", "not json", "" })
    {
        File.WriteAllText(file, other);
        Require(EngineOptimizations.ReadWarmup(module, true) is null, "Done, idle or unreadable: no row (" + other + ")");
    }
});
Test("Engine shader cache: applying through ControlService adopts the module folder's entries", () =>
{
    var exe = Make("shader-cache-service/game/bin/DCS.exe", "fixture"); var options = Make("shader-cache-service/sg/DCS/Config/options.lua", Lua);
    var runtime = Make("shader-cache-service/runtime.json", "{\"runtime\":{\"library_path\":\"runtime.dll\"}}"); Make("shader-cache-service/runtime.dll", "fixture");
    var components = Path.GetDirectoryName(Make("shader-cache-service/components/dcsqvcull/DcsQvCull.dll", "loader"))!;
    Make("shader-cache-service/components/dcsqvcull/DcsQvCullPayload.dll", "payload"); Make("shader-cache-service/components/dcsqvcull/DcsQvCull.lua", "-- hook");
    var inventory = new InventorySnapshot { DcsExecutable = exe, OptionsPath = options, PimaxRuntime = runtime };
    var state = Path.GetFullPath(Path.Combine(root, "shader-cache-service/state")); var service = new ControlService(root, state);
    var on = new VrProfile { QuadViews = QuadProvider.None, EngineOptimizations = true };
    var planner = new DeploymentPlanner(new(null, null, null, EngineDirectory: components));
    var legacy = Make("shader-cache-service/sg/DCS/Scripts/DcsQvCull/cache/s_00000000000000aa.qvc", "entry");
    var cache = service.ShaderCacheDirectoryFor(options)!;
    // A plan without the key (the module keeps its own folder): nothing is moved.
    service.Apply(planner.Build(on, inventory, service.ManagedRoot));
    Require(File.Exists(legacy) && !Directory.Exists(cache), "Without the key the module's folder is left alone");
    // The module refused the folder at its last start: the entries stay where it keeps them.
    var moduleLog = Path.Combine(Path.GetDirectoryName(Path.GetDirectoryName(legacy)!)!, "DcsQvCull.log");
    File.WriteAllText(moduleLog, $"08:00:00.001 shadow inst: cache: [Model] ShaderCacheDir={cache} not used (folder missing and not creatable); the module's own folder instead\n");
    service.Apply(planner.Build(on, inventory, service.ManagedRoot, shaderCacheDirectory: cache));
    Require(File.Exists(legacy) && !File.Exists(Path.Combine(cache, "s_00000000000000aa.qvc")), "Refused by the module: its entries are not moved away");
    File.Delete(moduleLog);
    // A pre-release build's entries directly in the shared root follow too.
    var root0 = Make("shader-cache-service/state/engine-shader-cache/g_00000000000000bb.qvc", "shared");
    service.Apply(planner.Build(on, inventory, service.ManagedRoot, shaderCacheDirectory: cache));
    Require(!File.Exists(legacy) && File.ReadAllText(Path.Combine(cache, "s_00000000000000aa.qvc")) == "entry" && !File.Exists(root0) && File.ReadAllText(Path.Combine(cache, "g_00000000000000bb.qvc")) == "shared", "With the key the entries follow the cache");
    Require(service.RestoreOriginals(exe, options).Complete && File.Exists(Path.Combine(cache, "s_00000000000000aa.qvc")), "Back to stock DCS keeps them");
});
Test("Runtime files removed on restore are only declared logs, outputs and module copies inside the component's folder", () =>
{
    var owner = Path.GetFullPath(Path.Combine(root, "runtime-files/module"));
    Require(RuntimeFiles.Allowed(Path.Combine(owner, "x.log"), owner) && RuntimeFiles.Allowed(Path.Combine(owner, "report_*.txt"), owner) && RuntimeFiles.Allowed(Path.Combine(owner, "payload", "active_*.dll"), owner));
    Require(!RuntimeFiles.Allowed(Path.Combine(owner, "library.dll"), owner) && !RuntimeFiles.Allowed(Path.Combine(owner, "*.exe"), owner) && !RuntimeFiles.Allowed(Path.Combine(owner, "..", "other", "x.log"), owner)
        && !RuntimeFiles.Allowed(Path.Combine(owner, "*", "x.log"), owner) && !RuntimeFiles.Allowed(Path.Combine(owner, "*.*"), owner) && !RuntimeFiles.Allowed(Path.Combine(owner, "a?.log"), owner) && !RuntimeFiles.Allowed(Path.Combine(owner, "report.txt"), owner));
    Make("runtime-files/module/payload/active_1.dll", "a"); Make("runtime-files/module/payload/active_1.dllx", "keep"); Make("runtime-files/module/payload/other.dll", "keep");
    Require(RuntimeFiles.Matching(Path.Combine(owner, "payload", "active_*.dll")).Select(Path.GetFileName).SequenceEqual(["active_1.dll"]));
});
string ReleaseFixture(string name, string version, string content)
{
    var source = Path.Combine(root, "app-sources/" + name);
    Directory.CreateDirectory(source); AtomicFile.WriteText(Path.Combine(source, "app.bin"), content); AtomicFile.WriteText(Path.Combine(source, "readme.txt"), "fixture");
    var files = new[] { "app.bin", "readme.txt" }.Select(f => new ReleaseFile(f, Hashing.FileSha256(Path.Combine(source, f)), new FileInfo(Path.Combine(source, f)).Length)).ToList();
    AtomicFile.WriteText(Path.Combine(source, "release-manifest.json"), JsonData.Serialize(new ReleaseManifest(1, "DcsControl", version, files))); return source;
}
Test("Application install, upgrade, uninstall preserve unowned files", () =>
{
    var source1 = ReleaseFixture("upgrade-v1", "1", "first"); var source2 = ReleaseFixture("upgrade-v2", "2", "second"); var target = Path.Combine(root, "app-install/upgrade");
    var installer = new ApplicationInstaller(target); installer.Install(source1); Require(File.ReadAllText(Path.Combine(target, "app.bin")) == "first");
    installer.Install(source2); Require(File.ReadAllText(Path.Combine(target, "app.bin")) == "second"); AtomicFile.WriteText(Path.Combine(target, "user-notes.txt"), "user");
    Require(installer.Uninstall().Complete); Require(!File.Exists(Path.Combine(target, "app.bin"))); Require(!File.Exists(Path.Combine(target, "installation.json"))); Require(File.ReadAllText(Path.Combine(target, "user-notes.txt")) == "user");
});
Test("Upgrade removes obsolete owned files, reinstalls them and uninstalls cleanly", () =>
{
    var v1 = ReleaseFixture("obsolete-v1", "1", "first"); var v2 = ReleaseFixture("obsolete-v2", "2", "second");
    var manifestPath = Path.Combine(v2, "release-manifest.json"); var manifest = JsonData.Deserialize<ReleaseManifest>(File.ReadAllText(manifestPath));
    AtomicFile.WriteText(manifestPath, JsonData.Serialize(manifest with { Files = manifest.Files.Where(f => f.Path != "readme.txt").ToList() }));
    var target = Path.Combine(root, "app-install/obsolete"); var installer = new ApplicationInstaller(target); installer.Install(v1);
    var owned = Path.Combine(target, "readme.txt"); var notes = Path.Combine(target, "user-notes.txt"); AtomicFile.WriteText(notes, "user");
    installer.Install(v2); Require(!File.Exists(owned)); installer.Install(v2); Require(!File.Exists(owned));
    installer.Install(v1); Require(File.Exists(owned)); Require(installer.Uninstall().Complete && !File.Exists(owned) && File.ReadAllText(notes) == "user");
});
Test("Failed upgrade recovers an obsolete file removed earlier in the transaction", () =>
{
    var v1 = ReleaseFixture("obsolete-failure-v1", "1", "first"); var v2 = ReleaseFixture("obsolete-failure-v2", "2", "second");
    var manifestPath = Path.Combine(v2, "release-manifest.json"); var manifest = JsonData.Deserialize<ReleaseManifest>(File.ReadAllText(manifestPath));
    AtomicFile.WriteText(manifestPath, JsonData.Serialize(manifest with { Files = manifest.Files.Where(f => f.Path != "readme.txt").ToList() }));
    var target = Path.Combine(root, "app-install/obsolete-failure"); var installer = new ApplicationInstaller(target); installer.Install(v1);
    var path = Path.Combine(target, "readme.txt"); var bytes = File.ReadAllBytes(path);
    Throws<IOException>(() => installer.Install(v2, i => { if (i == 2) throw new IOException("Failure after obsolete deletion"); }));
    Require(File.ReadAllBytes(path).SequenceEqual(bytes) && File.ReadAllText(Path.Combine(target, "app.bin")) == "first" && installer.Uninstall().Complete);
});
Test("Modified obsolete files are retained before any upgrade writes", () =>
{
    var v1 = ReleaseFixture("obsolete-edited-v1", "1", "first"); var v2 = ReleaseFixture("obsolete-edited-v2", "2", "second");
    var manifestPath = Path.Combine(v2, "release-manifest.json"); var manifest = JsonData.Deserialize<ReleaseManifest>(File.ReadAllText(manifestPath));
    AtomicFile.WriteText(manifestPath, JsonData.Serialize(manifest with { Files = manifest.Files.Where(f => f.Path != "readme.txt").ToList() }));
    var target = Path.Combine(root, "app-install/obsolete-edited"); var installer = new ApplicationInstaller(target); installer.Install(v1);
    AtomicFile.WriteText(Path.Combine(target, "readme.txt"), "my changes"); Throws<IOException>(() => installer.Install(v2));
    Require(File.ReadAllText(Path.Combine(target, "readme.txt")) == "my changes" && File.ReadAllText(Path.Combine(target, "app.bin")) == "first");
});
Test("Failed application upgrade rolls back to the old version", () =>
{
    var source1 = ReleaseFixture("failure-v1", "1", "first"); var source2 = ReleaseFixture("failure-v2", "2", "second"); var target = Path.Combine(root, "app-install/failure");
    var installer = new ApplicationInstaller(target); installer.Install(source1);
    Throws<IOException>(() => installer.Install(source2, i => { if (i == 1) throw new IOException("Injected failure"); }));
    Require(File.ReadAllText(Path.Combine(target, "app.bin")) == "first"); Require(installer.Uninstall().Complete);
});
Test("Application uninstall refuses edits before removing any files", () =>
{
    var source = ReleaseFixture("edits", "1", "first"); var target = Path.Combine(root, "app-install/edits"); var installer = new ApplicationInstaller(target); installer.Install(source);
    AtomicFile.WriteText(Path.Combine(target, "app.bin"), "user-edit"); Throws<IOException>(() => installer.Uninstall()); Require(File.Exists(Path.Combine(target, "readme.txt"))); Require(File.ReadAllText(Path.Combine(target, "app.bin")) == "user-edit");
});
Test("Application install refuses modified source payload", () =>
{
    var source = ReleaseFixture("bad-source", "1", "first"); AtomicFile.WriteText(Path.Combine(source, "app.bin"), "tampered");
    Throws<InvalidDataException>(() => new ApplicationInstaller(Path.Combine(root, "app-install/bad-source")).Install(source));
});
Test("Application installer rejects out-of-scope journal paths", () =>
{
    var source = ReleaseFixture("scope", "1", "first"); var target = Path.Combine(root, "app-install/scope"); var installer = new ApplicationInstaller(target); var journal = installer.Install(source);
    var outside = Make("outside-ledger/file", "protected"); journal.Entries[0] = journal.Entries[0] with { Path = outside };
    AtomicFile.WriteText(Path.Combine(installer.Transactions.StateDirectory, journal.Id, "journal.json"), JsonData.Serialize(journal));
    Throws<InvalidDataException>(() => installer.Uninstall()); Require(File.ReadAllText(outside) == "protected");
});
Test("A moved application with an intact baseline can be upgraded and uninstalled", () =>
{
    var initial = ReleaseFixture("moved-v1", "1", "first");
    var update = ReleaseFixture("moved-v2", "2", "second");
    var original = Path.Combine(root, "app-install/moved-original");
    var target = Path.Combine(root, "app-install/moved-target");
    new ApplicationInstaller(original).Install(initial);
    AtomicFile.WriteText(Path.Combine(original, "notes.txt"), "keep");
    Directory.Move(original, target);

    var installer = new ApplicationInstaller(target);
    installer.Install(update);
    Require(File.ReadAllText(Path.Combine(target, "app.bin")) == "second");
    Require(!Directory.Exists(original));
    Require(installer.Uninstall().Complete);
    Require(File.ReadAllText(Path.Combine(target, "notes.txt")) == "keep");
});
Test("A moved installation can recover a missing owned file without touching user files", () =>
{
    var source = ReleaseFixture("moved-missing-v1", "1", "first");
    var original = Path.Combine(root, "app-install/moved-missing-original");
    var target = Path.Combine(root, "app-install/moved-missing-target");
    new ApplicationInstaller(original).Install(source);
    AtomicFile.WriteText(Path.Combine(original, "notes.txt"), "keep");
    File.Delete(Path.Combine(original, "app.bin"));
    Directory.Move(original, target);

    var installer = new ApplicationInstaller(target);
    installer.Install(source);
    Require(File.ReadAllText(Path.Combine(target, "app.bin")) == "first");
    Require(File.ReadAllText(Path.Combine(target, "notes.txt")) == "keep");
    Require(!Directory.Exists(original));
});
Test("A moved registered update snapshots the profiles from the version it replaces", () =>
{
    var first = ReleaseFixture("moved-registered-v1", "0.7.1-preview", "first");
    var second = ReleaseFixture("moved-registered-v2", "0.7.2-preview", "second");
    var registered = Path.Combine(root, "app-install/moved-registered-old");
    var target = Path.Combine(root, "app-install/moved-registered-new");
    var state = RollbackState("moved-registered", "draft-71", ("Day.json", "day-71"));
    new ApplicationInstaller(registered).Install(first);
    Directory.Move(registered, target);

    var extra = Path.Combine(second, "extra.txt");
    AtomicFile.WriteText(extra, "belongs to the update");
    var manifestPath = Path.Combine(second, "release-manifest.json");
    var manifest = JsonData.Deserialize<ReleaseManifest>(File.ReadAllText(manifestPath));
    manifest.Files.Add(new("extra.txt", Hashing.FileSha256(extra), new FileInfo(extra).Length));
    AtomicFile.WriteText(manifestPath, JsonData.Serialize(manifest));
    var installer = new ApplicationInstaller(target);
    var existing = Path.Combine(target, "extra.txt");
    AtomicFile.WriteText(existing, "belongs to the pilot");
    Throws<IOException>(() => installer.Install(second));
    Require(File.ReadAllText(existing) == "belongs to the pilot");
    File.Delete(existing);

    installer.Install(second, movedStateRoot: previous =>
    {
        Require(string.Equals(previous, Path.GetFullPath(registered), StringComparison.OrdinalIgnoreCase), "only the verified former location identifies the registration");
        return state;
    });

    var rollback = new Rollback(state, target, "0.7.2-preview");
    Require(rollback.Target().Version == "0.7.1-preview" && rollback.HasSnapshot("0.7.1-preview"));
    Require(StateText(state, "versions/0.7.1-preview/presets/Day.json") == "day-71");
    Require(StateText(state, "draft.json") == "draft-71");
});
Test("Uninstall identifies the former folder only when the verified installation was moved", () =>
{
    var source = ReleaseFixture("moved-uninstall-v1", "0.7.2-preview", "first");
    foreach (var anotherInstall in new[] { false, true })
    {
        var original = Path.Combine(root, $"app-install/moved-uninstall-old-{anotherInstall}");
        var target = Path.Combine(root, $"app-install/moved-uninstall-new-{anotherInstall}");
        new ApplicationInstaller(original).Install(source);
        AtomicFile.WriteText(Path.Combine(original, "notes.txt"), "keep");
        Directory.Move(original, target);
        if (anotherInstall) new ApplicationInstaller(original).Install(source);

        Require(new ApplicationInstaller(target).Uninstall(out var previousRoot).Complete);
        Require(string.Equals(previousRoot, anotherInstall ? null : Path.GetFullPath(original), StringComparison.OrdinalIgnoreCase));
        Require(File.ReadAllText(Path.Combine(target, "notes.txt")) == "keep" && !File.Exists(Path.Combine(target, "app.bin")));
        Require(File.Exists(Path.Combine(original, "app.bin")) == anotherInstall, "another installation at the former path stays intact");
    }
});
Test("A moved installer baseline with changed payload still refuses to remove files", () =>
{
    var initial = ReleaseFixture("moved-edited-v1", "1", "first");
    var original = Path.Combine(root, "app-install/moved-edited-original");
    var target = Path.Combine(root, "app-install/moved-edited-target");
    new ApplicationInstaller(original).Install(initial);
    Directory.Move(original, target);
    AtomicFile.WriteText(Path.Combine(target, "app.bin"), "changed");
    var installer = new ApplicationInstaller(target);
    Throws<InvalidDataException>(() => installer.Install(initial));
    Throws<InvalidDataException>(() => installer.Uninstall());
    Require(File.ReadAllText(Path.Combine(target, "app.bin")) == "changed");
    Require(File.Exists(Path.Combine(target, "readme.txt")) && !Directory.Exists(original));
});
Test("An interrupted update that cannot be rolled back says what to do (not \"reinstall\", which takes the same path)", () =>
{
    var source = ReleaseFixture("stuck-v1", "1", "first"); var next = ReleaseFixture("stuck-v2", "2", "second"); var target = Path.Combine(root, "app-install/stuck");
    var installer = new ApplicationInstaller(target); var journal = installer.Install(source);
    // Cut short as far as the journal knows, and its file changed since: the rollback keeps the change and stops.
    AtomicFile.WriteText(Path.Combine(installer.Transactions.StateDirectory, journal.Id, "journal.json"), JsonData.Serialize(journal with { Status = "applying" }));
    AtomicFile.WriteText(Path.Combine(target, "app.bin"), "held");
    try { installer.Install(next); throw new Exception("No failure"); }
    catch (InvalidOperationException e) { Require(e.Message.Contains("run the setup again") && e.Message.Contains("report it with the logs") && !e.Message.Contains("reinstall"), e.Message); }
    Require(File.ReadAllText(Path.Combine(target, "app.bin")) == "held", "The changed file is kept");
});
int Journals(ApplicationInstaller installer) => Directory.GetDirectories(installer.Transactions.StateDirectory).Length;
int Backups(ApplicationInstaller installer) => Directory.GetFiles(installer.Transactions.StateDirectory, "*.backup", SearchOption.AllDirectories).Length;
Test("Updates keep one journal and no copy of the version before; uninstall still leaves nothing of ours", () =>
{
    var target = Path.Combine(root, "app-install/consolidate"); var installer = new ApplicationInstaller(target);
    foreach (var (version, content) in new[] { ("1", "first"), ("2", "second"), ("3", "third"), ("4", "fourth") })
    {
        installer.Install(ReleaseFixture("consolidate-v" + version, version, content));
        Require(File.ReadAllText(Path.Combine(target, "app.bin")) == content && Journals(installer) == 1 && Backups(installer) == 0, $"After {version}: {Journals(installer)} journals, {Backups(installer)} backups");
    }
    var journal = installer.Transactions.List().Single();
    Require(journal.Consolidated && journal.Entries.All(e => e.PreviousSha256 is null && e.BackupFile is null) && journal.Entries.Count == 3, "One baseline: app.bin, readme.txt and the ledger, as created");
    AtomicFile.WriteText(Path.Combine(target, "user-notes.txt"), "user");
    Require(installer.Uninstall().Complete && !new[] { "app.bin", "readme.txt", "installation.json" }.Any(f => File.Exists(Path.Combine(target, f))) && File.ReadAllText(Path.Combine(target, "user-notes.txt")) == "user", "Uninstall removes every owned file, keeps the pilot's");
});
Test("An update leaves files whose bytes did not change as they are, and still owns them", () =>
{
    var target = Path.Combine(root, "app-install/unchanged"); var installer = new ApplicationInstaller(target);
    installer.Install(ReleaseFixture("unchanged-v1", "1", "first"));
    var readme = Path.Combine(target, "readme.txt"); var stamp = new DateTime(2020, 1, 1, 0, 0, 0, DateTimeKind.Utc); File.SetLastWriteTimeUtc(readme, stamp);
    installer.Install(ReleaseFixture("unchanged-v2", "2", "second"));
    Require(File.GetLastWriteTimeUtc(readme) == stamp && File.ReadAllText(Path.Combine(target, "app.bin")) == "second", "readme.txt (same bytes) is not rewritten");
    Require(installer.Transactions.List().Single().Entries.Any(e => e.Path.Equals(Path.GetFullPath(readme), StringComparison.OrdinalIgnoreCase)), "but stays owned");
    AtomicFile.WriteText(readme, "edited"); Throws<IOException>(() => installer.Uninstall()); Require(File.ReadAllText(readme) == "edited", "An edit to it is still refused before anything is removed");
});
Test("Journals older than the consolidated baseline (pruning cut short, or an install from before consolidation) never count", () =>
{
    var target = Path.Combine(root, "app-install/superseded"); var installer = new ApplicationInstaller(target);
    var first = installer.Install(ReleaseFixture("superseded-v1", "1", "first"));
    // An install from before consolidation: a plain journal. The next update converts it.
    var store = installer.Transactions; store.Replace(first with { Consolidated = false });
    var second = installer.Install(ReleaseFixture("superseded-v2", "2", "second"));
    Require(Journals(installer) == 1 && second.Consolidated && Backups(installer) == 0, "The plain journal is pruned once the update applied");
    // Pruning cut short: a stale journal from before the baseline, whose backup would put old bytes back.
    var stale = second with { Id = Guid.NewGuid().ToString("N"), CreatedAt = second.CreatedAt.AddDays(-1), Consolidated = false,
        Entries = [.. second.Entries.Select(e => e with { PreviousSha256 = new string('0', 64), BackupFile = "0000.backup" })] };
    Directory.CreateDirectory(Path.Combine(store.StateDirectory, stale.Id)); AtomicFile.WriteText(Path.Combine(store.StateDirectory, stale.Id, "journal.json"), JsonData.Serialize(stale));
    Require(installer.Uninstall().Complete && !File.Exists(Path.Combine(target, "app.bin")) && !File.Exists(Path.Combine(target, "readme.txt")), "Uninstall ignores it and removes every file");
});
Test("An update cut short after a consolidated baseline rolls back to that version", () =>
{
    var target = Path.Combine(root, "app-install/consolidated-failure"); var installer = new ApplicationInstaller(target);
    installer.Install(ReleaseFixture("consolidated-failure-v1", "1", "first")); installer.Install(ReleaseFixture("consolidated-failure-v2", "2", "second"));
    Throws<IOException>(() => installer.Install(ReleaseFixture("consolidated-failure-v3", "3", "third"), i => { if (i == 0) throw new IOException("Injected failure"); }));
    Require(File.ReadAllText(Path.Combine(target, "app.bin")) == "second" && installer.Uninstall().Complete && !File.Exists(Path.Combine(target, "app.bin")), "Back to 2, then a clean uninstall");
});
Test("An update ended while it wrote files is seen at the next start, until a setup runs again", () =>
{
    var target = Path.Combine(root, "app-install/unfinished"); var installer = new ApplicationInstaller(target);
    Require(!installer.Unfinished(), "nothing installed");
    installer.Install(ReleaseFixture("unfinished-v1", "1", "first")); Require(!installer.Unfinished(), "a finished installation");
    // What the disk says while the files are written: a setup ended here leaves exactly this.
    var during = false;
    var journal = installer.Install(ReleaseFixture("unfinished-v2", "2", "second"), i => { if (i == 0) during = new ApplicationInstaller(target).Unfinished(); });
    Require(during && !installer.Unfinished(), "seen while it writes, not once it is done");
    AtomicFile.WriteText(Path.Combine(installer.Transactions.StateDirectory, journal.Id, "journal.json"), JsonData.Serialize(journal with { Status = "applying" }));
    Require(installer.Unfinished() && ApplicationInstaller.UnfinishedMessage.Contains("Run the setup again"), "cut short: the app says so at start");
    installer.Install(ReleaseFixture("unfinished-v3", "3", "third"));
    Require(!installer.Unfinished() && File.ReadAllText(Path.Combine(target, "app.bin")) == "third", "the setup run again clears it");
    AtomicFile.WriteText(Path.Combine(Directory.CreateDirectory(Path.Combine(installer.Transactions.StateDirectory, "broken")).FullName, "journal.json"), "{ not json");
    Require(!installer.Unfinished(), "an unreadable journal is not an unfinished update");
});
Test("The app's question at start: an unfinished installation above its files folder, never an unzipped copy", () =>
{
    var target = Path.Combine(root, "app-install/start-question"); var installer = new ApplicationInstaller(target); var files = Path.Combine(target, "files") + Path.DirectorySeparatorChar;
    Directory.CreateDirectory(files);
    Require(!ApplicationInstaller.UnfinishedAbove(files), "an unzipped copy has no installer folder");
    var journal = installer.Install(ReleaseFixture("start-question-v1", "1", "first"));
    Require(!ApplicationInstaller.UnfinishedAbove(files), "a finished installation starts without a question");
    foreach (var status in new[] { "prepared", "applying", "restore-conflicts" })
    {
        AtomicFile.WriteText(Path.Combine(installer.Transactions.StateDirectory, journal.Id, "journal.json"), JsonData.Serialize(journal with { Status = status }));
        Require(ApplicationInstaller.UnfinishedAbove(files) && ApplicationInstaller.UnfinishedAbove(files.TrimEnd(Path.DirectorySeparatorChar)), status);
    }
    Require(!ApplicationInstaller.UnfinishedAbove(Path.GetPathRoot(root)!) && !ApplicationInstaller.UnfinishedAbove(Path.Combine(root, "app-install/start-question-missing/files")), "a drive root and a missing folder are no installation");
});
Test("Uninstall after a rollback that met a changed file: it is rolled back again first, like before an update", () =>
{
    var target = Path.Combine(root, "app-install/uninstall-conflicts"); var installer = new ApplicationInstaller(target);
    installer.Install(ReleaseFixture("uninstall-conflicts-v1", "1", "first"));
    // An install left open as far as its journal knows, and a file changed since: the rollback before the next update stops.
    var journal = installer.Install(ReleaseFixture("uninstall-conflicts-v2", "2", "second"));
    var store = installer.Transactions; store.Replace(journal with { Consolidated = false, Status = "applying" });
    AtomicFile.WriteText(Path.Combine(target, "app.bin"), "held");
    Throws<InvalidOperationException>(() => installer.Install(ReleaseFixture("uninstall-conflicts-v3", "3", "third")));
    Require(store.List().Single().Status == "restore-conflicts" && installer.Unfinished());
    var refused = installer.Uninstall();
    Require(!refused.Complete && refused.Conflicts.Single().EndsWith("app.bin", StringComparison.Ordinal) && File.ReadAllText(Path.Combine(target, "app.bin")) == "held", "the changed file is named and kept");
    // The file is as installed again (what held it let go): uninstall finishes the rollback and removes everything.
    AtomicFile.WriteText(Path.Combine(target, "app.bin"), "second");
    Require(installer.Uninstall().Complete && !File.Exists(Path.Combine(target, "app.bin")) && !File.Exists(Path.Combine(target, "readme.txt")) && !File.Exists(Path.Combine(target, "installation.json")), "nothing of the app is left");
});
Test("Application installer rejects reserved destination roots", () => Throws<InvalidDataException>(() => new ApplicationInstaller(Path.GetPathRoot(root)!)));
Test("Application installation refuses unknown existing files", () =>
{
    var source = ReleaseFixture("existing", "1", "first"); var target = Path.Combine(root, "app-install/existing"); Directory.CreateDirectory(target); AtomicFile.WriteText(Path.Combine(target, "app.bin"), "mine");
    Throws<IOException>(() => new ApplicationInstaller(target).Install(source)); Require(File.ReadAllText(Path.Combine(target, "app.bin")) == "mine");
});
Test("Back to stock DCS merges owned settings back and keeps later graphics edits", () =>
{
    var path = Make("lua-merge/options.lua", Lua); var patched = LuaOptions.Patch(Lua, new Dictionary<string, object> { ["VR.enable"] = true, ["VR.openxr_eyeGaze"] = true });
    var before = new LuaOptions(Lua); var after = new LuaOptions(patched);
    var changes = new[] { "VR.enable", "VR.openxr_eyeGaze" }.Select(k => new LuaValueChange(k, before.Get(k.Split('.')), after.Get(k.Split('.'))!)).ToArray();
    var store = new OriginalsStore(Path.Combine(root, "originals/lua-merge")); store.Apply(new("lua", "Lua test", [new(path, Hashing.FileSha256(path), Encoding.UTF8.GetBytes(patched), "options", changes)], new Dictionary<string, string>(), "fixture"));
    AtomicFile.WriteText(path, File.ReadAllText(path).Replace("maxFPS=89", "maxFPS=120")); Require(store.RestoreOriginals().Complete);
    var result = new LuaOptions(File.ReadAllText(path)); Require(result.Get("VR", "enable") == "false"); Require(result.Get("VR", "openxr_eyeGaze") is null); Require(result.Get("graphics", "maxFPS") == "120"); Require(File.ReadAllText(path).Contains("preserve comment"));
});
Test("Back to stock DCS keeps an owned setting the pilot edited since, never refusing", () =>
{
    var path = Make("lua-conflict/options.lua", Lua); var change = new LuaValueChange("graphics.Upscaling", "\"DLSS\"", "\"DLSS\""); var store = new OriginalsStore(Path.Combine(root, "originals/lua-conflict"));
    store.Apply(new("lua", "Lua test", [new(path, Hashing.FileSha256(path), Encoding.UTF8.GetBytes(Lua), "options", [change])], new Dictionary<string, string>(), "fixture"));
    AtomicFile.WriteText(path, Lua.Replace("\"DLSS\"", "\"FSR\"").Replace("maxFPS=89", "maxFPS=120")); Require(store.RestoreOriginals().Complete);
    // 0.7: the pilot's later value stays (before, Back to stock DCS overwrote it with the original).
    Require(new LuaOptions(File.ReadAllText(path)).Get("graphics", "Upscaling") == "\"FSR\"" && new LuaOptions(File.ReadAllText(path)).Get("graphics", "maxFPS") == "120");
});
Test("Back to stock DCS recognizes equivalent Lua string quoting", () =>
{
    var path = Make("lua-quotes/options.lua", Lua); var change = new LuaValueChange("graphics.Upscaling", "\"DLSS\"", "\"DLSS\""); var store = new OriginalsStore(Path.Combine(root, "originals/lua-quotes"));
    store.Apply(new("lua", "Lua test", [new(path, Hashing.FileSha256(path), Encoding.UTF8.GetBytes(Lua), "options", [change])], new Dictionary<string, string>(), "fixture"));
    var quoted = Lua.Replace("\"DLSS\"", "'DLSS'").Replace("maxFPS=89", "maxFPS=120"); AtomicFile.WriteText(path, quoted); Require(store.RestoreOriginals().Complete); Require(File.ReadAllText(path) == quoted, "An equivalent value is left exactly as written");
});
Test("Back to stock DCS puts the whole original back when options.lua can no longer be read, without executing it", () =>
{
    var path = Make("lua-execution/options.lua", Lua); var change = new LuaValueChange("VR.enable", "false", "true"); var store = new OriginalsStore(Path.Combine(root, "originals/lua-execution"));
    store.Apply(new("lua", "Lua test", [new(path, Hashing.FileSha256(path), Encoding.UTF8.GetBytes(Lua.Replace("enable=false", "enable=true")), "options", [change])], new Dictionary<string, string>(), "fixture"));
    AtomicFile.WriteText(path, "options={}\nos.execute('unsupported')"); Require(store.RestoreOriginals().Complete); Require(File.ReadAllText(path) == Lua);
    Require(File.ReadAllText(store.LogPath).Contains("could not be read"));
});
Test("Combined profiles opt into the bounded focus adapter", () =>
{
    foreach (var p in ProfilePresets.All.Where(p => p.QuadFocusAdapter))
    {
        Require(p.UsesQuadFocus && p.NeuralRendering && p.FrameGen == FrameGeneration.Nvidia);
        var issues = ProfileValidation.Validate(p with { NeuralRuntimePath = "nvngx_dlssnr.dll" });
        Require(!issues.Any(i => i.Severity == IssueSeverity.Error));
    }
});
Test("Focus adapter rejects unverified alternative compositors", () => Require(ProfileValidation.Validate(new() { QuadViews = QuadProvider.QuadViewsFoveated, QuadFocusAdapter = true, NeuralRendering = true, QuadViewsLayerDirectory = "alternative" }).Any(i => i.Code == "quad-adapter-provider")));
Test("Focus configuration avoids nested foveation and duplicate peripheral processing", () =>
{
    var ini = ConfigurationWriters.Cheeky(ProfilePresets.All[5] with { QuadNeuralEdgeFade = false });
    foreach (var field in new[] { "PeripheralDlaa=0", "Width=1", "Height=1", "CenterMode=0", "AutoStereoAlignment=0", "NrFoveated=0", "NrUseSrFoveation=0", "D3D11D3D12Transport=1" }) Require(ini.Split('\n').Any(l => l.Trim() == field), field);
});
Test("DLSS 5 area writes a central feathered NR region only with the focus adapter", () =>
{
    bool Has(VrProfile p, params string[] fields) { var lines = ConfigurationWriters.Cheeky(p).Split('\n').Select(l => l.Trim()).ToHashSet(); return fields.All(lines.Contains); }
    var focus = ProfilePresets.All[5] with { NeuralBeforeUpscaling = false, NeuralRuntimePath = "nvngx_dlssnr.dll" };
    Require(focus.NeuralFocusArea == 100 && !focus.UsesCentralNeuralArea, "Whole focus area is the default");
    Require(Has(focus with { QuadNeuralEdgeFade = false }, "NrFoveated=0", "NrUseSrFoveation=0", "NrWidth=1", "NrHeight=1", "Enabled=0", "PeripheralDlaa=0"), "Whole focus area keeps whole-view NR");
    // By default the whole-area DLSS 5 fades out with the Quad Views edge band (round or rectangular), capped at 0.45.
    Require(focus.UsesNeuralEdgeFade && Has(focus with { QuadEdgeBlend = 0.1, QuadRoundFocus = true }, "NrFoveated=1", "NrUseSrFoveation=0", "NrWidth=1", "NrHeight=1", "NrRoundness=1", "NrTransitionWidth=0.2", "Enabled=0"), "Edge fade, round");
    Require(Has(focus with { QuadEdgeBlend = 0.3, QuadRoundFocus = false }, "NrFoveated=1", "NrRoundness=0", "NrTransitionWidth=0.45"), "Edge fade, rectangle, capped");
    Require(Has(focus with { QuadEdgeBlend = 0 }, "NrFoveated=0") && !(focus with { QuadEdgeBlend = 0 }).UsesNeuralEdgeFade, "A sharp Quad Views edge keeps whole-view NR");
    foreach (var area in new[] { 90, 80, 70, 50 })
        Require(Has(focus with { NeuralFocusArea = area }, "NrFoveated=1", "NrUseSrFoveation=0", $"NrWidth=0.{area / 10}", $"NrHeight=0.{area / 10}",
            focus.QuadRoundFocus ? "NrRoundness=1" : "NrRoundness=0", "NrTransitionWidth=0.12", "Enabled=0", "PeripheralDlaa=0", "CenterMode=0", "AutoStereoAlignment=0", "NrProcessingOrder=0"), "Central " + area + "%");
    Require(!(focus with { NeuralRendering = false, NeuralFocusArea = 70 }).UsesCentralNeuralArea, "The area applies only to DLSS 5");
    Require(Has(focus with { FoveatedDlss = true, NeuralFocusArea = 70 }, "Enabled=0", "NrFoveated=1", "NrWidth=0.7"), "Foveated Super Resolution never runs on the focus views");
    var stereo = ProfilePresets.All[3] with { NeuralFocusArea = 50 };
    Require(!stereo.UsesCentralNeuralArea && Has(stereo, "NrFoveated=1", "NrUseSrFoveation=1", "NrWidth=0.57", "NrHeight=0.34"), "Stereo NR coverage is unchanged");
    Require(!ProfileValidation.Validate(focus with { NeuralFocusArea = 70 }).Any(i => i.Code == "neural-area"));
    foreach (var invalidArea in new[] { 0, 60, 101 }) Require(ProfileValidation.Validate(focus with { NeuralFocusArea = invalidArea }).Any(i => i.Code == "neural-area" && i.Severity == IssueSeverity.Error), "Rejects " + invalidArea);
    var saved = focus with { NeuralFocusArea = 70 };
    Require(JsonData.Deserialize<VrProfile>(JsonData.Serialize(saved)) == saved && JsonData.Serialize(saved).Contains("\"neuralFocusArea\": 70"));
    var legacy = System.Text.Json.Nodes.JsonNode.Parse(JsonData.Serialize(focus))!.AsObject(); legacy.Remove("neuralFocusArea");
    Require(JsonData.Deserialize<VrProfile>(legacy.ToJsonString()).NeuralFocusArea == 100, "Profiles saved before the option load as whole focus area");
});
Test("Focus adapter fails closed when adapted binaries are missing", () =>
{
    var exe = Make("missing-adapter/bin/DCS.exe", "fixture"); var options = Make("missing-adapter/options.lua", Lua);
    var runtime = Make("missing-adapter/runtime.json", "{\"runtime\":{\"library_path\":\"runtime.dll\"}}"); Make("missing-adapter/runtime.dll", "fixture");
    var p = new VrProfile { QuadViews = QuadProvider.QuadViewsFoveated, QuadFocusAdapter = true, NeuralRendering = true };
    Throws<InvalidDataException>(() => new DeploymentPlanner(new(null, "unused", "unused")).Build(p, new() { DcsExecutable = exe, OptionsPath = options, PimaxRuntime = runtime }, Path.Combine(root, "missing-adapter/managed")));
});
foreach (var runtimeKind in new[] { RuntimeKind.Pimax, RuntimeKind.SboysSteamVr })
    Test("Combined focus deployment and restoration " + runtimeKind, () =>
    {
        // Cheeky runs with Quad Views only for DLSS 5, whose signed runtime file is never in the repository.
        if (RealNeuralRuntime() is not { } neuralRuntime) { Skip("no signed nvngx_dlssnr.dll (set DCSVR_TEST_NEURAL_PATH)"); return; }
        var dir = "combined-" + runtimeKind; var exe = Make(dir + "/bin/DCS.exe", "fixture"); var options = Make(dir + "/options.lua", Lua);
        var runtime = Make(dir + "/runtime.json", "{\"runtime\":{\"library_path\":\"runtime.dll\"}}"); Make(dir + "/runtime.dll", "fixture");
        var ofxr = new ComponentCache(Path.Combine(root, dir + "/cache")).Import(PackageCatalog.Get("ofxr"), Path.Combine(workspace, ".cache/packages", PackageCatalog.Get("ofxr").ArchiveName));
        var upstream = Path.Combine(workspace, ".cache/packages/cheeky");
        var focus = Path.Combine(root, dir + "/focus"); Directory.CreateDirectory(Path.Combine(focus, "CheekyFoveatedDLSS"));
        File.Copy(Path.Combine(upstream, "dxgi.dll"), Path.Combine(focus, "dxgi.dll"));
        foreach (var name in new[] { "CheekyFoveatedDLSSHost.dll", "CheekyFoveatedDLSSRuntime.dll" }) File.Copy(Path.Combine(workspace, "artifacts/native/cheeky/bin/Release/CheekyFoveatedDLSS", name), Path.Combine(focus, "CheekyFoveatedDLSS", name));
        var p = new VrProfile { Runtime = runtimeKind, QuadViews = QuadProvider.QuadViewsFoveated, QuadFocusAdapter = true, NeuralRendering = true, NeuralRuntimePath = neuralRuntime, FrameGen = FrameGeneration.Nvidia, Gaze = runtimeKind == RuntimeKind.Pimax ? GazeMode.EyeTracked : GazeMode.Fixed };
        var inv = new InventorySnapshot { DcsExecutable = exe, OptionsPath = options, PimaxRuntime = runtime, SteamVrRuntime = runtime };
        var plan = new DeploymentPlanner(new(ofxr, null, Path.Combine(workspace, "artifacts/native/cheeky/bin/Release/CheekyOpenXRLayer.dll"), Path.Combine(workspace, "external/quadviews/bin/x64/Release"), focus, DeferredOfxr)).Build(p, inv, Path.Combine(root, dir + "/managed"));
        Require(plan.LaunchEnvironment["DCSVR_QUAD_FOCUS"] == "1");
        Require(plan.LaunchEnvironment["DCSVR_DIAG_HOTKEY"] == "123:6" && plan.LaunchEnvironment["DCSVR_DIAG_OVERLAY"] == "0" && plan.LaunchEnvironment["DCSVR_NR_HOTKEY"] == NeuralHotkeys.Environment(p.NeuralToggleKey));
        Require(plan.LaunchEnvironment["XR_ENABLE_API_LAYERS"] == "XR_APILAYER_CHEEKY_foveated_dlss;XR_APILAYER_MBUCCHIA_quad_views_foveated;XR_APILAYER_XRFrameBridge_diagnostic");
        // Ultraleap hand tracking installed: below Quad Views (GitHub #20), above OFXR (GitHub #35).
        var handsDll = Make(dir + "/ultraleap/UltraleapHandTracking.dll", "fixture");
        var handsManifest = Make(dir + "/ultraleap/UltraleapHandTracking.json", "{\"file_format_version\":\"1.0.0\",\"api_layer\":{\"name\":\"XR_APILAYER_ULTRALEAP_hand_tracking\",\"library_path\":\"UltraleapHandTracking.dll\",\"api_version\":\"1.0\",\"implementation_version\":\"1\",\"description\":\"fixture\",\"disable_environment\":\"DISABLE_XR_APILAYER_ULTRALEAP_hand_tracking\"}}");
        var withHands = new DeploymentPlanner(new(ofxr, null, Path.Combine(workspace, "artifacts/native/cheeky/bin/Release/CheekyOpenXRLayer.dll"), Path.Combine(workspace, "external/quadviews/bin/x64/Release"), focus, DeferredOfxr))
            .Build(p, inv with { Layers = [new("LocalMachine", handsManifest, true, "XR_APILAYER_ULTRALEAP_hand_tracking", handsDll, true)] }, Path.Combine(root, dir + "/managed-hands"));
        Require(withHands.LaunchEnvironment["XR_ENABLE_API_LAYERS"] == "XR_APILAYER_CHEEKY_foveated_dlss;XR_APILAYER_MBUCCHIA_quad_views_foveated;XR_APILAYER_ULTRALEAP_hand_tracking;XR_APILAYER_XRFrameBridge_diagnostic", withHands.LaunchEnvironment["XR_ENABLE_API_LAYERS"]);
        var runtimeFile = plan.Files.Single(f => f.Path.EndsWith("CheekyFoveatedDLSSRuntime.dll")); Require(Hashing.BytesSha256(runtimeFile.Content) == Hashing.FileSha256(Path.Combine(focus, "CheekyFoveatedDLSS/CheekyFoveatedDLSSRuntime.dll")));
        var store = new OriginalsStore(Path.Combine(root, dir + "/originals")); store.Apply(plan); Require(store.RestoreOriginals().Complete); Require(File.ReadAllText(options) == Lua);
    });
Test("Service validates profile errors before importing packages", () =>
{
    var state = Path.Combine(root, "early-validation/state"); var service = new ControlService(Path.Combine(root, "missing-distribution"), state);
    try { service.Preview(ProfilePresets.All[5], new()); throw new Exception("Invalid profile accepted"); }
    catch (InvalidDataException e) { Require(e.Message.Contains("nvngx_dlssnr.dll") && !e.Message.Contains("experimental mode")); }
    Require(!Directory.Exists(Path.Combine(state, "cache")));
});
(ControlService Service, string Runtime, string Library, string Options, string Exe) LaunchFixture(string name)
{
    var prefix = "launch-check/" + name;
    var exe = Make(prefix + "/bin/DCS.exe", "Never execute this fixture"); var options = Make(prefix + "/options.lua", Lua);
    var library = Make(prefix + "/runtime.dll", "Never load this fixture"); var runtime = Make(prefix + "/runtime.json", "{\"runtime\":{\"library_path\":\"runtime.dll\"}}");
    var service = new ControlService(root, Path.Combine(root, prefix, "state"));
    service.Apply(service.Preview(new(), new() { DcsExecutable = exe, OptionsPath = options, PimaxRuntime = runtime }));
    return (service, runtime, library, options, exe);
}
Test("Applied launch contract validates without executing DCS", () =>
{
    var f = LaunchFixture("valid"); var start = f.Service.PrepareLaunchApplied(); Require(start.FileName == f.Exe);
    Require(start.WorkingDirectory == Path.GetDirectoryName(f.Exe)); Require(start.Environment["XR_RUNTIME_JSON"] == f.Runtime);
    Require(!start.UseShellExecute && start.Environment["DCSVR_QUAD_FOCUS"] == "0");
});
Test("Launch accepts unrelated Lua edits and rejects owned-setting edits", () =>
{
    var f = LaunchFixture("lua-edits"); AtomicFile.WriteText(f.Options, File.ReadAllText(f.Options).Replace("maxFPS=89", "maxFPS=120"));
    Require(f.Service.PrepareLaunchApplied().FileName == f.Exe);
    AtomicFile.WriteText(f.Options, File.ReadAllText(f.Options).Replace("enable=true", "enable=false")); Throws<IOException>(() => f.Service.PrepareLaunchApplied());
});
foreach (var manifest in new[] { true, false })
    Test("Launch rejects changed external " + (manifest ? "runtime manifest" : "runtime library"), () =>
    {
        var f = LaunchFixture(manifest ? "manifest-changed" : "library-changed"); AtomicFile.WriteText(manifest ? f.Runtime : f.Library, "changed");
        Throws<IOException>(() => f.Service.PrepareLaunchApplied());
    });
Test("Launch refuses missing executable", () => { var f = LaunchFixture("missing-exe"); File.Delete(f.Exe); Throws<IOException>(() => f.Service.PrepareLaunchApplied()); });
Test("An interrupted apply leaves no applied profile to launch; Launch DCS applies again and launches", () =>
{
    var f = LaunchFixture("interrupted"); var inventory = new InventorySnapshot { DcsExecutable = f.Exe, OptionsPath = f.Options, PimaxRuntime = f.Runtime };
    try { f.Service.Originals.Apply(f.Service.Preview(new() { FpsLimit = FpsLimitMode.Custom, RenderedFpsCap = 61 }, inventory), i => { if (i == 1) throw new IOException("Injected failure"); }); } catch (IOException) { }
    Throws<InvalidOperationException>(() => f.Service.PrepareLaunchApplied());
    var (sync, start) = f.Service.SyncAndPrepareLaunch(new(), inventory);
    Require(sync.Kind == LaunchSyncKind.Applied && start.FileName == f.Exe && f.Service.RestoreOriginals().Complete && File.ReadAllText(f.Options) == Lua);
});
Test("Legacy launch profiles remain readable", () => Require(JsonData.Deserialize<LaunchConfiguration>("{\"executable\":\"DCS.exe\",\"environment\":{}}").Dependencies is null));
Test("Software coverage cap is explicit and does not change profile values", () =>
{
    var p = new VrProfile { QuadViews = QuadProvider.QuadViewsFoveated, FoveaWidth = 1, FoveaHeight = 1 };
    Require(ProfileValidation.Validate(p).Any(i => i.Code == "quad-coverage-cap")); Require(p.FoveaWidth == 1 && p.FoveaHeight == 1);
});
Test("Profiles without quality fields get the default quality values", () =>
{
    var p = JsonData.Deserialize<VrProfile>("{\"id\":\"legacy\"}");
    Require(p.QuadFocusScale == 1.125 && p.PeripheralScale == .19 && p.FoveaWidth == .57 && p.FoveaHeight == .34 && p.QuadSharpening == .7 && p.QuadEdgeBlend == .2 && p.FlowPreset == NvidiaFlowPreset.Medium && !p.BidirectionalFlow);
});
Test("Custom quality controls target supported provider fields", () =>
{
    var p = new VrProfile { QuadFocusScale = 1.25, QuadSharpening = .45, QuadEdgeBlend = .15, FlowPreset = NvidiaFlowPreset.Slow, BidirectionalFlow = true, NvidiaFlowScale = 100 };
    var quad = ConfigurationWriters.QuadViews(p); var flow = ConfigurationWriters.Ofxr(p);
    Require(quad.Contains("focus_multiplier=1.25") && quad.Contains("sharpen_focus_view=0.45") && quad.Contains("smoothen_focus_view_edges=0.15") && quad.Contains("focus_view_shape=2"));
    Require(flow.Contains("nvidia_preset=slow") && flow.Contains("nvidia_bidirectional=1") && flow.Contains("nvidia_input_scale=100"));
    Require(JsonData.Deserialize<VrProfile>(JsonData.Serialize(p)) == p);
});
Test("Invalid quality controls cannot be deployed", () =>
{
    var invalid = new[] { new VrProfile { QuadFocusScale = double.NaN }, new VrProfile { QuadFocusScale = 2.01 }, new VrProfile { QuadSharpening = -1 },
        new VrProfile { QuadEdgeBlend = .51 }, new VrProfile { FrameGen = FrameGeneration.Nvidia, FlowPreset = (NvidiaFlowPreset)99 } };
    foreach (var p in invalid) Require(ProfileValidation.Validate(p).Any(i => i.Severity == IssueSeverity.Error));
});
Test("Steam libraries detect escaped paths and ignore app IDs", () =>
{
    var steam = Path.GetFullPath(Path.Combine(root, "steam-discovery")); var library = Path.GetFullPath(Path.Combine(root, "steam-library"));
    Make("steam-discovery/steamapps/libraryfolders.vdf", "\"libraryfolders\" { \"0\" { \"path\" \"" + library.Replace("\\", "\\\\") + "\" \"apps\" { \"250820\" \"1234\" } } }");
    Require(WindowsInventory.SteamLibraries(steam).SequenceEqual(new[] { steam, library }));
});
Test("Driver checks distinguish registration, missing DLL and SteamVR blocking", () =>
{
    var directory = Path.Combine(root, "registered-driver"); Make("registered-driver/driver.vrdrivermanifest", "{\"name\":\"CustomHeadsetOpenVR\"}");
    var config = Path.Combine(root, "driver-config");
    var registration = Make("driver-registration.json", JsonData.Serialize(new { external_drivers = new[] { directory }, config = new[] { config } }));
    var facts = WindowsInventory.ReadDrivers(registration, null, []); Require(facts.Count == 1 && !facts[0].LibraryExists && !facts[0].Blocked);
    var dll = Path.Combine(directory, "bin/win64/driver_CustomHeadsetOpenVR.dll"); Directory.CreateDirectory(Path.GetDirectoryName(dll)!);
    File.Copy(Path.Combine(workspace, "artifacts/native/cheeky/bin/Release/CheekyOpenXRLayer.dll"), dll);
    Make("driver-config/steamvr.vrsettings", "{\"driver_CustomHeadsetOpenVR\":{\"blocked_by_safe_mode\":true}}");
    facts = WindowsInventory.ReadDrivers(registration, null, []); Require(facts[0].LibraryExists && facts[0].Blocked);
});
Test("Readiness rejects absent Sboys registration and gaze instead of claiming success", () =>
{
    var p = new VrProfile { Runtime = RuntimeKind.SboysSteamVr, QuadViews = QuadProvider.QuadViewsFoveated };
    var report = Readiness.Check(p, new(), new ControlService(root, Path.Combine(root, "readiness-missing/state")));
    Require(!report.CanPrepare && report.Checks.Any(c => c.Id == "sboys-registration" && c.State == CheckState.Error) && report.Checks.Any(c => c.Id == "gaze-bridge" && c.State == CheckState.Error));
});
Test("Readiness accepts registered driver and enabled gaze DLL as file facts only", () =>
{
    var dll = Path.Combine(workspace, "artifacts/native/cheeky/bin/Release/CheekyOpenXRLayer.dll");
    var p = new VrProfile { Runtime = RuntimeKind.SboysSteamVr, QuadViews = QuadProvider.QuadViewsFoveated };
    var report = Readiness.Check(p, new() { Drivers = [new("CustomHeadsetOpenVR", root, true, false)], Layers = [new("Fixture", Make("readiness-present/gaze.json", "{\"file_format_version\":\"1.0.0\",\"api_layer\":{\"name\":\"XR_APILAYER_MBUCCHIA_eye_trackers\",\"library_path\":\"x.dll\",\"api_version\":\"1.0\",\"disable_environment\":\"DISABLE_XR_APILAYER_MBUCCHIA_eye_trackers\"}}"), true, "XR_APILAYER_MBUCCHIA_eye_trackers", dll, true)] }, new ControlService(root, Path.Combine(root, "readiness-present/state")));
    Require(report.Checks.Single(c => c.Id == "sboys-registration").State == CheckState.Pass && report.Checks.Single(c => c.Id == "gaze-bridge").State == CheckState.Pass);
    Require(report.Checks.All(c => c.Id != "sboys-tracking")); // tracking does not change deployment
});
Test("Readiness rejects a Sboys beta driver when preparing the pinned release", () =>
{
    var p = new VrProfile { Runtime = RuntimeKind.SboysSteamVr, Gaze = GazeMode.Fixed };
    var report = Readiness.Check(p, new() { Drivers = [new("CustomHeadsetOpenVR", root, true, false, "1.3.0-beta.2")] }, new ControlService(root, Path.Combine(root, "readiness-beta/state")));
    Require(report.Checks.Single(c => c.Id == "sboys-version").State == CheckState.Error && !report.CanPrepare);
});
Test("Fixed focus avoids a gaze dependency without silently switching mode", () =>
{
    var p = new VrProfile { Runtime = RuntimeKind.SboysSteamVr, Gaze = GazeMode.Fixed };
    var report = Readiness.Check(p, new(), new ControlService(root, Path.Combine(root, "readiness-fixed/state")));
    Require(report.Checks.All(c => c.Id != "gaze-bridge") && p.Gaze == GazeMode.Fixed);
});
Test("Package acquisition verifies an imported official archive and rejects altered input", () =>
{
    var package = PackageCatalog.Get("sboys"); var cache = Path.Combine(root, "acquisition/cache");
    var archive = PackageAcquisition.Acquire(package, cache, Path.Combine(workspace, ".cache/packages", package.ArchiveName)).GetAwaiter().GetResult();
    Require(Hashing.FileSha256(archive) == package.Sha256);
    var bad = Make("acquisition/bad.zip", "bad"); Throws<InvalidDataException>(() => PackageAcquisition.Acquire(package, cache, bad).GetAwaiter().GetResult());
    Require(Hashing.FileSha256(archive) == package.Sha256);
});
Test("Downloaded package checks its digest before committing cache bytes", () =>
{
    var bytes = System.Text.Encoding.UTF8.GetBytes("verified fixture archive");
    var package = new ComponentPackage("fixture", "1", "fixture.zip", "https://example.invalid/fixture.zip", Hashing.BytesSha256(bytes), "MIT", "fixture");
    var cache = Path.Combine(root, "network-fixture/cache");
    using var client = new HttpClient(new FixtureHttpHandler(bytes));
    var path = PackageAcquisition.Acquire(package, cache, client: client).GetAwaiter().GetResult(); Require(File.ReadAllBytes(path).SequenceEqual(bytes));
    AtomicFile.WriteText(path, "corrupt old cache"); using var badClient = new HttpClient(new FixtureHttpHandler([1, 2, 3]));
    Throws<InvalidDataException>(() => PackageAcquisition.Acquire(package, cache, client: badClient).GetAwaiter().GetResult());
    Require(File.ReadAllText(path) == "corrupt old cache");
});
Test("Runtime preflight rejects a non-PE or x86 DLL", () =>
{
    var dll = Make("readiness-bad/runtime.dll", "stub"); var runtime = Make("readiness-bad/runtime.json", JsonData.Serialize(new { runtime = new { library_path = dll } }));
    var report = Readiness.Check(new VrProfile { QuadViews = QuadProvider.None }, new() { PimaxRuntime = runtime }, new ControlService(root, Path.Combine(root, "readiness-bad/state")));
    Require(report.Checks.Single(c => c.Id == "runtime").State == CheckState.Error && !NativeBinary.IsX64(dll));
});
(ControlService Service, string Options, string Autoexec, ApplyPlan Plan) PacingFixture(string name, VrProfile profile, bool missingCap = false, bool legacyCap = false)
{
    var prefix = "pacing/" + name; var state = Path.Combine(root, prefix + "/state");
    var exe = Make(prefix + "/bin/DCS.exe", "Never execute this fixture");
    var options = Make(prefix + "/options.lua", missingCap ? "options={graphics={Upscaling=\"DLSS\"},VR={enable=false}}" : Lua.Replace("maxFPS=89", "maxFPS=89, sync=true"));
    var runtime = Make(prefix + "/runtime.json", "{\"runtime\":{\"library_path\":\"runtime.dll\"}}"); Make(prefix + "/runtime.dll", "Never load this fixture");
    Make("pacing-provider/ofxr/XR_APILAYER_XRFrameBridge_diagnostic.dll", "Never load this fixture");
    var autoexec = Path.Combine(root, prefix + "/autoexec.cfg"); if (legacyCap) AtomicFile.WriteText(autoexec, "-- legacy cap\nmax_fps = 35;");
    var service = new ControlService(root, state);
    var plan = new DeploymentPlanner(new(Path.Combine(root, "pacing-provider"), null, null)).Build(profile,
        new() { DcsExecutable = exe, OptionsPath = options, PimaxRuntime = runtime, SteamVrRuntime = runtime }, service.ManagedRoot);
    return (service, options, autoexec, plan);
}
foreach (var route in new[] { RuntimeKind.Pimax, RuntimeKind.SboysSteamVr })
foreach (var mode in Enum.GetValues<FpsLimitMode>())
    Test($"{route} framegen {mode} cap applies and restores without quality changes", () =>
    {
        var p = new VrProfile { Id = "fps-" + route + "-" + mode, Runtime = route, QuadViews = QuadProvider.None, FrameGen = FrameGeneration.Nvidia,
            FpsLimit = mode, HeadsetRefreshHz = 90, RenderedFpsCap = 47.5, DisableDcsVSync = mode != FpsLimitMode.Preserve, NeuralIntensity = .423456789 };
        var f = PacingFixture(route + "-" + mode, p); var original = File.ReadAllText(f.Options);
        var changes = f.Plan.Files.Single(file => file.Path == f.Options).LuaChanges!;
        // The profile uses frame generation only when needed (the default), so Keep writes the refresh rate too.
        Require(changes.Any(c => c.Path == "graphics.maxFPS"));
        var journal = f.Service.Apply(f.Plan); var lua = new LuaOptions(File.ReadAllText(f.Options));
        // Match refresh with Auto and frame generation only when needed (the defaults) is the full refresh rate.
        var expected = mode == FpsLimitMode.Preserve ? 90 : mode == FpsLimitMode.RuntimeHeadroom ? 300 : mode == FpsLimitMode.MatchRefresh ? 90 : 47.5;
        Require(FramePacing.PositiveNumber(lua.Get("graphics", "maxFPS")) == expected);
        Require(lua.Get("graphics", "sync") == (mode == FpsLimitMode.Preserve ? "true" : "false"));
        Require(f.Service.PrepareLaunchApplied().FileName.EndsWith("DCS.exe"));
        var saved = f.Plan.Files.Single(file => file.Path.EndsWith("profile.json")); Require(JsonData.Deserialize<VrProfile>(Encoding.UTF8.GetString(saved.Content)) == p);
        Require(f.Service.RestoreOriginals().Complete && File.ReadAllText(f.Options) == original);
    });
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
Test("Legacy profiles default to preserving all FPS controls", () =>
{
    var p = JsonData.Deserialize<VrProfile>("{\"schemaVersion\":1,\"id\":\"legacy\",\"name\":\"Legacy\"}");
    Require(p.FpsLimit == FpsLimitMode.Preserve && !p.DisableDcsVSync);
});
Test("Disabling framegen removes the half-refresh cap", () =>
{
    var p = new VrProfile { FpsLimit = FpsLimitMode.MatchRefresh, HeadsetRefreshHz = 90 };
    Require(FramePacing.RequestedCap(p) == 90 && FramePacing.RequestedCap(p with { FrameGen = FrameGeneration.FidelityFx, FrameGenFactor = 2 }) == 45);
    var f = PacingFixture("fg-off", p); var journal = f.Service.Apply(f.Plan); Require(new LuaOptions(File.ReadAllText(f.Options)).Get("graphics", "maxFPS") == "90"); Require(f.Service.RestoreOriginals().Complete);
});
Test("Fractional refresh preserves half-rate precision", () => Require(FramePacing.RequestedCap(new() { FpsLimit = FpsLimitMode.MatchRefresh, HeadsetRefreshHz = 89.5, FrameGen = FrameGeneration.Nvidia, FrameGenFactor = 2 }) == 44.75));
Test("FPS settings reject nonfinite rates and unrecognized modes", () =>
{
    foreach (var p in new[] { new VrProfile { HeadsetRefreshHz = double.NaN }, new() { HeadsetRefreshHz = 49 }, new() { RenderedFpsCap = double.PositiveInfinity }, new() { RenderedFpsCap = 29 }, new() { FpsLimit = (FpsLimitMode)90 } })
        Require(ProfileValidation.Validate(p).Any(i => i.Severity == IssueSeverity.Error));
});
Test("FPS ceiling distinguishes fresh frames from the selected refresh", () =>
{
    var p = new VrProfile { FrameGen = FrameGeneration.Nvidia, FrameGenFactor = 2, FpsLimit = FpsLimitMode.Custom, RenderedFpsCap = 30, HeadsetRefreshHz = 90 };
    var plan = FramePacing.Describe(p); Require(plan.RequiredRenderedFps == 45 && plan.ConfiguredOutputCeiling == 60);
    Require(FramePacing.Checks(p, new()).Any(c => c.Id == "fps-under-target" && c.State == CheckState.Warning));
    Require(FramePacing.Describe(p with { RenderedFpsCap = 300 }).ConfiguredOutputCeiling == 90);
});
Test("Frame generation only when needed: default with Auto, adaptive_cadence and a full-refresh Match refresh", () =>
{
    bool Cadence(VrProfile p, int on) => ConfigurationWriters.Ofxr(p).ReplaceLineEndings("\n").Split('\n').Contains("adaptive_cadence=" + on);
    var fg = new VrProfile { FrameGen = FrameGeneration.Nvidia, HeadsetRefreshHz = 90 };
    Require(fg.FrameGenAdaptiveCadence && fg.FrameGenFactor == VrProfile.FrameGenAuto && fg.UsesAdaptiveCadence && Cadence(fg, 1), "default FG Nvidia Auto writes adaptive_cadence=1");
    Require(!(fg with { FrameGenFactor = 3 }).UsesAdaptiveCadence && Cadence(fg with { FrameGenFactor = 3 }, 0) && Cadence(fg with { FrameGenFactor = 2 }, 0), "a pinned 2× or 3× writes 0");
    Require(Cadence(fg with { FrameGenAdaptiveCadence = false }, 0), "the toggle off writes 0");
    // Stop generating (issue #17, OFXR 0070): cadence_preference 0 steady (the default), 1 balanced, 2 prefer refresh rate;
    // 0 whenever Only when needed is not in use, so the layer keeps its old rule there.
    bool Preference(VrProfile p, int value) => ConfigurationWriters.Ofxr(p).ReplaceLineEndings("\n").Split('\n').Contains("cadence_preference=" + value);
    Require(fg.FrameGenPassThrough == PassThroughPreference.Balanced && Preference(fg with { FrameGenPassThrough = PassThroughPreference.Steady }, 0) && Preference(fg with { FrameGenPassThrough = PassThroughPreference.Balanced }, 1)
        && Preference(fg with { FrameGenPassThrough = PassThroughPreference.PreferRefresh }, 2), "Stop generating writes cadence_preference");
    Require(Preference(fg with { FrameGenAdaptiveCadence = false }, 0) && Preference(fg with { FrameGenFactor = 2, FrameGenPassThrough = PassThroughPreference.PreferRefresh }, 0)
        && Preference(new VrProfile(), 0) && Preference(fg with { FrameGenPassThrough = (PassThroughPreference)9 }, 0), "cadence_preference is 0 without Only when needed or with an unknown value");
    // No cadence_one_wait key: the trial (fork patch 0074, flown 2026-11-11) put DCS behind the presenter and was removed.
    Require(!ConfigurationWriters.Ofxr(fg).Contains("cadence_one_wait", StringComparison.Ordinal), "The removed trial key is not written");
    Require(ProfileValidation.Validate(fg with { FrameGenPassThrough = (PassThroughPreference)9 }).Any(i => i.Code == "framegen-pass-through" && i.Severity == IssueSeverity.Error)
        && ProfileValidation.Validate(fg).All(i => i.Code != "framegen-pass-through"), "An unknown Stop generating value is an error");
    Require(JsonData.Deserialize<VrProfile>("{\"schemaVersion\":1,\"id\":\"legacy\",\"name\":\"Legacy\"}").FrameGenPassThrough == PassThroughPreference.Balanced
        && JsonData.Deserialize<VrProfile>("{\"schemaVersion\":1,\"id\":\"x\",\"name\":\"X\",\"frameGenPassThrough\":\"Balanced\"}").FrameGenPassThrough == PassThroughPreference.Balanced, "A profile saved before the option gets Steady; Balanced is kept");
    Require(VrProfile.PassThroughShare(PassThroughPreference.Steady) == 0.80 && VrProfile.PassThroughShare(PassThroughPreference.Balanced) == 1.10 && VrProfile.PassThroughShare(PassThroughPreference.PreferRefresh) == 1.25
        && FramegenShare.PassThroughLimitMs(90, PassThroughPreference.Balanced) == 12.2 && FramegenShare.PassThroughLimitMs(90, PassThroughPreference.PreferRefresh) == 13.9, "The estimate's limit per preference");
    Require(LastFlight.ParseOfxr(["seq=1 ms=0 tid=1 phase=I op=adaptive_switch result=13 dur_us=0 a=0 b=2 c=2", "seq=2 ms=1000 tid=1 phase=I op=latency_status result=12 dur_us=0 a=20000 b=0 c=0"])!.Share is { Preference: PassThroughPreference.PreferRefresh, PassThroughShare: 1.25, Cadence: true }
        && LastFlight.ParseOfxr(["seq=1 ms=0 tid=1 phase=I op=adaptive_switch result=13 dur_us=0 a=0 b=2 c=0", "seq=2 ms=1000 tid=1 phase=I op=latency_status result=12 dur_us=0 a=20000 b=0 c=0"])!.Share is { Preference: PassThroughPreference.Steady, PassThroughShare: 0.80 }, "The flight's preference comes from OFXR's cadence record");
    Require(!(fg with { Desktop = true }).UsesAdaptiveCadence && Cadence(fg with { Desktop = true }, 0) && Cadence(new VrProfile(), 0), "Desktop and frame generation off write 0");
    var match = fg with { FpsLimit = FpsLimitMode.MatchRefresh };
    Require(FramePacing.CapDivider(match) == 1 && FramePacing.RequestedCap(match) == 90 && FramePacing.RequestedCap(match with { FrameGenAdaptiveCadence = false }) == 45, "Match refresh = refresh with cadence, refresh/2 without");
    var plan = FramePacing.Describe(match);
    Require(plan.RequiredRenderedFps == 90 && plan.ConfiguredOutputCeiling == 90 && plan.CapDescription.StartsWith("The full refresh rate; generated frames only", StringComparison.Ordinal) && plan.Note.StartsWith("Calculated, not measured", StringComparison.Ordinal));
    Require(FramePacing.Checks(match, new()).All(c => c.Id is not ("adaptive-cadence-cap" or "fps-under-target")), "Match refresh needs no frame limit check");
    // Keep with frame generation only when needed sets the refresh rate (DCS's own 45 would keep frames always generated);
    // without it, Keep leaves DCS's own limit.
    var preserve = fg with { FpsLimit = FpsLimitMode.Preserve };
    var inventory = new InventorySnapshot { DcsSettings = new Dictionary<string, string> { ["graphics.maxFPS"] = "45" } };
    var checks = FramePacing.Checks(preserve, inventory);
    Require(FramePacing.EffectiveLimit(preserve) == FpsLimitMode.MatchRefresh && FramePacing.RequestedCap(preserve) == 90 && FramePacing.Describe(preserve, inventory).DcsCap == 90
        && checks.All(c => c.Id is not ("adaptive-cadence-cap" or "fps-under-target")), "Keep with cadence writes the refresh rate, no check");
    var keepNoCadence = preserve with { FrameGenAdaptiveCadence = false };
    Require(FramePacing.RequestedCap(keepNoCadence) is null && FramePacing.Describe(keepNoCadence, inventory).DcsCap == 45, "Keep without cadence keeps DCS's own limit");
    Require(FramePacing.Checks(keepNoCadence, inventory).All(c => c.Id != "adaptive-cadence-cap"), "no cadence check without cadence");
    Require(FramePacing.Checks(fg with { FpsLimit = FpsLimitMode.Custom, RenderedFpsCap = 60 }, new()).Any(c => c.Id == "adaptive-cadence-cap"), "a custom limit below the refresh rate too");
    // An old profile.json without the field loads with the new default; an explicit false stays false.
    Require(JsonData.Deserialize<VrProfile>("{\"schemaVersion\":1,\"id\":\"legacy\",\"name\":\"Legacy\"}").FrameGenAdaptiveCadence
        && !JsonData.Deserialize<VrProfile>("{\"schemaVersion\":1,\"id\":\"x\",\"name\":\"X\",\"frameGenAdaptiveCadence\":false}").FrameGenAdaptiveCadence);
});
Test("Pimax Smart Smoothing is read from Pimax Play's runtime settings (GitHub #37)", () =>
{
    var folder = Path.Combine(root, "pimax-runtime-smoothing"); Directory.CreateDirectory(folder);
    var file = Path.Combine(folder, "profile.json");
    var previous = HeadsetRefresh.PimaxRuntimeFolder;
    HeadsetRefresh.PimaxRuntimeFolder = folder;
    try
    {
        CheckState StateOf(VrProfile p) => FramePacing.Checks(p, new()).Single(c => c.Id == "runtime-reprojection").State;
        var fg = new VrProfile { FrameGen = FrameGeneration.Nvidia };
        // The shape Pimax Play writes: an empty key, nulls, the switch among other dbg_ keys.
        File.WriteAllText(file, "{\n   \"\" : null,\n   \"DebugOnly\" : null,\n   \"dbg_asw_enable\" : 0,\n   \"ipd\" : 0.0635\n}\n");
        Require(FramePacing.PimaxSmartSmoothing(folder) == false && StateOf(fg) == CheckState.Pass, "off is read as off");
        Require(FramePacing.Checks(fg, new()).Single(c => c.Id == "runtime-reprojection").Detail.Contains("is off in Pimax Play"));
        File.WriteAllText(file, "{ \"dbg_asw_enable\" : 1 }");
        Require(FramePacing.PimaxSmartSmoothing(folder) == true && StateOf(fg) == CheckState.Warning, "on is a warning");
        // Not read on another route: Virtual Desktop keeps its SSW reminder, the Sboys route its SteamVR one.
        Require(StateOf(fg with { Runtime = RuntimeKind.VirtualDesktop }) == CheckState.Manual && StateOf(fg with { Runtime = RuntimeKind.SboysSteamVr }) == CheckState.Manual);
        foreach (var unknown in new[] { "{ \"ipd\" : 0.06 }", "{ \"dbg_asw_enable\" : 2 }", "{ \"dbg_asw_enable\" : \"0\" }", "not json", "[]" })
        {
            File.WriteAllText(file, unknown);
            Require(FramePacing.PimaxSmartSmoothing(folder) is null && StateOf(fg) == CheckState.Manual, "unknown stays manual: " + unknown);
        }
        File.Delete(file);
        Require(FramePacing.PimaxSmartSmoothing(folder) is null && StateOf(fg) == CheckState.Manual, "no file stays manual");
    }
    finally { HeadsetRefresh.PimaxRuntimeFolder = previous; }
});
Test("Other limiters and motion smoothing stay manual checks", () =>
{
    var checks = FramePacing.Checks(new() { FrameGen = FrameGeneration.Nvidia }, new());
    Require(checks.Single(c => c.Id == "external-limiters").State == CheckState.Manual && checks.Single(c => c.Id == "runtime-reprojection").State == CheckState.Manual);
    Require(FramePacing.Checks(new(), new()).All(c => c.Id != "runtime-reprojection"));
    // Foveated frame generation: both halves are written together, only where it was flown; the buffer keeps the pilot's choice.
    var fov = new VrProfile { FrameGen = FrameGeneration.Nvidia, QuadViews = QuadProvider.QuadViewsFoveated, FrameGenFoveated = true };
    Require(fov.UsesFoveatedFrameGen && fov.FrameGenDeepPipeline);
    var fovOfxr = ConfigurationWriters.Ofxr(fov);
    Require(ConfigurationWriters.QuadViews(fov).Contains("dcsvr_two_layers=2") && fovOfxr.Contains("\nfoveated_layers=1\n") && fovOfxr.Contains("\nfoveated_uncovered_fill=2\n") && fovOfxr.Contains("\nfoveated_periphery_flow_scale=100\n") && fovOfxr.Contains("\ndeep_pipeline=1\n") && fovOfxr.Contains("\npipelined_deep_hold=1\n"), "two layers, per-layer generation, the buffer as chosen");
    Require(ConfigurationWriters.Ofxr(fov with { BidirectionalFlow = true }).Contains("\nfoveated_uncovered_fill=1\n") && ConfigurationWriters.Ofxr(fov with { FrameGenDeepPipeline = false }).Contains("\ndeep_pipeline=0\n"), "the periphery-flow fill is not for bidirectional flow");
    // Focus layer: no choice any more. Foveated frame generation always writes Opaque focus (dcsvr_two_layers=2 with
    // dcsvr_two_layers_alpha=3), without it nothing; OFXR's file does not depend on it. A draft or preset of an earlier 0.7
    // build with frameGenFocusLayer (any value, Standard included) loads, the key is dropped, and Opaque focus is written.
    {
        var quad = ConfigurationWriters.QuadViews(fov);
        Require(quad.Contains("\ndcsvr_two_layers=2\ndcsvr_two_layers_alpha=3\ndcsvr_saccade_widening="), "foveated frame generation: Opaque focus");
        var off = ConfigurationWriters.QuadViews(fov with { FrameGenFoveated = false });
        Require(!off.Contains("dcsvr_two_layers_alpha") && !off.Contains("dcsvr_two_layers=1") && !off.Contains("dcsvr_two_layers=2"), "without foveated frame generation no two-layer line");
        foreach (var old in new[] { "Standard", "Premultiplied", "PremultipliedSrgb", "PerEye", "OpaqueFocus" })
        {
            var oldJson = JsonData.Serialize(fov).Replace("\"frameGenFoveated\": true", "\"frameGenFoveated\": true, \"frameGenFocusLayer\": \"" + old + "\"");
            Require(oldJson.Contains("\"frameGenFocusLayer\": \"" + old + "\""), "the older draft carries frameGenFocusLayer");
            var loaded = JsonData.Deserialize<VrProfile>(oldJson);
            Require(loaded.UsesFoveatedFrameGen && ConfigurationWriters.QuadViews(loaded) == quad && ConfigurationWriters.Ofxr(loaded) == fovOfxr, "an older Focus layer " + old + " loads and ends up as Opaque focus");
            Require(!JsonData.Serialize(loaded).Contains("frameGenFocusLayer", StringComparison.OrdinalIgnoreCase), "frameGenFocusLayer is not written again");
        }
    }
    // A flight starts with a shorter hitch when the private images are named once during the loading screen and the
    // runtime swapchains are kept through the load (measured 2026-11-16: 105 ms against 483-528).
    Require(fovOfxr.Contains("\nwarm_private_images=1\n") && fovOfxr.Contains("\nlazy_runtime_reclaim_ms=60000\n") && ConfigurationWriters.Ofxr(fov with { FrameGenFoveated = false }).Contains("\nwarm_private_images=0\n") && ConfigurationWriters.Ofxr(fov with { FrameGenFoveated = false }).Contains("\nlazy_runtime_reclaim_ms=5000\n"), "the start-up keys go with foveated frame generation only");
    foreach (var no in new[] { fov with { FrameGenFoveated = false }, fov with { FrameGen = FrameGeneration.FidelityFx }, fov with { FrameGen = FrameGeneration.Off }, fov with { QuadViews = QuadProvider.PimaxNative }, fov with { QuadViews = QuadProvider.None }, fov with { Runtime = RuntimeKind.SboysSteamVr }, fov with { QuadViewsLayerDirectory = @"C:\other" }, fov with { Desktop = true } })
        Require(!no.UsesFoveatedFrameGen && ConfigurationWriters.QuadViews(no).Contains("dcsvr_two_layers=0") && ConfigurationWriters.Ofxr(no).Contains("\nfoveated_layers=0\n") && ConfigurationWriters.Ofxr(no).Contains("\nfoveated_uncovered_fill=0\n"), "never one half without the other");
    // On where it cannot run: the profile says so (the switch stays on, so it can be turned off); not while frame generation is off.
    bool FovNeeds(VrProfile p) => ProfileValidation.Validate(p).Any(i => i.Code == "foveated-fg-needs" && i.Severity == IssueSeverity.Warning);
    Require(!FovNeeds(fov) && !FovNeeds(fov with { FrameGenFoveated = false, FrameGen = FrameGeneration.FidelityFx }) && !FovNeeds(fov with { FrameGen = FrameGeneration.Off }) && !FovNeeds(fov with { Desktop = true }), "no warning while it runs, is off, or frame generation is off");
    foreach (var idle in new[] { fov with { FrameGen = FrameGeneration.FidelityFx }, fov with { QuadViews = QuadProvider.PimaxNative }, fov with { QuadViews = QuadProvider.None }, fov with { Runtime = RuntimeKind.SboysSteamVr }, fov with { QuadViewsLayerDirectory = @"C:\other" } })
        Require(FovNeeds(idle) && !idle.UsesFoveatedFrameGen, "on but not running: warned");
    { var vd = HeadsetRoute.WithQuest3Focus(fov with { Runtime = RuntimeKind.VirtualDesktop }); Require(vd.UsesFoveatedFrameGen && !FovNeeds(vd), "Quest 3 VD runs it too"); }
    // Pimax native Quad Views with frame generation and the buffer off: said once, as a warning (GitHub #23).
    var native = new VrProfile { FrameGen = FrameGeneration.Nvidia, QuadViews = QuadProvider.PimaxNative, FrameGenDeepPipeline = false };
    Require(FramePacing.Checks(native, new()).Single(c => c.Id == "native-quad-buffer").State == CheckState.Warning, "native Quad Views without the buffer is warned about");
    // The frame rates it names are a third and half of this headset's refresh rate (90 Hz: 30 and 45), not always those of 90 Hz.
    Require(FramePacing.Checks(native with { RefreshFromHeadset = false, HeadsetRefreshHz = 90 }, new()).Single(c => c.Id == "native-quad-buffer").Detail.Contains("renders 30 FPS or less in scenes where it could hold 45.")
        && FramePacing.Checks(native with { RefreshFromHeadset = false, HeadsetRefreshHz = 72 }, new()).Single(c => c.Id == "native-quad-buffer").Detail.Contains("renders 24 FPS or less in scenes where it could hold 36."), "the rates follow the refresh rate");
    foreach (var fine in new[] { native with { FrameGenDeepPipeline = true }, native with { QuadViews = QuadProvider.QuadViewsFoveated }, native with { FrameGen = FrameGeneration.Off } })
        Require(FramePacing.Checks(fine, new()).All(c => c.Id != "native-quad-buffer"), "no warning with the buffer on, with Bundled, or without frame generation");
});
Test("Preflight flags legacy caps and desktop VSync", () =>
{
    var checks = FramePacing.Checks(new() { FrameGen = FrameGeneration.Nvidia },
        new() { AutoexecPath = "autoexec.cfg", AutoexecMaxFps = "35", DcsSettings = new Dictionary<string, string> { ["graphics.sync"] = "true" }, LimiterProcesses = ["RTSS"] });
    foreach (var id in new[] { "autoexec-pacing", "dcs-vsync" }) Require(checks.Single(c => c.Id == id).State == CheckState.Warning);
    Require(checks.Single(c => c.Id == "external-limiters").Detail.Contains("Running: RTSS"));
});
Test("Autoexec inspection reads plain caps and never executes commands", () =>
{
    Require(FramePacing.ReadAutoexec("-- comment\nmax_fps=35;") == ("35", false));
    Require(FramePacing.ReadAutoexec("-- max_fps=35\n") == (null, false));
    Require(FramePacing.ReadAutoexec("os.execute('never execute'); max_fps=35") == (null, true));
    Require(FramePacing.ReadAutoexec("max_fps = calculate_rate()") == (null, true));
    Require(FramePacing.ReadAutoexec("HUD_MFD_after_DLSS = true") == (null, false));
    // The HUD advice line next to a frame cap, also in its dotted form: both read, the cap still found.
    Require(FramePacing.ReadAutoexec("max_fps = 90\nHUD_MFD_after_DLSS = true") == ("90", false) && FramePacing.ReadAutoexec("options.graphics.HUD_MFD_after_DLSS = true\nmax_fps=72") == ("72", false));
    Require(FramePacing.ReadAutoexec("--[[\nmax_fps = 30\n--]]\n") == (null, false) && FramePacing.ReadAutoexec("--[==[ max_fps = 30 ]==] max_fps = 45") == ("45", false), "block comments");
    Require(FramePacing.ReadAutoexec("name = \"a--b\"\nmax_fps = 60") == ("60", false), "-- inside a string is no comment");
    Require(FramePacing.Checks(new(), new() { AutoexecPath = "autoexec.cfg" }).Single(c => c.Id == "autoexec-pacing").State == CheckState.Pass);
});
Test("FPS cap insertion restores absent cap and VSync fields", () =>
{
    var f = PacingFixture("missing-fields", new() { FpsLimit = FpsLimitMode.Custom, DisableDcsVSync = true }, missingCap: true); var before = File.ReadAllText(f.Options);
    var journal = f.Service.Apply(f.Plan); Require(new LuaOptions(File.ReadAllText(f.Options)).Get("graphics", "maxFPS") == "45"); Require(f.Service.RestoreOriginals().Complete && File.ReadAllText(f.Options) == before);
});
Test("Saved launch rejects owned FPS edits; Back to stock DCS keeps the pilot's new cap and the rest", () =>
{
    var f = PacingFixture("edited-cap", new() { FpsLimit = FpsLimitMode.Custom }); f.Service.Apply(f.Plan);
    AtomicFile.WriteText(f.Options, new LuaOptions(File.ReadAllText(f.Options)).Set(["graphics", "maxFPS"], 61).Replace("-- preserve comment", "-- user"));
    Throws<IOException>(() => f.Service.PrepareLaunchApplied()); Require(f.Service.RestoreOriginals().Complete && new LuaOptions(File.ReadAllText(f.Options)).Get("graphics", "maxFPS") == "61" && File.ReadAllText(f.Options).Contains("-- user"));
});
foreach (var exists in new[] { false, true })
    Test("Saved launch rejects " + (exists ? "edited" : "new") + " legacy pacing file", () =>
    {
        var f = PacingFixture("autoexec-" + exists, new(), legacyCap: exists); var journal = f.Service.Apply(f.Plan);
        if (exists) Require(File.ReadAllText(f.Autoexec) == "-- legacy cap\nmax_fps = 35;");
        AtomicFile.WriteText(f.Autoexec, "max_fps=20;"); Throws<IOException>(() => f.Service.PrepareLaunchApplied());
        Require(f.Service.RestoreOriginals().Complete && File.ReadAllText(f.Autoexec) == "max_fps=20;");
    });
Test("Ultraleap hand tracking loads below the bundled Quad Views, only for this DCS (GitHub #20)", () =>
{
    var exe = Make("hands-order/bin/DCS.exe", "fixture"); var options = Make("hands-order/options.lua", Lua); var runtime = Make("hands-order/runtime.json", "{\"runtime\":{\"library_path\":\"runtime.dll\"}}"); Make("hands-order/runtime.dll", "fixture");
    var dll = Make("hands-order/ultraleap/UltraleapHandTracking.dll", "fixture");
    string Manifest(bool canDisable) => "{\"file_format_version\":\"1.0.0\",\"api_layer\":{\"name\":\"XR_APILAYER_ULTRALEAP_hand_tracking\",\"library_path\":\"UltraleapHandTracking.dll\",\"api_version\":\"1.0\",\"implementation_version\":\"1\",\"description\":\"fixture\",\"instance_extensions\":[{\"name\":\"XR_EXT_hand_tracking\",\"extension_version\":\"4\"}]" + (canDisable ? ",\"disable_environment\":\"DISABLE_XR_APILAYER_ULTRALEAP_hand_tracking\"" : "") + "}}";
    var manifest = Make("hands-order/ultraleap/UltraleapHandTracking.json", Manifest(true));
    InventorySnapshot Inventory(string path, bool enabled) => new() { DcsExecutable = exe, OptionsPath = options, PimaxRuntime = runtime, Layers = [new("LocalMachine", path, enabled, "XR_APILAYER_ULTRALEAP_hand_tracking", dll, true)] };
    DeploymentPlanner Planner() => new(new(null, null, null, Path.Combine(workspace, "external/quadviews/bin/x64/Release")));
    var p = new VrProfile { Runtime = RuntimeKind.Pimax, QuadViews = QuadProvider.QuadViewsFoveated, FrameGen = FrameGeneration.Off };
    var plan = Planner().Build(p, Inventory(manifest, true), Path.Combine(root, "hands-order/managed"));
    Require(plan.LaunchEnvironment["XR_ENABLE_API_LAYERS"] == "XR_APILAYER_MBUCCHIA_quad_views_foveated;XR_APILAYER_ULTRALEAP_hand_tracking", "directly below Quad Views");
    // Frame generation: OFXR asks the layer below it for global functions before that layer has an instance and Ultraleap
    // crashes on that (GitHub #35), so Ultraleap sits between Quad Views and OFXR, still below Quad Views (#20).
    var ofxr = new ComponentCache(Path.Combine(root, "hands-order/cache")).Import(PackageCatalog.Get("ofxr"), Path.Combine(workspace, ".cache/packages", PackageCatalog.Get("ofxr").ArchiveName));
    var pupilDll = Make("hands-order/components/pupilshift/XR_APILAYER_DCSVR_pupil_shift.dll", "layer");
    DeploymentPlanner FgPlanner() => new(new(ofxr, null, null, Path.Combine(workspace, "external/quadviews/bin/x64/Release"), OfxrLayerDll: DeferredOfxr, PupilShiftDll: pupilDll));
    var fg = p with { FrameGen = FrameGeneration.Nvidia };
    Require(FgPlanner().Build(fg, Inventory(manifest, true), Path.Combine(root, "hands-order/managed-fg")).LaunchEnvironment["XR_ENABLE_API_LAYERS"] == "XR_APILAYER_MBUCCHIA_quad_views_foveated;XR_APILAYER_ULTRALEAP_hand_tracking;XR_APILAYER_XRFrameBridge_diagnostic", "frame generation: above OFXR");
    var pupil = FgPlanner().Build(fg with { Gaze = GazeMode.EyeTracked, PupilShift = true }, Inventory(manifest, true), Path.Combine(root, "hands-order/managed-pupil")).LaunchEnvironment["XR_ENABLE_API_LAYERS"];
    Require(pupil == "XR_APILAYER_DCSVR_pupil_shift;XR_APILAYER_MBUCCHIA_quad_views_foveated;XR_APILAYER_ULTRALEAP_hand_tracking;XR_APILAYER_XRFrameBridge_diagnostic", "pupil shift stays first: " + pupil);
    Require(plan.LaunchEnvironment["DISABLE_XR_APILAYER_ULTRALEAP_hand_tracking"] == "1", "the registered copy is off for this DCS");
    var written = Encoding.UTF8.GetString(plan.Files.Single(f => f.Path.EndsWith("hand-tracking.json")).Content);
    Require(written.Contains("UltraleapHandTracking.dll") && written.Contains("XR_EXT_hand_tracking"), "its own manifest, with the extensions it offers");
    var off = Planner().Build(p, Inventory(manifest, false), Path.Combine(root, "hands-order/managed-off"));
    // Turned off in Windows: not loaded, and its registration stays off for this DCS even if it is turned on again while the
    // profile is applied (it would load above Quad Views, #20).
    Require(!off.LaunchEnvironment["XR_ENABLE_API_LAYERS"].Contains("ULTRALEAP") && off.LaunchEnvironment["DISABLE_XR_APILAYER_ULTRALEAP_hand_tracking"] == "1"
        && !off.Files.Any(f => f.Path.EndsWith("hand-tracking.json")), "a layer the user turned off stays off");
    // Registered twice (HKLM and HKCU, another disable_environment): every copy is off for DCS and one is loaded, once.
    var second = Make("hands-order/ultraleap-user/UltraleapHandTracking.json", Manifest(true).Replace("DISABLE_XR_APILAYER_ULTRALEAP_hand_tracking", "DISABLE_ULTRALEAP_USER")); Make("hands-order/ultraleap-user/UltraleapHandTracking.dll", "fixture");
    var twice = Planner().Build(p, Inventory(manifest, true) with { Layers = [new("LocalMachine", manifest, true, "XR_APILAYER_ULTRALEAP_hand_tracking", dll, true), new("CurrentUser", second, true, "XR_APILAYER_ULTRALEAP_hand_tracking", dll, true)] }, Path.Combine(root, "hands-order/managed-twice"));
    Require(twice.LaunchEnvironment["XR_ENABLE_API_LAYERS"] == "XR_APILAYER_MBUCCHIA_quad_views_foveated;XR_APILAYER_ULTRALEAP_hand_tracking", "loaded once: " + twice.LaunchEnvironment["XR_ENABLE_API_LAYERS"]);
    Require(twice.LaunchEnvironment["DISABLE_XR_APILAYER_ULTRALEAP_hand_tracking"] == "1" && twice.LaunchEnvironment["DISABLE_ULTRALEAP_USER"] == "1", "both registrations off for DCS");
    // One copy on in Windows that cannot be turned off for one process loads above Quad Views anyway: no second copy below.
    var stuckManifest = Make("hands-order/ultraleap-stuck/UltraleapHandTracking.json", Manifest(false)); Make("hands-order/ultraleap-stuck/UltraleapHandTracking.dll", "fixture");
    var stuck = Planner().Build(p, Inventory(manifest, true) with { Layers = [new("LocalMachine", manifest, true, "XR_APILAYER_ULTRALEAP_hand_tracking", dll, true), new("CurrentUser", stuckManifest, true, "XR_APILAYER_ULTRALEAP_hand_tracking", dll, true)] }, Path.Combine(root, "hands-order/managed-stuck"));
    Require(stuck.LaunchEnvironment["XR_ENABLE_API_LAYERS"] == "XR_APILAYER_MBUCCHIA_quad_views_foveated", "not loaded twice: " + stuck.LaunchEnvironment["XR_ENABLE_API_LAYERS"]);
    Require(DeploymentPlanner.RegisteredLayersLoaded(p, Inventory(manifest, true)).SequenceEqual(["XR_APILAYER_ULTRALEAP_hand_tracking"]) && DeploymentPlanner.RegisteredLayersLoaded(p, Inventory(manifest, false)).Count == 0
        && DeploymentPlanner.RegisteredLayersLoaded(p with { QuadViews = QuadProvider.PimaxNative }, Inventory(manifest, true)).Count == 0, "the cheap check decides as Build");
    var native = Planner().Build(p with { QuadViews = QuadProvider.PimaxNative }, Inventory(manifest, true), Path.Combine(root, "hands-order/managed-native"));
    Require(!native.LaunchEnvironment.ContainsKey("DISABLE_XR_APILAYER_ULTRALEAP_hand_tracking"), "without the bundled Quad Views it is left as it is");
    var fixedManifest = Make("hands-order/ultraleap-fixed/UltraleapHandTracking.json", Manifest(false)); Make("hands-order/ultraleap-fixed/UltraleapHandTracking.dll", "fixture");
    var kept = Planner().Build(p, Inventory(fixedManifest, true), Path.Combine(root, "hands-order/managed-kept"));
    Require(kept.LaunchEnvironment["XR_ENABLE_API_LAYERS"] == "XR_APILAYER_MBUCCHIA_quad_views_foveated", "a manifest that cannot be turned off for one process is left as it is");
});
Test("Sboys gaze bridge loads explicitly below Quad Views", () =>
{
    var exe = Make("gaze-order/bin/DCS.exe", "fixture"); var options = Make("gaze-order/options.lua", Lua); var runtime = Make("gaze-order/runtime.json", "{\"runtime\":{\"library_path\":\"runtime.dll\"}}"); Make("gaze-order/runtime.dll", "fixture");
    Make("gaze-order/gaze/eye.dll", "fixture");
    var manifest = Make("gaze-order/gaze/eye.json", "{\"file_format_version\":\"1.0.0\",\"api_layer\":{\"name\":\"XR_APILAYER_MBUCCHIA_eye_trackers\",\"library_path\":\"eye.dll\",\"api_version\":\"1.0\",\"implementation_version\":\"1\",\"description\":\"fixture\",\"disable_environment\":\"DISABLE_XR_APILAYER_MBUCCHIA_eye_trackers\"}}");
    var ofxr = new ComponentCache(Path.Combine(root, "gaze-order/cache")).Import(PackageCatalog.Get("ofxr"), Path.Combine(workspace, ".cache/packages", PackageCatalog.Get("ofxr").ArchiveName));
    var p = new VrProfile { Runtime = RuntimeKind.SboysSteamVr, QuadViews = QuadProvider.QuadViewsFoveated, FrameGen = FrameGeneration.Nvidia, Gaze = GazeMode.EyeTracked };
    var inv = new InventorySnapshot { DcsExecutable = exe, OptionsPath = options, SteamVrRuntime = runtime, Layers = [new("CurrentUser", manifest, true, "XR_APILAYER_MBUCCHIA_eye_trackers", Path.Combine(root, "gaze-order/gaze/eye.dll"), true)] };
    var plan = new DeploymentPlanner(new(ofxr, null, null, Path.Combine(workspace, "external/quadviews/bin/x64/Release"), OfxrLayerDll: DeferredOfxr)).Build(p, inv, Path.Combine(root, "gaze-order/managed"));
    Require(plan.LaunchEnvironment["XR_ENABLE_API_LAYERS"] == "XR_APILAYER_MBUCCHIA_quad_views_foveated;XR_APILAYER_XRFrameBridge_diagnostic;XR_APILAYER_MBUCCHIA_eye_trackers");
    Require(plan.LaunchEnvironment["DISABLE_XR_APILAYER_MBUCCHIA_eye_trackers"] == "1");
    Require(plan.Files.Any(f => f.Path.EndsWith("gaze-bridge.json") && Encoding.UTF8.GetString(f.Content).Contains("eye.dll")));
    var fixedGaze = new DeploymentPlanner(new(ofxr, null, null, Path.Combine(workspace, "external/quadviews/bin/x64/Release"), OfxrLayerDll: DeferredOfxr)).Build(p with { Gaze = GazeMode.Fixed }, inv, Path.Combine(root, "gaze-order/managed-fixed"));
    Require(!fixedGaze.LaunchEnvironment["XR_ENABLE_API_LAYERS"].Contains("eye_trackers"));
});
Test("Readiness rejects a gaze bridge that cannot be reordered", () =>
{
    var manifest = Make("gaze-unorderable/eye.json", "{\"file_format_version\":\"1.0.0\",\"api_layer\":{\"name\":\"XR_APILAYER_MBUCCHIA_eye_trackers\",\"library_path\":\"eye.dll\",\"api_version\":\"1.0\"}}");
    var p = new VrProfile { Runtime = RuntimeKind.SboysSteamVr, QuadViews = QuadProvider.QuadViewsFoveated };
    var dll = Path.Combine(workspace, "artifacts/native/cheeky/bin/Release/CheekyOpenXRLayer.dll");
    var report = Readiness.Check(p, new() { Layers = [new("Fixture", manifest, true, "XR_APILAYER_MBUCCHIA_eye_trackers", dll, true), new("Fixture", "toolkit.json", true, "XR_APILAYER_NOVENDOR_toolkit", dll, true)] }, new ControlService(root, Path.Combine(root, "gaze-unorderable/state")));
    Require(report.Checks.Single(c => c.Id == "gaze-bridge").State == CheckState.Error);
    var foreign = report.Checks.Single(c => c.Id == "implicit-layers"); Require(foreign.State == CheckState.Warning && foreign.Detail.Contains("toolkit") && !foreign.Detail.Contains("eye_trackers"));
});
Test("Checks say when the engine module's build-specific parts stayed off, also with Engine Optimizations off; the HUD after DLSS line names this Saved Games folder", () =>
{
    var options = Make("ready-build/sg/DCS.openbeta/Config/options.lua", Lua);
    var loader = Make("ready-build/sg/DCS.openbeta/Scripts/DcsQvCull/DcsQvCull.dll", "loader"); Make("ready-build/sg/DCS.openbeta/Scripts/Hooks/DcsQvCull.lua", "-- hook");
    File.SetLastWriteTimeUtc(loader, DateTime.UtcNow.AddMinutes(-5));
    var log = Make("ready-build/sg/DCS.openbeta/Scripts/DcsQvCull/DcsQvCull.log", "21:07:00.000 loader: starting payload active_1.dll (generation 1)\n"
        + "21:07:40.000 cockpit mask: Visualizer.dll is not an analysed build; frames committed late (no displayTime pairing)\n"
        + "21:07:41.000 symbology: record render point NOT hooked (DCS build not verified, or the cpu overlay path off): no E\n"
        + "21:07:42.000 gbuffer recorder: the D3D11 device lacks what the recorder needs (DriverCommandLists=0)\n");
    var inventory = new InventorySnapshot { OptionsPath = options };
    var service = new ControlService(root, Path.Combine(root, "ready-build/state"));
    var frameGen = new VrProfile { FrameGen = FrameGeneration.FidelityFx, EngineOptimizations = false, FrameGenHudSymbology = true };
    var line = Readiness.Check(frameGen, inventory, service).Checks.SingleOrDefault(c => c.Id == "engine-dcs-version");
    Require(line is { State: CheckState.Warning } && line.Detail.Contains("not been checked against this DCS version") && line.Detail.Contains("Sharp HUD did not find")
        && !line.Detail.Contains("command lists"), "frame generation, Engine Optimizations off: " + line?.Detail);
    // Nothing to say: a profile without the module, or a log without such lines.
    Require(!Readiness.Check(new VrProfile { FrameGen = FrameGeneration.Off }, inventory, service).Checks.Any(c => c.Id == "engine-dcs-version"), "no module, no line");
    File.WriteAllText(log, "21:07:00.000 loader: starting payload active_1.dll (generation 1)\n");
    Require(!Readiness.Check(frameGen, inventory, service).Checks.Any(c => c.Id == "engine-dcs-version"), "a known build, no line");
    // Depth boost's dual camera on a build whose G-buffer pass it does not know: off, said on the Engine page and in Checks.
    File.AppendAllText(log, "21:08:00.000 cockpit ipd: build mismatch (G-buffer pass execute not hooked); off\n");
    Require(EngineOptimizations.Read(options, null, false).VersionWarnings.Single().Contains("Depth boost is off"), "dual camera build mismatch");
    // A safety check that latched in flight is not a DCS version problem: Engine page only, not the Checks line.
    File.AppendAllText(log, "21:09:00.000 shadow recorder: verify mismatch latched; off\n21:09:01.000 frame heap: exception 0xc0000005 contained; off\n");
    var latched = EngineOptimizations.Read(options, null, false);
    Require(latched.VersionWarnings.Count == 1 && latched.Warnings.Any(w => w.StartsWith("Multi-threaded shadow recorder turned itself off: one of its safety checks failed", StringComparison.Ordinal))
        && latched.Warnings.Any(w => w.StartsWith("Frame memory per thread turned itself off: one of its safety", StringComparison.Ordinal)), "latched: " + string.Join(" | ", latched.Warnings));
    Require(Readiness.Check(frameGen, inventory, service).Checks.Single(c => c.Id == "engine-dcs-version") is var dv && !dv.Detail.Contains("shadow recorder") && !dv.Detail.Contains("Frame memory"), "Checks line without the latches");
    // A part whose code bytes do not match the analysed build is one.
    File.AppendAllText(log, "21:09:02.000 model allocator: Visualizer.dll code does not match the analysed build; off\n");
    var build = EngineOptimizations.Read(options, null, false);
    Require(build.VersionWarnings.Count == 2 && build.VersionWarnings.Any(w => w.StartsWith("Model data allocator turned itself off: it does not recognise this DCS version", StringComparison.Ordinal)), "build mismatch: " + string.Join(" | ", build.VersionWarnings));
    // HUD after DLSS: the autoexec.cfg of the selected Saved Games folder (an open beta here), not always Saved Games\DCS.
    var hud = Readiness.Check(new VrProfile { NeuralRendering = true }, inventory, service).Checks.Single(c => c.Id == "hud-after-dlss");
    Require(hud.Detail.Contains(Path.Combine("DCS.openbeta", "Config", "autoexec.cfg")) && !hud.Detail.Contains(@"Saved Games\DCS\Config"), hud.Detail);
});
Test("The Engine page shows each experimental CPU optimization as DcsCpuOpt.log started it, and a DCS build it does not know in Checks", () =>
{
    // The native init line (native/dcs-cpu-opt/src/lib.rs install_hook): values may hold spaces (a refusal's reason).
    var parts = EngineOptimizations.ParseCpuOptLog([
        "event=init version=0.1.0 sound=on mode=cull60 max_hz=60 cull_div=4 safe_margin_m=2000 log_interval_s=30 pacer=no_monitorx terrain=deferred route=skip(unverified_dcs_build) zlib=disabled",
        "event=stats mode=cull60 dt_s=30.0",
        "event=terrain_init err(guarded patch refused at 0x7ff812345678: thread suspension failed, thread_id=4242, status=0x00000005)"]);
    Require(parts.Count == 4 && parts.All(p => p.Name != "Faster asset decompression"), "disabled parts are left out: " + string.Join(" | ", parts));
    Require(parts.Single(p => p.Name == "Reduce sound update frequency") is { State: "on", Reason: null }, "sound on");
    Require(parts.Single(p => p.Name == "Low-power frame pacing (AMD)") is { State: "off", Reason: "needs an AMD CPU" }, "pacer on an Intel CPU");
    Require(parts.Single(p => p.Name == "Faster ground vehicle routes") is { State: "off", UnknownBuild: true }, "route on another DCS build");
    Require(parts.Single(p => p.Name == "Faster terrain lookups") is { State: "off", UnknownBuild: false } terrain && terrain.Reason!.Contains("another program", StringComparison.Ordinal), "the deferred terrain part, refused later");
    // Only the last start counts; a part still waiting says so; a pacer patched shows as on.
    var again = EngineOptimizations.ParseCpuOptLog([
        "event=init version=0.1.0 sound=skip(unverified ed_sound.dll image at 0x7ff800000000) mode=cull60 max_hz=60 cull_div=4 safe_margin_m=2000 log_interval_s=30 pacer=disabled terrain=disabled route=disabled zlib=disabled",
        "event=init version=0.1.0 sound=disabled mode=cull60 max_hz=60 cull_div=4 safe_margin_m=2000 log_interval_s=30 pacer=mwaitx@0xba8c0(cycles=200000) terrain=flat_hash@0x15870(ins=0x105f0) route=deferred zlib=iat@edCore(init2=0x1,inflate=0x2,end=0x3) libdeflate=1.26-strict/x"]);
    Require(again.Count == 4 && again.Count(p => p.State == "on") == 3 && again.Single(p => p.Name == "Faster ground vehicle routes").State == "waiting", string.Join(" | ", again));
    Require(EngineOptimizations.ParseCpuOptLog(["event=init_error msg=could not pin the module"]) is [{ State: "off" }], "a start that failed");
    Require(EngineOptimizations.ParseCpuOptLog(["event=init version=0.1.0 sound=on mode=cull60", "event=disabled ini=x"]).Count == 0 && EngineOptimizations.ParseCpuOptLog([]).Count == 0, "off in its ini, or no log");
    // Read: next to a loaded module, from a log written since the install.
    var options = Make("cpu-opt-status/sg/DCS/Config/options.lua", Lua);
    var loader = Make("cpu-opt-status/sg/DCS/Scripts/DcsQvCull/DcsQvCull.dll", "loader"); Make("cpu-opt-status/sg/DCS/Scripts/Hooks/DcsQvCull.lua", "-- hook");
    File.SetLastWriteTimeUtc(loader, DateTime.UtcNow.AddMinutes(-5));
    Make("cpu-opt-status/sg/DCS/Scripts/DcsQvCull/DcsQvCull.log", "21:07:00.000 loader: starting payload active_1.dll (generation 1)\n");
    var cpuLog = Make("cpu-opt-status/sg/DCS/Scripts/DcsQvCull/cpu-opt/DcsCpuOpt.log", "event=init version=0.1.0 sound=on mode=cull60 max_hz=60 cull_div=4 safe_margin_m=2000 log_interval_s=30 pacer=disabled terrain=skip(unverified_dcs_build) route=disabled zlib=disabled\n");
    var status = EngineOptimizations.Read(options, null, false);
    Require(status.CpuOpt.Count == 2 && status.VersionWarnings.Any(w => w.Contains("experimental CPU optimizations", StringComparison.Ordinal)), string.Join(" | ", status.VersionWarnings));
    File.SetLastWriteTimeUtc(cpuLog, DateTime.UtcNow.AddMinutes(-10));
    Require(EngineOptimizations.Read(options, null, false).CpuOpt.Count == 0, "a log from before the install is not this one's");
});
Test("The Engine page reads the cascade cache's build check and the status lines of the shader-identifying parts and the water skip", () =>
{
    var options = Make("engine-status-lines/sg/DCS/Config/options.lua", Lua);
    var loader = Make("engine-status-lines/sg/DCS/Scripts/DcsQvCull/DcsQvCull.dll", "loader"); Make("engine-status-lines/sg/DCS/Scripts/Hooks/DcsQvCull.lua", "-- hook");
    File.SetLastWriteTimeUtc(loader, DateTime.UtcNow.AddMinutes(-5));
    const string start = "21:07:00.000 loader: starting payload active_1.dll (generation 1)\n";
    var log = Make("engine-status-lines/sg/DCS/Scripts/DcsQvCull/DcsQvCull.log", start
        // 2.9.32's relocation lines say "not the analysed build" while every location resolved: not a warning.
        + "21:07:00.500 reloc: NGModel.dll is not the analysed build (0x6ae72a12, analysed 0x6acb85e4): 16 locations, 10 unchanged, 6 relocated, 0 not found\n"
        + "21:07:01.000 cascade cache: GraphicsCore.dll is not the analysed build (SceneRender slot 1 / parseShadowMap); unavailable\n"
        + "21:07:02.000 chain fast status: off (unknown build: DCS's terrain compute kernels were not identified; they run stock)\n"
        + "21:07:03.000 shader fast status: off (safety: kinds 0x1 identified, no variant usable)\n"
        + "21:07:04.000 water skip status: on\n21:07:05.000 early shaders status: partial (x)\n");
    var status = EngineOptimizations.Read(options, null, false);
    Require(status.VersionWarnings.Any(w => w.StartsWith("Cache distant shadows turned itself off: it does not recognise this DCS version", StringComparison.Ordinal)), "cascade cache: " + string.Join(" | ", status.Warnings));
    Require(status.VersionWarnings.Any(w => w.StartsWith("Faster terrain and shader paths (terrain) is off: it does not recognise", StringComparison.Ordinal))
        && status.Warnings.Any(w => w.StartsWith("Faster terrain and shader paths (shaders) turned itself off: one of its safety checks", StringComparison.Ordinal))
        && !status.VersionWarnings.Any(w => w.Contains("shaders) ", StringComparison.Ordinal)), string.Join(" | ", status.Warnings));
    Require(!status.Warnings.Any(w => w.Contains("Skip hidden water", StringComparison.Ordinal) || w.Contains("Skip unused effects", StringComparison.Ordinal) || w.Contains("frame timing helpers", StringComparison.Ordinal)), "on, partial and the relocation lines say nothing");
    Require(status.VersionWarnings.Count == 2, string.Join(" | ", status.VersionWarnings));
    // The last status line counts: a later mission load found the kernels.
    File.AppendAllText(log, "21:09:00.000 chain fast status: on\n21:09:01.000 water skip status: off (unknown build: DCS's pass execute hook was not found; water draws as usual)\n");
    status = EngineOptimizations.Read(options, null, false);
    Require(!status.Warnings.Any(w => w.Contains("(terrain)", StringComparison.Ordinal)) && status.VersionWarnings.Any(w => w.StartsWith("Skip hidden water is off", StringComparison.Ordinal)), string.Join(" | ", status.Warnings));
    // The suite's cascade phase line is not a second warning.
    File.WriteAllText(log, start + "21:07:01.000   cascade cache: not installed (GraphicsCore not ready or another build); phase skipped\n");
    Require(EngineOptimizations.Read(options, null, false).Warnings.Count == 0, "phase skipped line");
});
Test("The Engine page reads a real DCS 2.9.32 module log and CPU optimization log right, part by part", () =>
{
    // tests/DcsVr.Tests/fixtures/engine-2.9.32: the start of a real DcsQvCull.log of a DCS 2.9.32 flight (F-16, every part
    // on; the per-shader and trace lines left out, every personal path replaced). Each part started there, and the
    // relocation lines ("is not the analysed build ... 0 not found") are not a warning.
    var fixture = File.ReadAllText(Path.Combine(workspace, "tests/DcsVr.Tests/fixtures/engine-2.9.32/DcsQvCull.log.txt"));
    var options = Make("engine-2932/sg/DCS/Config/options.lua", Lua);
    var loader = Make("engine-2932/sg/DCS/Scripts/DcsQvCull/DcsQvCull.dll", "loader"); Make("engine-2932/sg/DCS/Scripts/Hooks/DcsQvCull.lua", "-- hook");
    File.SetLastWriteTimeUtc(loader, DateTime.UtcNow.AddMinutes(-5));
    var log = Make("engine-2932/sg/DCS/Scripts/DcsQvCull/DcsQvCull.log", fixture);
    var status = EngineOptimizations.Read(options, null, false);
    Require(status is { State: "loaded", TimerCacheAvailable: true, TimerCacheActive: true, SceneHooked: true, NoDriverCommandLists: false }, status.State + " " + status.Summary);
    Require(status.Warnings.Count == 0 && status.VersionWarnings.Count == 0, "warnings: " + string.Join(" | ", status.Warnings));
    Require(status.Summary.Contains("streaming timer cache on", StringComparison.Ordinal) && status.Summary.Contains("culling hook on", StringComparison.Ordinal)
        && status.Summary.Contains(@"developer settings D:\DcsControl\dev\engine\DcsQvCull.ini", StringComparison.Ordinal), status.Summary);
    // The lines every matched part writes are in the fixture as it started them (a matcher that no longer finds its part
    // would still say nothing, so the starts themselves are checked).
    foreach (var started in new[] { "model allocator: StructBufferManager::allocate detoured", "frame heap: quick_get_memory hooked", "task-queue clock: SyncTaskQueue::proceed clock reads redirected",
                 "texture binds: counting DX11Texture streaming requests", "partition weights: timing", "shadow batching: ready", "big model pages: ready", "split filter: DCS context",
                 "shadow recorder: ready", "gbuffer recorder: ready", "cascade cache: on", "timer cache: dx11backend!ED_get_time redirected", "scene: DCSScene at" })
        Require(fixture.Contains(started, StringComparison.Ordinal), "fixture: " + started);
    // Each status line the current payload writes (chain_fast.h, shader_fast.h, early_shaders.h, w1_water.h Status: the
    // texts as the sources have them; this 2.9.32 log is from a payload before those lines), after that real start.
    (string Line, string? Warning, bool Version)[] lines = [
        ("chain fast status: on", null, false),
        ("chain fast status: partial (kinds 0x3 of 0x7 on, the others run stock)", null, false),
        ("chain fast status: off (unknown build: DCS's terrain compute kernels were not identified; they run stock)", "Faster terrain and shader paths (terrain) is off", true),
        ("chain fast status: off (safety: kinds 0x7 identified, no variant usable)", "Faster terrain and shader paths (terrain) turned itself off", false),
        ("chain fast status: off (safety: not installed, CreateComputeShader slot not found)", "Faster terrain and shader paths (terrain) turned itself off", false),
        ("shader fast status: on", null, false),
        ("shader fast status: off (unknown build: DCS's grass and clear kernels were not identified; they run stock)", "Faster terrain and shader paths (shaders) is off", true),
        ("shader fast status: off (safety: kinds 0x1 identified, no variant usable)", "Faster terrain and shader paths (shaders) turned itself off", false),
        ("early shaders status: on", null, false),
        ("early shaders status: off (unknown build: DCS's SSAO shader is not the proven one; it runs stock)", "Skip unused effects is off", true),
        ("early shaders status: off (unknown build: none of DCS's SSAO-pass shaders is a known SSAO kernel; SSAO runs stock)", "Skip unused effects is off", true),
        ("early shaders status: off (safety: SSAO recipe not available, compile failed)", "Skip unused effects turned itself off", false),
        ("water skip status: on", null, false),
        ("water skip status: disabled", null, false),
        ("water skip status: off (unknown build: DCS's pass execute hook was not found; water draws as usual)", "Skip hidden water is off", true)];
    foreach (var (line, warning, version) in lines)
    {
        File.WriteAllText(log, fixture + "17:05:00.000 " + line + "\n");
        var s = EngineOptimizations.Read(options, null, false);
        if (warning is null) Require(s.Warnings.Count == 0, line + ": " + string.Join(" | ", s.Warnings));
        else Require(s.Warnings.Count == 1 && s.Warnings[0].StartsWith(warning, StringComparison.Ordinal) && s.VersionWarnings.Count == (version ? 1 : 0),
            line + ": " + string.Join(" | ", s.Warnings) + " / version " + string.Join(" | ", s.VersionWarnings));
    }
    // DcsCpuOpt.log as dcs_cpu_opt.dll writes it (native/dcs-cpu-opt/src/lib.rs): the init lines of the module run against
    // DCS 2.9.32's own DLLs (every part on), a pilot's log where an overlay kept three parts from patching (GitHub #41),
    // and the deferred parts' later lines.
    File.WriteAllText(log, fixture);
    var cpuLog = Path.Combine(Path.GetDirectoryName(log)!, "cpu-opt", "DcsCpuOpt.log");
    Directory.CreateDirectory(Path.GetDirectoryName(cpuLog)!);
    IReadOnlyList<CpuOptPart> Parts(params string[] cpu) { File.WriteAllText(cpuLog, string.Join("\n", cpu) + "\n"); return EngineOptimizations.Read(options, null, false).CpuOpt; }
    const string head = "event=init version=0.7.0 ";
    var on = Parts(head + "sound=on mode=cull60 max_hz=60 cull_div=16 safe_margin_m=2000 log_interval_s=30 pacer=mwaitx@0xbac30(cycles=200000) terrain=flat_hash@0x15870(ins=0x105f0) route=fast_route@0xa1600 zlib=iat@edCore(init2=0x195f48,inflate=0x195f40,end=0x195f50) libdeflate=1.26-strict/bmi2",
        "event=init_again version=0.7.0 call=2 pinned=1 hooks_kept=1");
    Require(on.Count == 5 && on.All(p => p.State == "on" && p.Reason is null), string.Join(" | ", on.Select(p => p.Name + "=" + p.State)));
    var refused = Parts(head + "sound=disabled mode=cull60 max_hz=60 cull_div=16 safe_margin_m=2000 log_interval_s=30 pacer=err(guarded Visualizer.dll patch refused) terrain=err(guarded patch refused at 0x7ffb1afd5870) route=err(guarded patch refused at 0x7ffb1dc41600) zlib=iat@edCore(init2=0x195f48,inflate=0x195f40,end=0x195f50) libdeflate=1.26-strict/bmi2",
        "event=interval mode=cull60 dt_s=30.3 exec=0 skip=0 snd_core=0.00% mean_us=0 snd_state=-1 ctx=-1 voices=-1/-1 sources=0 culled=0.0% zlib_fast=0 zlib_fast_mb=0.0 zlib_fast_ms=0.0 zlib_fallback=0 zlib_pass=0");
    Require(refused.Count == 4 && refused.Single(p => p.Name == "Faster asset decompression").State == "on"
        && refused.Where(p => p.Name != "Faster asset decompression").All(p => p.State == "off" && !p.UnknownBuild && p.Reason!.StartsWith("another program", StringComparison.Ordinal)),
        string.Join(" | ", refused.Select(p => p.Name + "=" + p.State + " " + p.Reason)));
    var deferred = Parts(head + "sound=disabled mode=cull60 max_hz=60 cull_div=16 safe_margin_m=2000 log_interval_s=30 pacer=no_monitorx terrain=deferred route=deferred zlib=deferred",
        "event=terrain_init flat_hash@0x15870(ins=0x105f0)", "event=zlib_init skip(unverified_dcs_build)");
    Require(deferred.Single(p => p.Name == "Faster terrain lookups").State == "on" && deferred.Single(p => p.Name == "Faster ground vehicle routes").State == "waiting"
        && deferred.Single(p => p.Name == "Faster asset decompression") is { State: "off", UnknownBuild: true } && deferred.Single(p => p.Name == "Low-power frame pacing (AMD)").Reason == "needs an AMD CPU",
        string.Join(" | ", deferred.Select(p => p.Name + "=" + p.State + " " + p.Reason)));
    var status2 = EngineOptimizations.Read(options, null, false);
    Require(status2.VersionWarnings.Count == 1 && status2.VersionWarnings[0].Contains("experimental CPU optimizations", StringComparison.Ordinal), "an unverified part is the one version warning");
});
Test("Readiness reports elevation and write access", () =>
{
    var report = Readiness.Check(new VrProfile(), new() { DcsExecutable = Make("elevation/bin/DCS.exe", "fixture"), OptionsPath = Make("elevation/Config/options.lua", Lua) }, new ControlService(root, Path.Combine(root, "elevation/state")));
    Require(report.Checks.Single(c => c.Id == "elevation").State == (LaunchSafety.CurrentProcessElevated ? CheckState.Error : CheckState.Pass));
    Require(report.Checks.Single(c => c.Id == "write-access").State == CheckState.Pass);
    Require(LaunchSafety.CanWrite(Path.Combine(root, "elevation/Config")) && !LaunchSafety.CanWrite(Path.Combine(root, "elevation/missing")));
    Require(Directory.GetFiles(Path.Combine(root, "elevation/Config")).Length == 1);
    // Fix write access: PowerShell and icacls by full System32 path, never by bare name with administrator rights.
    var grant = LaunchSafety.GrantWriteAccessStart([@"D:\Games\DCS World's\bin\"], "S-1-5-21-1-2-3-1001");
    var script = Encoding.Unicode.GetString(Convert.FromBase64String(grant.Arguments[(grant.Arguments.LastIndexOf(' ') + 1)..]));
    Require(grant is { Verb: "runas", UseShellExecute: true } && grant.FileName == Path.Combine(Environment.SystemDirectory, @"WindowsPowerShell\v1.0\powershell.exe"), grant.FileName);
    Require(script.Contains("& '" + Path.Combine(Environment.SystemDirectory, "icacls.exe") + "' 'D:\\Games\\DCS World''s\\bin' /grant '*S-1-5-21-1-2-3-1001:(OI)(CI)M'", StringComparison.Ordinal), script);
});
Test("Junctions above the authorized root are accepted, links below it are rejected", () =>
{
    var target = Path.GetFullPath(Path.Combine(root, "junction/target")); Directory.CreateDirectory(target);
    var link = Path.GetFullPath(Path.Combine(root, "junction/moved")); var inner = Path.GetFullPath(Path.Combine(root, "junction/real/linked"));
    Directory.CreateDirectory(Path.Combine(root, "junction/real"));
    foreach (var (from, to) in new[] { (link, target), (inner, target) })
    {
        using var mklink = Process.Start(new ProcessStartInfo("cmd.exe", $"/c mklink /J \"{from}\" \"{to}\"") { UseShellExecute = false, RedirectStandardOutput = true, CreateNoWindow = true })!;
        mklink.WaitForExit(); Require(mklink.ExitCode == 0, "mklink /J failed");
    }
    Require(PathPolicy.UnderRoot(link, "Config/options.lua").StartsWith(link, StringComparison.OrdinalIgnoreCase));
    PathPolicy.RejectReparsePoints(Path.Combine(link, "options.lua"));
    Throws<InvalidDataException>(() => PathPolicy.UnderRoot(Path.Combine(root, "junction/real"), "linked/options.lua"));
    Throws<InvalidDataException>(() => PathPolicy.RejectReparsePoints(link));
});
Test("A profile replacing the applied one previews and applies directly over it", () =>
{
    var (fixture, runtime, _, options, exe) = LaunchFixture("replace");
    var service = new ControlService(Path.Combine(workspace, ".cache"), fixture.StateRoot);
    var p = new VrProfile { FrameGen = FrameGeneration.Nvidia, QuadViews = QuadProvider.None };
    var inventory = new InventorySnapshot { DcsExecutable = exe, OptionsPath = options, PimaxRuntime = runtime };
    var plan = service.Preview(p, inventory);
    Require(Readiness.Check(p, inventory, service).Checks.Single(c => c.Id == "active-backup").State == CheckState.Pass, "An applied profile is never a blocker");
    var before = service.Originals.Status();
    Require(service.Apply(plan).Current.Status == "applied" && service.Originals.Status() is { State: "applied" } after && after.Files.Count(f => f.Action == "settings") == 1, "Applied over the first profile");
    Require(service.Originals.Status().Files.Single(f => f.Action == "settings").Path == before.Files.Single(f => f.Action == "settings").Path, "options.lua keeps its first original");
    Require(service.Preview(p, inventory).Files.Count == plan.Files.Count && service.RestoreOriginals().Complete && File.ReadAllText(options) == Lua);
});
Test("Preview removes its verified extractions", () =>
{
    var (fixture, runtime, _, options, exe) = LaunchFixture("staging");
    Require(fixture.RestoreOriginals().Complete);
    var service = new ControlService(Path.Combine(workspace, ".cache"), fixture.StateRoot); // .cache/packages holds the pinned archives.
    service.Preview(new() { FrameGen = FrameGeneration.Nvidia, QuadViews = QuadProvider.None }, new() { DcsExecutable = exe, OptionsPath = options, PimaxRuntime = runtime });
    var staging = Path.Combine(service.StateRoot, "cache/staging");
    Require(!Directory.Exists(staging) || Directory.GetDirectories(staging).Length == 0);
});
Test("Lua decodes numeric, hexadecimal and skip escapes and compares numbers by value", () =>
{
    var lua = new LuaOptions("options={graphics={maxFPS=0x5A, scale=.5, neg=-1e2, s=\"\\65\\x42\\z   C\"}}");
    Require(LuaOptions.NormalizeLiteral(lua.Get("graphics", "maxFPS")) == LuaOptions.NormalizeLiteral("90.0"));
    Require(LuaOptions.NormalizeLiteral(lua.Get("graphics", "scale")) == LuaOptions.NormalizeLiteral("0.5"));
    Require(LuaOptions.NormalizeLiteral(lua.Get("graphics", "neg")) == LuaOptions.NormalizeLiteral("-100"));
    // DCS uses Lua 5.1: \ddd is decimal; \x and \z are not escapes and keep their letter.
    Require(LuaOptions.NormalizeLiteral(lua.Get("graphics", "s")) == LuaOptions.NormalizeLiteral("\"Ax42z   C\""));
    Throws<InvalidDataException>(() => new LuaOptions("options={a=\"\\300\"}"));
    Throws<InvalidDataException>(() => new LuaOptions("options={a=0x}"));
});
Test("NVIDIA signer requires the exact organization", () =>
{
    Require(NativeBinary.IsNvidiaSigner("CN=NVIDIA Corporation, OU=2-J, O=NVIDIA Corporation, L=Santa Clara, S=California, C=US"));
    Require(!NativeBinary.IsNvidiaSigner("CN=NVIDIA Corporation, O=Not NVIDIA Corporation Ltd, C=US"));
    Require(!NativeBinary.IsNvidiaSigner("CN=NVIDIA Corporation"));
    Require(!NativeBinary.IsNvidiaSigner(null));
});
Test("Component-normalized INI keeps launch working and Back to stock DCS removes it either way", () =>
{
    var ini = ConfigurationWriters.Cheeky(new VrProfile { NeuralRendering = true, NeuralIntensity = .35 });
    var target = Path.Combine(root, "ini-normalized/CheekyFoveatedDLSS.ini");
    var store = new OriginalsStore(Path.Combine(root, "ini-normalized/state"));
    var plan = new ApplyPlan("ini", "ini", [new(target, null, Encoding.UTF8.GetBytes(ini), "DLSS and gaze settings", IniValues: IniFile.Parse(ini))], new Dictionary<string, string>(), "DCS.exe");
    var applied = store.Apply(plan).Current;
    // What Cheeky 0.5.x wrote back in a real DCS start: extra defaults and float32 formatting.
    File.WriteAllText(target, ini.Replace("NrIntensity=0.35", "NrIntensity=0.349999994").Replace("TransitionWidth=0.04", "TransitionWidth=0.0399999991") + "CenterPreset=0\nRrCenterPreset=0\n");
    Require(IniFile.Matches(File.ReadAllText(target), applied.Entries[0].IniValues!));
    Require(store.RestoreOriginals().Complete && !File.Exists(target));
    var second = store.Apply(plan).Current;
    File.WriteAllText(target, ini.Replace("NrEnabled=1", "NrEnabled=0"));
    Require(!IniFile.Matches(File.ReadAllText(target), second.Entries[0].IniValues!));
    Require(store.RestoreOriginals().Complete && !File.Exists(target));
});
Test("Steam edition launch keeps the profile environment", () =>
{
    var steamExe = Make("steam-env/steamapps/common/DCSWorld/bin/DCS.exe", "fixture"); var options = Make("steam-env/options.lua", Lua);
    var runtime = Make("steam-env/runtime.json", "{\"runtime\":{\"library_path\":\"runtime.dll\"}}"); Make("steam-env/runtime.dll", "fixture");
    var steam = new DeploymentPlanner(new(null, null, null)).Build(new VrProfile(), new() { DcsExecutable = steamExe, OptionsPath = options, PimaxRuntime = runtime }, Path.Combine(root, "steam-env/managed"));
    Require(steam.LaunchEnvironment["SteamAppId"] == "223750" && steam.LaunchEnvironment["SteamGameId"] == "223750");
    var standaloneExe = Make("standalone-env/DCS World/bin/DCS.exe", "fixture"); var standaloneOptions = Make("standalone-env/options.lua", Lua);
    var standalone = new DeploymentPlanner(new(null, null, null)).Build(new VrProfile(), new() { DcsExecutable = standaloneExe, OptionsPath = standaloneOptions, PimaxRuntime = runtime }, Path.Combine(root, "standalone-env/managed"));
    Require(!standalone.LaunchEnvironment.ContainsKey("SteamAppId"));
});
Test("Restore removes declared component logs only, never other files", () =>
{
    var bin = Path.Combine(root, "runtime-logs/bin"); Directory.CreateDirectory(bin);
    var keep = Make("runtime-logs/bin/user.log", "not ours");
    var loader = Path.Combine(bin, "dxgi.dll"); var host = Path.Combine(bin, "Comp/Host.dll");
    var logs = new[] { Path.Combine(bin, "Comp-Loader.log"), Path.Combine(bin, "Comp/Comp-Host.log"), Path.Combine(bin, "Comp/not-a-log.txt") };
    var store = new OriginalsStore(Path.Combine(root, "runtime-logs/state"));
    store.Apply(new ApplyPlan("logs", "logs", [new(loader, null, [1], "loader", RuntimeLogs: logs), new(host, null, [2], "host")], new Dictionary<string, string>(), "DCS.exe"));
    File.WriteAllText(logs[0], "runtime"); File.WriteAllText(logs[1], "runtime"); File.WriteAllText(logs[2], "not a log");
    Require(store.RestoreOriginals().Complete);
    Require(!File.Exists(loader) && !File.Exists(logs[0]) && !File.Exists(logs[1]) && File.Exists(logs[2]) && File.Exists(keep));
});
Test("Eye-tracked Sboys profile without a gaze bridge is flagged, not blocked", () =>
{
    var p = new VrProfile { Runtime = RuntimeKind.SboysSteamVr, QuadViews = QuadProvider.QuadViewsFoveated, Gaze = GazeMode.EyeTracked };
    var issues = ProfileValidation.Validate(p, new InventorySnapshot { DcsExecutable = "x", OptionsPath = "y", SteamVrRuntime = "z" });
    Require(issues.Single(i => i.Code == "gaze-bridge-missing").Severity == IssueSeverity.Warning);
    Require(!ProfileValidation.Validate(p with { Gaze = GazeMode.Fixed }, new InventorySnapshot { DcsExecutable = "x", OptionsPath = "y", SteamVrRuntime = "z" }).Any(i => i.Code == "gaze-bridge-missing"));
});
Test("INI comparison is section-aware and ignores trailing comments", () =>
{
    var owned = IniFile.Parse("[A]\nX=1\n");
    Require(IniFile.Matches("[A]\nX=1 ; added by the component\n[B]\nX=2\n", owned));
    Require(!IniFile.Matches("[B]\nX=1\n[A]\nX=2\n", owned));
    Require(IniFile.Matches("[A] ; owned by the component\nX=1\n", owned));
});
Test("Sboys 1.3 provides eye gaze through SteamVR without a bridge", () =>
{
    var p = new VrProfile { Runtime = RuntimeKind.SboysSteamVr, QuadViews = QuadProvider.QuadViewsFoveated, Gaze = GazeMode.EyeTracked };
    InventorySnapshot With(string version) => new() { DcsExecutable = "x", OptionsPath = "y", SteamVrRuntime = "z", Drivers = [new("CustomHeadsetOpenVR", root, true, false, version)] };
    Require(GazeBridge.RuntimeProvidesGaze(With("1.3.0")) && GazeBridge.RuntimeProvidesGaze(With("1.4.1")));
    Require(!GazeBridge.RuntimeProvidesGaze(With("1.3.0-beta.2")) && !GazeBridge.RuntimeProvidesGaze(With("1.2.9")));
    Require(!ProfileValidation.Validate(p, With("1.3.0")).Any(i => i.Code == "gaze-bridge-missing"));
    Require(ProfileValidation.Validate(p, With("1.2.9")).Any(i => i.Code == "gaze-bridge-missing"));
    var report = Readiness.Check(p, With("1.3.0"), new ControlService(root, Path.Combine(root, "sboys-gaze/state")));
    Require(report.Checks.Single(c => c.Id == "gaze-bridge").State == CheckState.Manual);
});
// Pimax Play's global.json as stored on a Crystal Super: runtime_quadviews_fine_fov_<eye>_<side> is the share left OUT of the focus.
string PimaxJson(int type, double outer, double nasal, double up, double down, double gaze = .25, double periphery = .1919, int transition = 1) =>
    "{\"piplay_quadviews_fine_type\":" + type + ",\"piplay_quadviews_quick_horizontal_gaze_fov_scale\":0.33,\"piplay_quadviews_quick_vertical_gaze_fov_scale\":0.33,"
    + "\"runtime_quadviews_horizontal_fov_scale\":0.26,\"runtime_quadviews_vertical_fov_scale\":0.37,"
    + FormattableString.Invariant($"\"runtime_quadviews_fine_fov_left_left\":{outer},\"runtime_quadviews_fine_fov_left_right\":{nasal},\"runtime_quadviews_fine_fov_left_up\":{up},\"runtime_quadviews_fine_fov_left_down\":{down},")
    + FormattableString.Invariant($"\"runtime_quadviews_fine_fov_right_left\":{nasal},\"runtime_quadviews_fine_fov_right_right\":{outer},\"runtime_quadviews_fine_fov_right_up\":{up},\"runtime_quadviews_fine_fov_right_down\":{down},")
    + FormattableString.Invariant($"\"runtime_quadviews_gaze_resolution_scale\":{gaze},\"runtime_quadviews_periphery_resolution_scale\":{periphery},\"runtime_quadviews_focus_transition_type\":{transition},\"runtime_quadviews_focus_blend_area\":0.05}}");
Test("Setup detection reads the Sboys route, tracking, gaze, refresh and Pimax Quad View values", () =>
{
    var log = Make("detect/vrserver.txt", "Sat 19:47 [Info] - Active HMD set to null.Null Serial Number\nSat 19:48 [Info] - Active HMD set to CustomHeadsetOpenVR.PimaxSlamCustomHMD\n");
    var vr = Make("detect/steamvr.vrsettings", "{\"steamvr\":{\"preferredRefreshRate\":72}}");
    var pimax = Make("detect/global.json", PimaxJson(1, .66, .20, .66, .66));
    var sources = new DetectionSources { SteamVrServerLog = log, SteamVrSettings = vr, PimaxPlaySettings = pimax, NeuralRuntimeFolders = [], ProcessRunning = name => name is "vrserver" or "pi_server" };
    var inventory = new InventorySnapshot { Drivers = [new("CustomHeadsetOpenVR", root, true, false, "1.3.0")] };
    var result = SetupDetection.Detect(ProfilePresets.All.Single(x => x.Id == "pimax-combined"), inventory, sources);
    var p = result.Profile;
    Require(result.Active.Route == RuntimeKind.SboysSteamVr && p.Runtime == RuntimeKind.SboysSteamVr && result.Detected.Any(d => d.Field == "tracking" && d.Value.StartsWith("SLAM", StringComparison.Ordinal)) && p.Gaze == GazeMode.EyeTracked);
    // Fine mode 33/10 → Center left and right, 33/33 top and bottom: a focus of the percentages Pimax Play shows, 0.43 × 0.66 at 1.125.
    Require(p.HeadsetRefreshHz == 72 && Math.Abs(p.QuadFocusScale - 1.125) < 1e-9 && Math.Abs(p.PeripheralScale - .198062) < 1e-9 && Math.Abs(p.FoveaWidth - .43) < 1e-9 && Math.Abs(p.FoveaHeight - .66) < 1e-9 && p.QuadEdgeBlend == .2);
    Require(p.FoveaSource == FoveaSource.PimaxPlay && p.Id == "pimax-combined" && result.Detected.Count >= 8); // identity is left to the interface's naming
    Require(result.Notes.Any(n => n.StartsWith("Pimax Play · Fine: Center Resolution 113%, Peripheral Resolution 20%, Top → Center 33%")) && result.Notes.Any(n => n.Contains("centres the focus on your gaze")));
    // Detection shows Pimax Play's own labels and values, not converted fractions.
    Require(result.Detected.Single(d => d.Label == "L-Eye Right → Center").Value == "10%" && result.Detected.Single(d => d.Label == "Center Resolution").Value == "113%" && result.Detected.All(d => d.Label != "Focus width"));
    Require(!ProfileValidation.Validate(p).Any(i => i.Code == "peripheral-scale"));
});
Test("The focus is the percentage Pimax Play shows", () =>
{
    // Quick 33 %: the runtime stores 0.33 per side; the focus is 0.33 × 0.33 of the view (Pimax's own runtime renders 0.67).
    var quick = PimaxFovea.Read(Make("pimax-quick/global.json", PimaxJson(0, .33, .33, .33, .33)))!;
    Require(quick.Mode == "Quick" && Math.Abs(quick.Converted.Width - .33) < 1e-9 && Math.Abs(quick.Converted.Height - .33) < 1e-9 && quick.Converted.FocusScale == 1.125 && !quick.Converted.Asymmetric && !quick.Converted.Clamped);
    // The user's Pimax Play 2026-10 page: Quick 25 %, Center 120 %, Peripheral 15 % → 0.25 × 0.25 at 1.2, periphery 0.15 (0.1486 clamped).
    var user = PimaxFovea.Read(Make("pimax-user/global.json", PimaxJson(0, .25, .25, .25, .25, gaze: .28, periphery: .1414)))!;
    Require(user.Play.CenterResolution == 120 && user.Play.PeripheralResolution == 15 && user.Converted.Width == .25 && user.Converted.Height == .25 && Math.Abs(user.Converted.FocusScale - 1.2) < 1e-9 && user.Converted.PeripheralScale == .15, user.Play.Short);
    Require(PimaxPlayUnits.FocusPixels(5424, .25, 1.2) == 1628 && PimaxPlayUnits.FocusPixels(5356, .25, 1.2) == 1606);
    // Without saved per-side values the Quick sliders are used; the stale runtime_*_fov_scale pair (0.26/0.37) never is.
    var sliders = PimaxFovea.Read(Make("pimax-sliders/global.json", "{\"runtime_quadviews_gaze_resolution_scale\":0.25,\"runtime_quadviews_periphery_resolution_scale\":0.1919,\"runtime_quadviews_horizontal_fov_scale\":0.26,\"runtime_quadviews_vertical_fov_scale\":0.37,\"piplay_quadviews_quick_horizontal_gaze_fov_scale\":0.33,\"piplay_quadviews_quick_vertical_gaze_fov_scale\":0.33}"))!;
    // Without a transition key Pimax Play shows Linear, so the transition is on.
    Require(sliders.FromQuickSliders && Math.Abs(sliders.Converted.Width - .33) < 1e-9 && sliders.Converted.Transition && sliders.Play.TransitionMode == "Linear" && sliders.Mismatch is null);
    // A focus larger than the bundled provider's 90 % cap is capped and reported in Pimax Play's units.
    var wide = PimaxFovea.Read(Make("pimax-wide/global.json", PimaxJson(0, .95, .95, .95, .95)))!;
    Require(wide.Converted.Clamped && wide.Converted.Width == .9 && Math.Abs(wide.Converted.Height - .9) < 1e-9 && Math.Abs(wide.Converted.RequestedWidth - .95) < 1e-9);
    Require(PimaxFovea.CapNote(wide) is { } cap && cap.Contains("Horizontal FOV is 95% and Vertical FOV is 95%") && cap.Contains("so it renders 90%") && PimaxFovea.Notes(wide).Contains(cap) && PimaxFovea.CapNote(quick) is null);
    Require(PimaxFovea.Read(Path.Combine(root, "pimax-missing.json")) is null && PimaxFovea.Read(Make("pimax-bad/global.json", "{\"runtime_quadviews_gaze_resolution_scale\":\"x\"}")) is null);
});
Test("A Pimax Quad View preset is not read as Custom values (issue 19, Pimax EVO 2.0)", () =>
{
    // Pimax EVO 2.0 on a preset (Quality, level 2) rewrites the Custom page's runtime_* values at start-up (Fine 33/10 · 33/33,
    // Center 175%): read as Custom they gave a 0.43 × 0.67 focus at 1.75× (5166×7586 per eye at 6812×6502), ~90% of stereo.
    string Evo(int? level) => PimaxJson(0, .6666667, .2, .6666667, .6666667, gaze: .5, periphery: .09, transition: 0).TrimEnd('}')
        + (level is { } l ? ",\"runtime_quadviews_rendering_level\":" + l : "") + "}";
    var quality = PimaxFovea.Read(Make("pimax-preset/global.json", Evo(2)))!;
    Require(quality.Preset && !quality.Unreadable && quality.Measured == PimaxPresets.Quality && quality.PresetName == "Quality" && quality.Short == "preset Quality" && quality.Mismatch is null);
    // A known preset is rendered as measured on Pimax's own Quad Views (PimaxPresets), not with the Custom page's saved values and
    // no longer with the profile's own (until 0.6.6: "built into Pimax and saved nowhere").
    Require(PimaxFovea.Summary(quality) == "Pimax · Quad View preset Quality: focus 33% × 33% of the view with eye tracking, 46% × 45% of the view fixed, center 1.225×, periphery 0.32×." && PimaxFovea.Notes(quality).Count == 2
        && PimaxFovea.Notes(quality)[1] == "Pimax's Quad View preset is Quality. Bundled Quad Views renders it as Pimax's own Quad Views does: with eye tracking a focus 33% × 33% of the view, with a fixed focus 46% × 45% of the view, at 1.225× and the periphery at 0.32×.", string.Join(" / ", PimaxFovea.Notes(quality)));
    var p = new VrProfile { QuadViews = QuadProvider.QuadViewsFoveated, FoveaWidth = .57, FoveaHeight = .34, QuadFocusScale = 1, PeripheralScale = .19, QuadVerticalOffset = -.1 };
    var path = Make("pimax-preset/global.json", Evo(2));
    var resolved = PimaxFovea.Resolve(p, path);
    Require(resolved.Applies && resolved.Pimax is { Preset: true } && resolved.Profile == p with { FoveaWidth = PimaxPresets.Quality.TrackedWidth, FoveaHeight = PimaxPresets.Quality.TrackedHeight, QuadFocusScale = 1.225, PeripheralScale = .32, QuadVerticalOffset = 0 }, "an eye-tracked profile: the preset's eye-tracked focus, the profile's edge blending, no offset");
    var still = PimaxFovea.Resolve(p with { Gaze = GazeMode.Fixed }, path).Profile;
    Require(still.FoveaWidth == PimaxPresets.FocusWidth && still.FoveaHeight == PimaxPresets.FocusHeight && still.QuadFocusScale == 1.225 && ConfigurationWriters.QuadViews(still).Contains("horizontal_fixed_section=0.457313503") && ConfigurationWriters.QuadViews(still).Contains("force_no_eye_tracking=1"), "a fixed focus: the size measured without eye tracking");
    var quad = ConfigurationWriters.QuadViews(resolved.Profile);
    Require(quad.Contains("horizontal_focus_section=0.334632264") && quad.Contains("vertical_focus_section=0.332672793") && quad.Contains("horizontal_fixed_section=0.334632264") && quad.Contains("focus_multiplier=1.225") && quad.Contains("peripheral_multiplier=0.32") && !quad.Contains("_offset"), quad);
    // Values written before (the profile's own, by 0.6.6) are reported as changed, with a message that names the preset.
    var stale = new AppliedFovea("preset 2", .57, .34, 1, .19, .2);
    Require(!PimaxFovea.SameFovea(resolved.Profile, stale) && PimaxFovea.ChangedSinceApply(p, stale, path) == "Pimax uses its Quad View preset Quality. Launch DCS updates the focus area to it (33% × 33% of the view)."
        && PimaxFovea.WillUpdate(quality) == "Pimax uses its Quad View preset Quality: focus will be updated to 33% × 33% of the view at launch." && PimaxFovea.Updated(quality, GazeMode.Fixed) == "Pimax uses its Quad View preset Quality: focus updated to 46% × 45% of the view.");
    Require(PimaxFovea.ChangedSinceApply(p, AppliedFovea.From(resolved.Profile, quality.Stamp), path) is null, "applied with the preset: nothing to update");
    // Custom (5), the older Custom (4) and files without the key (older Pimax Play) still follow the saved values.
    foreach (var level in new int?[] { 5, 4, null })
    {
        var custom = PimaxFovea.Read(Make("pimax-custom/global.json", Evo(level)))!;
        Require(!custom.Preset && Math.Abs(custom.Converted.Width - .4333333) < 1e-6 && Math.Abs(custom.Converted.Height - .6666667) < 1e-6 && custom.Converted.FocusScale == 1.75);
        // So large a focus at 1.75× is about as heavy as stereo; the notes say so.
        Require(PimaxFovea.Notes(custom).Any(n => n.Contains("% of the pixels of normal stereo rendering")), string.Join(" / ", PimaxFovea.Notes(custom)));
    }
    Require(PimaxFovea.Read(Make("pimax-off/global.json", Evo(-1)))!.PresetName == "Off" && PimaxFovea.Read(Make("pimax-perf/global.json", Evo(0)))!.PresetName == "Performance");
    // The preset is part of the stamp, so switching presets is seen as a change.
    Require(quality.Stamp != PimaxFovea.Read(Make("pimax-extreme/global.json", Evo(3)))!.Stamp);
    // With a preset the stamp is the level alone: EVO rewriting the Custom values at start-up is no change.
    var rewritten = PimaxFovea.Read(Make("pimax-preset-rewritten/global.json", PimaxJson(0, .25, .25, .25, .25, gaze: .28, periphery: .1414).TrimEnd('}') + ",\"runtime_quadviews_rendering_level\":2}"))!;
    Require(rewritten.Preset && rewritten.Stamp == quality.Stamp && quality.Stamp == "preset 2", "preset stamp ignores the Custom values");
    Require(PimaxFovea.Read(Make("pimax-custom-a/global.json", Evo(5)))!.Stamp != PimaxFovea.Read(Make("pimax-custom-b/global.json", PimaxJson(0, .25, .25, .25, .25).TrimEnd('}') + ",\"runtime_quadviews_rendering_level\":5}"))!.Stamp, "Custom: the values count");
    // Quad View Off (level -1) is not a preset: a plain note for bundled Quad Views, a warning for Pimax native.
    var off = PimaxFovea.Read(Make("pimax-off/global.json", Evo(-1)))!;
    Require(off.QuadViewsOff && off.Short == "Quad View Off" && PimaxFovea.Summary(off) == "Pimax · Quad View is Off." && !PimaxFovea.PresetNote(off).Contains("preset", StringComparison.OrdinalIgnoreCase)
        && PimaxFovea.PresetNote(off).Contains("own focus values") && !quality.QuadViewsOff && PimaxFovea.NativeOffWarning.Contains("no focus area"), "Quad View Off");
    Require(PimaxFovea.ChangedSinceApply(p, stale, Make("pimax-off/global.json", Evo(-1))) is { } offChanged && offChanged.Contains("Off in Pimax") && !offChanged.Contains("preset"), "Off: its own message");
    // Setup detection takes the preset's values and names it; Quad View Off and a level this version does not know keep the profile's own.
    var sources = new DetectionSources { PimaxPlaySettings = path, SteamVrServerLog = Path.Combine(root, "none/vrserver.txt"), SteamVrSettings = Path.Combine(root, "none/steamvr.vrsettings"), NeuralRuntimeFolders = [], ProcessRunning = _ => false };
    var detected = SetupDetection.Detect(p, new InventorySnapshot(), sources);
    Require(detected.Profile.FoveaSource == FoveaSource.PimaxPlay && detected.Profile.FoveaWidth == PimaxPresets.Quality.TrackedWidth && detected.Profile.QuadFocusScale == 1.225 && detected.Notes.Any(n => n.Contains("preset is Quality")), string.Join(" / ", detected.Notes));
    var unknown = PimaxFovea.Read(Make("pimax-level6/global.json", Evo(6)))!;
    Require(unknown.Unreadable && unknown.Measured is null && PimaxFovea.Resolve(p, unknown.Path).Profile == p && PimaxFovea.PresetNote(unknown).Contains("has no values for") && off.Unreadable && PimaxFovea.Resolve(p, off.Path).Profile == p
        && PimaxFovea.WillUpdate(off) == "Quad View is Off in Pimax: focus will be updated to this profile's own values at launch." && PimaxFovea.WillUpdate(unknown).Contains("which cannot be read"), "Off and unknown levels: the profile's own values");
    var offDetected = SetupDetection.Detect(p, new InventorySnapshot(), new DetectionSources { PimaxPlaySettings = off.Path, SteamVrServerLog = sources.SteamVrServerLog, SteamVrSettings = sources.SteamVrSettings, NeuralRuntimeFolders = [], ProcessRunning = _ => false });
    Require(offDetected.Profile.FoveaWidth == .57 && offDetected.Profile.QuadFocusScale == 1, "Off: detection keeps the profile's own focus values");
});
Test("Pimax's Quad View presets: the fixed focus as measured, the eye-tracked one derived from the runtime's log by the fitted rule (2026-11-17, Crystal Super, 5424 x 5356)", () =>
{
    // artifacts/issues/fovea-presets. The rule: a "focus fov" number is a half field of view in radians, and the focus share of
    // the view is the number over half the view's angle on that axis. It reproduces the measured rectangle of "non-foveated
    // focus fov = 0.41" (observer tangents, both eyes) and, through it, every side's tangent within 0.0001.
    double shareH = PimaxPresets.Share(PimaxPresets.FixedHalfFov, PimaxPresets.ViewHalfAngleH), shareV = PimaxPresets.Share(PimaxPresets.FixedHalfFov, PimaxPresets.ViewHalfAngleV);
    Require(Math.Abs(shareH - PimaxPresets.FocusWidth) < 5e-5 && Math.Abs(shareV - PimaxPresets.FocusHeight) < 5e-5 && Math.Abs(PimaxPresets.FocusWidth - .4573) < 5e-5 && Math.Abs(PimaxPresets.FocusHeight - .4546) < 5e-5, $"{shareH} x {shareV}");
    const double centre = (-0.6277 + 0.5438) / 2, viewHalfH = (1.5293 + 1.0324) / 2, viewHalfV = 1.2648;
    foreach (var (side, measuredTan, predictedTan) in new[] { ("left", -0.6277, centre - shareH * viewHalfH), ("right", 0.5438, centre + shareH * viewHalfH), ("up", 0.5750, shareV * viewHalfV), ("down", -0.5750, -shareV * viewHalfV),
        ("right eye, left", -0.5438, -centre - shareH * viewHalfH), ("right eye, right", 0.6277, -centre + shareH * viewHalfH) })
        Require(Math.Abs(measuredTan - predictedTan) < 1e-4, $"{side}: measured {measuredTan}, the rule gives {predictedTan}");
    // The candidates that do not fit: a share of each side's own tangent, and a plain share of the half width (Custom's rule: 0.70 measured as 70.00 %).
    Require(Math.Abs(.41 * 1.0324 - 0.5438) > .1 && Math.Abs(.41 * viewHalfH - (0.6277 + 0.5438) / 2) > .05);
    (PimaxPreset Preset, double Focus, double Periphery, int PeripheryW, int PeripheryH, int FocusW, int FocusH, double TrackedW, double TrackedH)[] table =
    [
        (PimaxPresets.Performance, 1.0, .30, 1628, 1606, 2480, 2436, .2677, .2994), (PimaxPresets.Balanced, 1.1, .32, 1736, 1714, 2728, 2678, .3123, .3216),
        (PimaxPresets.Quality, 1.225, .32, 1736, 1714, 3038, 2984, .3346, .3327), (PimaxPresets.Extreme, 1.35, .32, 1736, 1714, 3348, 3288, .3904, .3327),
    ];
    foreach (var m in table)
    {
        // The Custom page's saved values (here Quick 30 at 120 %) are not in use with a preset.
        var read = PimaxFovea.Read(Make("pimax-presets/" + m.Preset.Name + ".json", PimaxJson(0, .30, .30, .30, .30, gaze: .28, periphery: .1919).TrimEnd('}') + ",\"runtime_quadviews_rendering_level\":" + m.Preset.Level + "}"))!;
        var c = read.Converted;
        Require(read.Measured == m.Preset && c.Preset == m.Preset.Name && c.FocusScale == m.Focus && c.PeripheralScale == m.Periphery && !c.Clamped && !c.Asymmetric && c.Transition && read.Mismatch is null && read.Stamp == "preset " + m.Preset.Level, m.Preset.Name);
        // Fixed focus (no eye tracking): measured, and the runtime's recommended sizes within two pixels.
        var still = PimaxFovea.Resolve(new VrProfile { QuadViews = QuadProvider.QuadViewsFoveated, Gaze = GazeMode.Fixed, QuadEdgeBlend = .15 }, read.Path).Profile;
        Require(c.FixedWidth == PimaxPresets.FocusWidth && c.FixedHeight == PimaxPresets.FocusHeight && still.FoveaWidth == c.FixedWidth && still.FoveaHeight == c.FixedHeight && still.QuadFocusScale == m.Focus && still.PeripheralScale == m.Periphery && still.QuadEdgeBlend == .15
            && PimaxFovea.FocusShort(c, GazeMode.Fixed) == "46% × 45% of the view" && !ProfileValidation.Validate(still).Any(i => i.Severity == IssueSeverity.Error), m.Preset.Name + " fixed");
        int fw = PimaxPlayUnits.FocusPixels(5424, still.FoveaWidth, still.QuadFocusScale), fh = PimaxPlayUnits.FocusPixels(5356, still.FoveaHeight, still.QuadFocusScale), pw = PimaxPlayUnits.FocusPixels(5424, 1, still.PeripheralScale), ph = PimaxPlayUnits.FocusPixels(5356, 1, still.PeripheralScale);
        Require(Math.Abs(fw - m.FocusW) <= 2 && Math.Abs(fh - m.FocusH) <= 2 && Math.Abs(pw - m.PeripheryW) <= 2 && Math.Abs(ph - m.PeripheryH) <= 2, $"{m.Preset.Name}: focus {fw} x {fh}, periphery {pw} x {ph}");
        // Eye tracked: derived from the runtime's "foveated focus fov" by the rule; the same densities.
        var tracked = PimaxFovea.Resolve(new VrProfile { QuadViews = QuadProvider.QuadViewsFoveated, Gaze = GazeMode.EyeTracked, QuadEdgeBlend = .15 }, read.Path).Profile;
        Require(Math.Abs(c.Width - m.TrackedW) < 5e-5 && Math.Abs(c.Height - m.TrackedH) < 5e-5 && c.Width == m.Preset.TrackedHalfFovH / PimaxPresets.ViewHalfAngleH && c.Height == m.Preset.TrackedHalfFovV / PimaxPresets.ViewHalfAngleV
            && tracked.FoveaWidth == c.Width && tracked.FoveaHeight == c.Height && tracked.QuadFocusScale == m.Focus && tracked.PeripheralScale == m.Periphery && c.NativeWidth == c.Width && c.NativeHeight == c.Height
            && c.Width < c.FixedWidth && c.Height < c.FixedHeight && !ProfileValidation.Validate(tracked).Any(i => i.Severity == IssueSeverity.Error), $"{m.Preset.Name} eye tracked: {c.Width} x {c.Height}");
    }
    Require(PimaxFovea.FocusShort(PimaxPresets.Convert(PimaxPresets.Performance)) == "27% × 30% of the view" && PimaxFovea.FocusShort(PimaxPresets.Convert(PimaxPresets.Balanced)) == "31% × 32% of the view"
        && PimaxFovea.FocusShort(PimaxPresets.Convert(PimaxPresets.Quality)) == "33% × 33% of the view" && PimaxFovea.FocusShort(PimaxPresets.Convert(PimaxPresets.Extreme)) == "39% × 33% of the view");
    // Custom keeps the number Pimax Play shows (30 is 30 % of the view, as up to 0.6.6); Pimax's own Quad Views renders 100 minus it
    // (its log, same folder: "fine fov left eye: L=0.700000 ...", focus 4556 x 4500 at 1.2).
    var custom = PimaxFovea.Read(Make("pimax-presets/custom30.json", PimaxJson(0, .30, .30, .30, .30, gaze: .28, periphery: .1919).TrimEnd('}') + ",\"runtime_quadviews_rendering_level\":5}"))!;
    Require(custom.Measured is null && !custom.Unreadable && custom.Converted.Preset is null && custom.Converted.FixedWidth == 0 && custom.Converted.For(GazeMode.Fixed) == custom.Converted.For(GazeMode.EyeTracked) && Math.Abs(custom.Converted.Width - .30) < 1e-9 && Math.Abs(custom.Converted.Height - .30) < 1e-9 && Math.Abs(custom.Converted.NativeWidth - .70) < 1e-9 && Math.Abs(custom.Converted.NativeHeight - .70) < 1e-9);
    Require(PimaxPlayUnits.FocusPixels(5424, custom.Converted.NativeWidth, custom.Converted.FocusScale) == 4556 && PimaxPlayUnits.FocusPixels(5356, custom.Converted.NativeHeight, custom.Converted.FocusScale) == 4500 && custom.Stamp.StartsWith("0.3|0.3|1.2|", StringComparison.Ordinal), custom.Stamp);
    Require(PimaxFovea.WillUpdate(custom) == "Pimax Play changed: focus will be updated to " + custom.Play.Short + " at launch." && PimaxFovea.Updated(custom) == "Pimax Play changed: focus updated to " + custom.Play.Short + ".", PimaxFovea.WillUpdate(custom));
    // The reporter's Fine values (GitHub #23): 40 + 15 and 34 + 34 as shown, 55 % x 68 %, unchanged; Pimax native renders 45 % x 32 % (its log: 2440 x 1714 at 1.0).
    var fine = PimaxFovea.Convert(new(.80, .30, .68, .68), new(.30, .80, .68, .68), .2, .1515, true);
    Require(Math.Abs(fine.Width - .55) < 1e-9 && Math.Abs(fine.Height - .68) < 1e-9 && Math.Abs(fine.NativeWidth - .45) < 1e-9 && Math.Abs(fine.NativeHeight - .32) < 1e-9 && fine.Asymmetric
        && PimaxPlayUnits.FocusPixels(5424, fine.NativeWidth, fine.FocusScale) == 2440 && PimaxPlayUnits.FocusPixels(5356, fine.NativeHeight, fine.FocusScale) == 1714);
});
Test("The focus area follows Pimax Play only for bundled Quad Views with Pimax Play as the source, and is never written to Pimax", () =>
{
    var path = Make("pimax-resolve/global.json", PimaxJson(1, .66, .20, .66, .66, transition: -1)); var before = File.ReadAllText(path);
    var p = new VrProfile { QuadViews = QuadProvider.QuadViewsFoveated, FoveaWidth = .5, FoveaHeight = .5, QuadEdgeBlend = .25 };
    var resolved = PimaxFovea.Resolve(p, path);
    Require(resolved.Applies && Math.Abs(resolved.Profile.FoveaWidth - .43) < 1e-9 && Math.Abs(resolved.Profile.FoveaHeight - .66) < 1e-9 && resolved.Profile.QuadFocusScale == 1.125 && resolved.Profile.QuadEdgeBlend == 0, "Pimax transition off means no edge blending");
    var quad = ConfigurationWriters.QuadViews(resolved.Profile);
    Require(quad.Contains("horizontal_focus_section=0.43") && quad.Contains("vertical_focus_section=0.66") && quad.Contains("focus_multiplier=1.125") && quad.Contains("peripheral_multiplier=0.198062"), quad);
    Require(PimaxFovea.Resolve(p with { FoveaSource = FoveaSource.Profile }, path).Profile == p with { FoveaSource = FoveaSource.Profile });
    Require(PimaxFovea.Resolve(p with { QuadViews = QuadProvider.PimaxNative }, path) is { Applies: false } native && native.Profile.FoveaWidth == .5);
    Require(PimaxFovea.Resolve(p with { QuadViewsLayerDirectory = "alternative" }, path).Profile.FoveaWidth == .5);
    var missing = PimaxFovea.Resolve(p, Path.Combine(root, "pimax-none.json"));
    Require(missing.Applies && missing.Pimax is null && missing.Profile == p && missing.Notes.Single().Contains("This profile's own focus values are used"));
    Require(File.ReadAllText(path) == before);
    // Launch reports Pimax values changed after Apply, and nothing when they are unchanged.
    // Profiles applied by earlier versions saved the converted values themselves; newer ones save the draft plus pimax-fovea.json.
    var written = AppliedFovea.From(resolved.Profile, resolved.Pimax!.Stamp);
    Require(PimaxFovea.ChangedSinceApply(resolved.Profile, path: path) is null && PimaxFovea.ChangedSinceApply(p, written, path) is null);
    File.WriteAllText(path, PimaxJson(0, .33, .33, .33, .33, transition: -1));
    Require(PimaxFovea.ChangedSinceApply(resolved.Profile, path: path) is { } changed && changed.Contains("Pimax Play now: Quick 33% × 33% · 113% · 20%"));
    Require(PimaxFovea.ChangedSinceApply(p, written, path) is { } changedDraft && changedDraft.Contains("Pimax Play now: Quick 33% × 33%"));
    Require(PimaxFovea.ChangedSinceApply(p with { FoveaSource = FoveaSource.Profile }, path: path) is null);
});
Test("Pimax Play's values are shown with Pimax Play's own conversion and rounding", () =>
{
    // The rules of Pimax Play's Quad View page (pimaxui quadviewFov store), on the float32 values Pimax stores.
    Require(PimaxPlayUnits.CenterResolution(.25) == 113 && PimaxPlayUnits.CenterResolution(.28) == 120 && PimaxPlayUnits.CenterResolution(0) == 50 && PimaxPlayUnits.CenterResolution(1) == 300);
    // Pimax's runtime log with Pimax Play 2026-10: gaze 0.28 → m_focusPixelDensity 1.2, periphery 0.1414 → m_peripheralPixelDensity 0.148572.
    Require(Math.Abs(PimaxPlayUnits.FocusDensity(.28) - 1.2) < 1e-9 && Math.Abs(PimaxPlayUnits.PeripheryDensity(.1414) - .148572) < 1e-9 && PimaxPlayUnits.PeripheralResolution(.1414) == 15);
    Require(PimaxPlayUnits.PeripheralResolution(.1918999999761581) == 20 && PimaxPlayUnits.PeripheralResolution(.1919) == 20 && PimaxPlayUnits.PeripheralResolution(0) == 1 && PimaxPlayUnits.PeripheralResolution(.0909) == 10);
    Require(PimaxPlayUnits.QuickFov(.3300000131130219) == 33 && PimaxPlayUnits.QuickFov(null) == 33 && PimaxPlayUnits.QuickFov(0) == 33 && PimaxPlayUnits.QuickFov(.01) == 5);
    Require(PimaxPlayUnits.FineFov(.6600000262260437) == 33 && PimaxPlayUnits.FineFov(.2000000029802322, inner: true) == 10 && PimaxPlayUnits.FineFov(.99) == 50 && PimaxPlayUnits.FineFov(.5799999833106995) == 29 && PimaxPlayUnits.FineFov(null, inner: true) == 10);
    Require(PimaxPlayUnits.VerticalOffset(0) == 0 && PimaxPlayUnits.VerticalOffset(null) == -10 && PimaxPlayUnits.VerticalOffset(-.05) == -10 && PimaxPlayUnits.VerticalOffset(.5) == 100);
    Require(PimaxPlayUnits.TransitionRange(.05000000074505806) == 5 && PimaxPlayUnits.TransitionRange(null) == 5 && PimaxPlayUnits.Alpha(.5) == 50 && PimaxPlayUnits.Alpha(null) == 50);
    Require(PimaxPlayUnits.TransitionMode(-1) == "Off" && PimaxPlayUnits.TransitionMode(0) == "Linear" && PimaxPlayUnits.TransitionMode(1) == "Alpha" && PimaxPlayUnits.TransitionMode(null) == "Linear" && PimaxPlayUnits.TransitionCurve(2) == "Sqrt" && PimaxPlayUnits.TransitionCurve(9) == "Linear");
    // Pimax's runtime rounds the focus to an even pixel count: its logged 4088×4038 (Quick 33 %) and 3478×2048 (Fine 33/10 · 33/33).
    Require(PimaxPlayUnits.FocusPixels(5424, .67, 1.125) == 4088 && PimaxPlayUnits.FocusPixels(5356, .67, 1.125) == 4038 && PimaxPlayUnits.FocusPixels(5424, .57, 1.125) == 3478 && PimaxPlayUnits.FocusPixels(5356, .34, 1.125) == 2048);
    // The user's global.json in Fine and in Quick mode: Pimax Play's labels, order and values.
    const string F33 = "0.6600000262260437", F10 = "0.2000000029802322", Q33 = "0.3300000131130219";
    string Saved(int type, string ll, string lr, string rl, string rr, string ud, double? offset = 0) =>
        "{\"piplay_quadviews_fine_type\":" + type + $",\"piplay_quadviews_quick_horizontal_gaze_fov_scale\":{Q33},\"piplay_quadviews_quick_vertical_gaze_fov_scale\":{Q33},"
        + $"\"piplay_quadviews_fine_fov_top_to_center\":{F33},\"piplay_quadviews_fine_fov_bottom_to_center\":{F33},\"piplay_quadviews_fine_fov_left_left_to_center\":{F33},\"piplay_quadviews_fine_fov_left_right_to_center\":{F10},\"piplay_quadviews_fine_fov_right_left_to_center\":{F10},\"piplay_quadviews_fine_fov_right_right_to_center\":{F33},"
        + $"\"runtime_quadviews_fine_fov_left_left\":{ll},\"runtime_quadviews_fine_fov_left_right\":{lr},\"runtime_quadviews_fine_fov_left_up\":{ud},\"runtime_quadviews_fine_fov_left_down\":{ud},"
        + $"\"runtime_quadviews_fine_fov_right_left\":{rl},\"runtime_quadviews_fine_fov_right_right\":{rr},\"runtime_quadviews_fine_fov_right_up\":{ud},\"runtime_quadviews_fine_fov_right_down\":{ud},"
        + "\"runtime_quadviews_gaze_resolution_scale\":0.25,\"runtime_quadviews_periphery_resolution_scale\":0.1918999999761581,\"runtime_quadviews_focus_transition_type\":1,\"runtime_quadviews_focus_blend_mode\":0,"
        + "\"runtime_quadviews_focus_blend_area\":0.05000000074505806,\"runtime_quadviews_focus_transition_opacity_percent\":0.5" + (offset is { } o ? FormattableString.Invariant($",\"runtime_quadviews_vertical_focus_offset\":{o}") : "") + "}";
    string Shows(PimaxQuadViewsSettings s) => string.Join(", ", s.Play.Controls.Select(c => c.Label + " " + c.Value));
    var fine = PimaxFovea.Read(Make("pimax-play-fine/global.json", Saved(1, F33, F10, F10, F33, F33)))!;
    Require(Shows(fine) == "Center Resolution 113%, Peripheral Resolution 20%, Top → Center 33%, Bottom → Center 33%, L-Eye Left → Center 33%, L-Eye Right → Center 10%, R-Eye Left → Center 10%, R-Eye Right → Center 33%, Transition Mode Alpha, Transition Range 5%, Alpha 50%", Shows(fine));
    Require(fine.Play.Short == "Fine 33/10 · 33/33 · 113% · 20%" && fine.Mismatch is null && Math.Abs(fine.Converted.Width - .43) < 1e-6 && Math.Abs(fine.Converted.Height - .66) < 1e-6 && fine.Converted.Transition);
    Require(PimaxFovea.Summary(fine).StartsWith("Pimax Play · Fine: Center Resolution 113%, Peripheral Resolution 20%, Top → Center 33%"));
    var quick = PimaxFovea.Read(Make("pimax-play-quick/global.json", Saved(0, Q33, Q33, Q33, Q33, Q33)))!;
    Require(Shows(quick) == "Center Resolution 113%, Peripheral Resolution 20%, Horizontal FOV 33%, Vertical FOV 33%, Vertical Offset 0, Transition Mode Alpha", Shows(quick));
    Require(quick.Play.Short == "Quick 33% × 33% · 113% · 20%" && quick.Mismatch is null && Math.Abs(quick.Converted.Width - .33) < 1e-6);
    Require(PimaxFovea.Read(Make("pimax-play-offset/global.json", Saved(0, Q33, Q33, Q33, Q33, Q33, offset: null)))!.Play.VerticalOffset == -10, "A missing offset shows Pimax Play's default");
    // Fine mode selected while the runtime still holds the Quick values (or the reverse): both are shown, the runtime's are used.
    var stale = PimaxFovea.Read(Make("pimax-play-stale/global.json", Saved(1, Q33, Q33, Q33, Q33, Q33)))!;
    Require(stale.Mismatch is { } m && m.Contains("L-Eye Right → Center shows 10% but the runtime uses 16%") && m.Contains("runtime renders with its own values") && Math.Abs(stale.Converted.Width - .33) < 1e-6, stale.Mismatch ?? "no mismatch");
    var quickStale = PimaxFovea.Read(Make("pimax-play-stale-quick/global.json", Saved(0, "0.3", "0.3", "0.3", "0.3", Q33)))!;
    Require(quickStale.Mismatch is { } q && q.Contains("Horizontal FOV shows 33% but the runtime uses 30%") && !q.Contains("Vertical FOV"), quickStale.Mismatch ?? "no mismatch");
    // The per-eye resolution comes from DCS's stereo views, not the Quad Views block logged before them.
    var log = Make("pimax-play-log/dcs.log", "x OpenXR:     View [0]: Recommended Width=1074 Height=1060 SampleCount=1\nx OpenXR:     View [1]: Recommended Width=1074 Height=1060 SampleCount=1\nx OpenXR:     View [2]: Recommended Width=3478 Height=2048 SampleCount=1\nx OpenXR:     View [3]: Recommended Width=3478 Height=2048 SampleCount=1\nx OpenXR:     View [0]: Recommended Width=5424 Height=5356 SampleCount=1\nx OpenXR:     View [1]: Recommended Width=5424 Height=5356 SampleCount=1\n");
    Require(PimaxFovea.ReadEyeResolution(log) == (5424, 5356) && PimaxFovea.ReadEyeResolution(Path.Combine(root, "pimax-play-log/none.log")) is null);
    // Only the head of dcs.log is read (the views are logged as the session starts), shared with a DCS still writing it,
    // and a changed file is read again.
    var stereo = "x OpenXR:     View [0]: Recommended Width=4000 Height=3900 SampleCount=1\nx OpenXR:     View [1]: Recommended Width=4000 Height=3900 SampleCount=1\n";
    var big = Make("pimax-play-log/big.log", stereo + new string('.', PimaxFovea.EyeResolutionHead) + "\n" + stereo.Replace("4000", "9999"));
    using (var writer = new FileStream(big, FileMode.Open, FileAccess.ReadWrite, FileShare.ReadWrite))
        Require(PimaxFovea.ReadEyeResolution(big) == (4000, 3900), "Views beyond the head are not read; the file stays shared");
    File.AppendAllText(log, "x OpenXR:     View [0]: Recommended Width=4000 Height=3900 SampleCount=1\nx OpenXR:     View [1]: Recommended Width=4000 Height=3900 SampleCount=1\n");
    Require(PimaxFovea.ReadEyeResolution(log) == (4000, 3900), "Read again when the file changed");
    Require(PimaxFovea.ParseEyeResolution("x OpenXR:     View [0]: Recommended Width=99999999999 Height=1 SampleCount=1\nx OpenXR:     View [1]: Recommended Width=1 Height=1") is null);
});
Test("This profile's focus is edited in Pimax Play's Quick units and maps exactly like Pimax Quick", () =>
{
    // Quick 25 % × 25 % · 120 % · 15 % is a focus of 0.25 × 0.25 at 1.2, periphery 0.1486.
    Require(PimaxPlayUnits.ShareFromQuickFov(25) == .25 && PimaxPlayUnits.DensityFromCenter(120) == 1.2 && PimaxPlayUnits.PeripheryFromPercent(15) == .1486 && PimaxPlayUnits.PeripheryFromPercent(20) == .1981);
    // Default profiles keep their stored values and show them in Quick units.
    var p = new VrProfile();
    Require(p.FoveaWidth == .57 && p.FoveaHeight == .34 && PimaxPlayUnits.ProfileShort(p) == "57% × 34% · 113% · 19%", PimaxPlayUnits.ProfileShort(p));
    Require(PimaxPlayUnits.ShareFromQuickFov(57) == .57 && PimaxPlayUnits.ShareFromQuickFov(34) == .34);
    for (var q = 10; q <= 90; q++) Require(PimaxPlayUnits.JsRound(PimaxPlayUnits.QuickFovFromShare(PimaxPlayUnits.ShareFromQuickFov(q))) == q, "FOV " + q);
    for (var c = 50; c <= 200; c++) Require(PimaxPlayUnits.JsRound(PimaxPlayUnits.CenterFromDensity(PimaxPlayUnits.DensityFromCenter(c))) == c && PimaxPlayUnits.CenterResolution((PimaxPlayUnits.DensityFromCenter(c) - .5) / 2.5) == c, "Center " + c);
    for (var r = 16; r <= 100; r++) Require(PimaxPlayUnits.JsRound(PimaxPlayUnits.PeripheralPercent(PimaxPlayUnits.PeripheryFromPercent(r))) == r && PimaxPlayUnits.PeripheralResolution((PimaxPlayUnits.PeripheryFromPercent(r) - .01) / .98) == r, "Peripheral " + r);
    // What Pimax Play would store for the same slider gives the same focus through the converter.
    foreach (var q in new[] { 10, 33, 50, 90 })
    {
        var share = PimaxPlayUnits.QuickStored(q);
        var converted = PimaxFovea.Convert(new(share, share, share, share), new(share, share, share, share), .25, .1919, true);
        Require(Math.Abs(converted.RequestedWidth - PimaxPlayUnits.ShareFromQuickFov(q)) < 1e-9, "Quick " + q);
    }
    // Every bundled Quad Views value the editor can produce stays within the profile's validated ranges.
    Require(!ProfileValidation.Validate(p with { QuadViews = QuadProvider.QuadViewsFoveated, FoveaWidth = PimaxPlayUnits.ShareFromQuickFov(90), FoveaHeight = PimaxPlayUnits.ShareFromQuickFov(10), QuadFocusScale = PimaxPlayUnits.DensityFromCenter(200), PeripheralScale = PimaxPlayUnits.PeripheryFromPercent(16) })
        .Any(i => i.Severity == IssueSeverity.Error));
});
Test("Vertical focus offset (GitHub #24): 0 as before, Pimax Play's -100 to 100, written for the fixed and the eye-tracked focus only when set, not live", () =>
{
    var own = new VrProfile { QuadViews = QuadProvider.QuadViewsFoveated, FoveaSource = FoveaSource.Profile };
    Require(own.QuadVerticalOffset == 0 && JsonData.Deserialize<VrProfile>("{\"quadViews\":\"QuadViewsFoveated\",\"foveaSource\":\"Profile\",\"foveaHeight\":0.4}")!.QuadVerticalOffset == 0, "0 by default, also for a profile saved before the setting");
    Require(ProfilePresets.All.All(p => p.QuadVerticalOffset == 0), "the built-in profiles have none");
    // 0 writes nothing: settings.cfg is byte for byte what it was, and the layer's own default applies.
    var plain = ConfigurationWriters.QuadViews(own);
    Require(!plain.Contains("_offset", StringComparison.Ordinal), "0: no offset key\n" + plain);
    // Pimax Play's Vertical Offset units: -100 to 100 is the layer's -0.5 to 0.5, and each value shows again as it was set.
    Require(PimaxPlayUnits.StoredFromOffset(-20) == -.1 && PimaxPlayUnits.StoredFromOffset(100) == .5 && PimaxPlayUnits.StoredFromOffset(-100) == -.5 && PimaxPlayUnits.OffsetFromStored(-.05) == -10);
    for (var v = -100; v <= 100; v++)
        Require(PimaxPlayUnits.JsRound(PimaxPlayUnits.OffsetFromStored(PimaxPlayUnits.StoredFromOffset(v))) == v && PimaxPlayUnits.VerticalOffset(PimaxPlayUnits.StoredFromOffset(v)) == v, "Vertical offset " + v);
    // Negative is down (Quad Views adds it to the gaze point's y, up positive): the same value for both focus kinds, like the sizes.
    var down = own with { QuadVerticalOffset = PimaxPlayUnits.StoredFromOffset(-20) };
    var text = ConfigurationWriters.QuadViews(down); var lines = text.Split('\n').Select(l => l.Trim()).ToArray();
    Require(lines.Contains("vertical_focus_offset=-0.1") && lines.Contains("vertical_fixed_offset=-0.1") && !text.Contains("horizontal_focus_offset", StringComparison.Ordinal) && !text.Contains("horizontal_fixed_offset", StringComparison.Ordinal), text);
    Require(Array.IndexOf(lines, "vertical_focus_offset=-0.1") > Array.IndexOf(lines, "[exe:DCS]") && Array.IndexOf(lines, "vertical_focus_offset=-0.1") == Array.IndexOf(lines, "vertical_focus_section=0.34") + 2, "in DCS's section, after the focus sizes");
    Require(text.Replace("vertical_fixed_offset=-0.1\n", "").Replace("vertical_focus_offset=-0.1\n", "") == plain, "nothing else in settings.cfg changes");
    var fixedText = ConfigurationWriters.QuadViews(down with { Gaze = GazeMode.Fixed, QuadVerticalOffset = .25 });
    Require(fixedText.Contains("force_no_eye_tracking=1") && fixedText.Contains("vertical_fixed_offset=0.25\n") && fixedText.Contains("vertical_focus_offset=0.25\n"), "a fixed focus area takes it too\n" + fixedText);
    Require(ConfigurationWriters.QuadViews(own with { QuadVerticalOffset = .8 }).Contains("vertical_focus_offset=0.5\n") && !ConfigurationWriters.QuadViews(own with { QuadVerticalOffset = double.NaN }).Contains("_offset", StringComparison.Ordinal), "never more than the layer takes");
    Require(!ConfigurationWriters.QuadViews(down with { QuadViewsLayerDirectory = @"C:qv" }).Contains("_offset", StringComparison.Ordinal) && !ProfileValidation.Validate(own with { QuadVerticalOffset = -.3, QuadViewsLayerDirectory = @"C:qv" }).Any(i => i.Code == "quad-offset-gaze"),
        "not with an alternative provider: without the bundled gaze export the pupil shift layer would take the moved focus centre for the gaze");
    // Range: the layer's -0.5 to 0.5.
    foreach (var ok in new[] { -.5, -.1, 0, .5 }) Require(!ProfileValidation.Validate(own with { QuadVerticalOffset = ok }).Any(i => i.Code == "quad-vertical-offset"), "allowed: " + ok);
    foreach (var bad in new[] { -.505, .51, 3, double.NaN, double.PositiveInfinity })
        Require(ProfileValidation.Validate(own with { QuadVerticalOffset = bad }).Any(i => i.Code == "quad-vertical-offset" && i.Severity == IssueSeverity.Error && i.Message == "Vertical offset: allowed range -100 to 100."), "refused: " + bad);
    // Beyond the fully sharp part of the focus area (half-height 0.34 less the 2 x 0.2 edge band: 0.204, Vertical offset 40.8) the point looked at loses detail.
    Require(Math.Abs(VrProfile.QuadSharpHalfHeight(own) - .204) < 1e-12 && Math.Abs(VrProfile.QuadSharpHalfHeight(own with { FoveaHeight = 1, QuadEdgeBlend = 0 }) - .891) < 1e-12);
    Require(!ProfileValidation.Validate(own with { QuadVerticalOffset = PimaxPlayUnits.StoredFromOffset(-40) }).Any(i => i.Code == "quad-offset-gaze"), "-40 keeps the gaze in full detail");
    var far = ProfileValidation.Validate(own with { QuadVerticalOffset = PimaxPlayUnits.StoredFromOffset(-41) }).Single(i => i.Code == "quad-offset-gaze");
    Require(far.Severity == IssueSeverity.Warning && far.Message == "Vertical offset -41 moves the focus area so far that the point you look at is no longer in full detail. With this Vertical FOV and Focus edge blending, stay within ±40.", far.Message);
    Require(ProfileValidation.Validate(own with { Gaze = GazeMode.Fixed, QuadVerticalOffset = .3 }).Single(i => i.Code == "quad-offset-gaze").Message.StartsWith("Vertical offset 60 moves the focus area so far that the middle of the view is no longer in full detail."), "a fixed focus area: the middle of the view");
    Require(!ProfileValidation.Validate(own with { QuadVerticalOffset = -.3, FoveaSource = FoveaSource.PimaxPlay }).Any(i => i.Code == "quad-offset-gaze")
        && !ProfileValidation.Validate(own with { QuadVerticalOffset = -.3, QuadViews = QuadProvider.PimaxNative }).Any(i => i.Code == "quad-offset-gaze"), "only where the offset is written");
    Require(!ProfileValidation.Validate(down).Any(i => i.Message.Contains("experimental", StringComparison.OrdinalIgnoreCase)), "no warning for using it");
    // One of the profile's own focus values: not written with Pimax Play's values, written when the profile's own are (Quad View Off in Pimax, or no Pimax Play settings). A Pimax preset has no offset either.
    var follows = down with { FoveaSource = FoveaSource.PimaxPlay };
    var custom = PimaxFovea.Resolve(follows, Make("pimax-offset/custom.json", PimaxJson(0, .33, .33, .33, .33).TrimEnd('}') + ",\"runtime_quadviews_vertical_focus_offset\":-0.05}"));
    Require(custom.Applies && custom.Pimax!.Play.VerticalOffset == -10 && custom.Profile.QuadVerticalOffset == 0 && !ConfigurationWriters.QuadViews(custom.Profile).Contains("_offset", StringComparison.Ordinal), "Pimax Play's values: no offset, Pimax Play's own is shown and not converted");
    var preset = PimaxFovea.Resolve(follows, Make("pimax-offset/preset.json", PimaxJson(0, .33, .33, .33, .33).TrimEnd('}') + ",\"runtime_quadviews_rendering_level\":-1}"));
    Require(PimaxFovea.Resolve(follows, Make("pimax-offset/balanced.json", PimaxJson(0, .33, .33, .33, .33).TrimEnd('}') + ",\"runtime_quadviews_rendering_level\":1}")).Profile.QuadVerticalOffset == 0, "a Pimax preset: its measured focus has no vertical offset");
    Require(preset.Pimax is { Preset: true } && preset.Profile.QuadVerticalOffset == -.1 && PimaxFovea.Resolve(follows, Path.Combine(root, "pimax-offset/none.json")).Profile.QuadVerticalOffset == -.1, "the profile's own values: its offset too");
    var writtenCustom = AppliedFovea.From(custom.Profile, "s");
    Require(writtenCustom.QuadVerticalOffset == 0 && AppliedFovea.From(preset.Profile, "s").QuadVerticalOffset == -.1 && PimaxFovea.SameFovea(custom.Profile, writtenCustom) && !PimaxFovea.SameFovea(custom.Profile with { QuadVerticalOffset = -.1 }, writtenCustom), "pimax-fovea.json records the offset written");
    Require(JsonData.Deserialize<AppliedFovea>("{\"stamp\":null,\"foveaWidth\":0.43,\"foveaHeight\":0.66,\"quadFocusScale\":1.125,\"peripheralScale\":0.198,\"quadEdgeBlend\":0.2}")!.QuadVerticalOffset == 0
        && JsonData.Deserialize<AppliedFovea>(JsonData.Serialize(AppliedFovea.From(preset.Profile, "s"))) == AppliedFovea.From(preset.Profile, "s"), "a pimax-fovea.json from before the setting wrote none");
    // profile.json and a preset file keep it.
    var json = JsonData.Serialize(down);
    Require(json.Contains("\"quadVerticalOffset\": -0.1") && JsonData.Deserialize<VrProfile>(json) == down, "profile.json round trip");
    var store = new PresetStore(Path.Combine(root, "offset-presets")); Directory.CreateDirectory(store.Root);
    File.WriteAllText(store.PathOf("Gauges"), json); File.WriteAllText(store.PathOf("Before"), "{\"quadViews\":\"QuadViewsFoveated\"}");
    Require(JsonData.Deserialize<VrProfile>(File.ReadAllText(store.PathOf("Gauges")))!.QuadVerticalOffset == -.1 && JsonData.Deserialize<VrProfile>(File.ReadAllText(store.PathOf("Before")))!.QuadVerticalOffset == 0, "a preset keeps it; an older preset has none");
    // Like the focus sizes it waits for the next launch: Quad Views reads these keys when DCS starts (dcsvr_live.h reloads the post-process keys only).
    Require(LiveSettings.Find("quadVerticalOffset") is null && LiveSettings.Find("foveaWidth") is null && LiveSettings.Find("foveaHeight") is null, "not a live setting, like Horizontal and Vertical FOV");
    Require(!LiveSettings.IsLiveKey(LiveSettings.QuadFile, "vertical_focus_offset", "-0.1", "0") && !LiveSettings.IsLiveKey(LiveSettings.QuadFile, "vertical_fixed_offset", "-0.1", "0") && !LiveSettings.IsLiveKey(LiveSettings.QuadFile, "vertical_focus_section", "0.4", "0.34"), "its keys are not written live");
    // Foveated frame generation takes the focus area from the two layers' fields of view: the offset changes nothing it is told.
    var fg = down with { FrameGen = FrameGeneration.Nvidia, FrameGenFoveated = true };
    Require(fg.UsesFoveatedFrameGen && ConfigurationWriters.QuadViews(fg).Contains("dcsvr_two_layers=2") && ConfigurationWriters.QuadViews(fg).Contains("vertical_focus_offset=-0.1\n") && !ProfileValidation.Validate(fg).Any(i => i.Code is "quad-vertical-offset" or "quad-offset-gaze"), "with foveated frame generation too");
});
Test("CPU Boost lists reject empty names and processes that start DCS", () =>
{
    var p = new VrProfile { CpuBoost = true };
    Require(!ProfileValidation.Validate(p).Any(i => i.Code.StartsWith("boost")), "Default Boost lists are valid");
    Require(ProfileValidation.Validate(p with { FreeVram = true, FreeVramApps = ["notepad", " "] }).Any(i => i.Code == "boost-app-name" && i.Severity == IssueSeverity.Error));
    foreach (var name in new[] { "steam", "Steam.exe", "explorer", "EpicGamesLauncher", "DCS", "DcsControl" })
        Require(ProfileValidation.Validate(p with { FreeVram = true, FreeVramApps = [name] }).Any(i => i.Code == "boost-launcher" && i.Severity == IssueSeverity.Error), name);
    Require(ProfileValidation.Validate(p with { BoostBackgroundApps = ["msedge", "explorer"] }).Any(i => i.Code == "boost-launcher"));
    Require(!ProfileValidation.Validate(p with { BoostBackgroundApps = ["explorer"], BoostMoveBackgroundApps = false }).Any(i => i.Code == "boost-launcher"), "An unused move list is not checked");
    Require(!ProfileValidation.Validate(p with { CpuBoost = false, BoostBackgroundApps = ["steam"] }).Any(i => i.Code.StartsWith("boost")), "Lists are checked only with Boost on");
    Require(ProfileValidation.Validate(p with { BoostDcsPriority = (BoostPriority)9 }).Any(i => i.Code == "boost-choice"));
    Require(ProfileValidation.Validate(new VrProfile { FoveaSource = (FoveaSource)7 }).Any(i => i.Code == "fovea-source"));
});
Test("Setup detection never infers the Pimax route from Pimax Play alone", () =>
{
    // Pimax Play also runs underneath Sboys, so it is not evidence of the route.
    var none = new DetectionSources { SteamVrServerLog = Path.Combine(root, "missing.txt"), PimaxPlaySettings = Path.Combine(root, "missing.json"), NeuralRuntimeFolders = [], ProcessRunning = name => name == "pi_server" };
    Require(SetupDetection.DetectActiveRoute(none).Route is null);
    var steamVrWithoutLine = none with { ProcessRunning = name => name is "vrserver" or "pi_server" };
    Require(SetupDetection.DetectActiveRoute(steamVrWithoutLine).Route is null);
    // A headset without a route of its own is told to pick Optimizations only: through SteamVR (Index), or with
    // another runtime active and nothing of the three routes running (Varjo). VDXR active without its Streamer is not "another".
    var index = none with { SteamVrServerLog = Make("route-other/vrserver.txt", "Wed Nov 19 2026 20:00:00.000 [Info] - Active HMD set to lighthouse.LHR-12345678\n"), ProcessRunning = name => name == "vrserver" };
    Require(SetupDetection.DetectActiveRoute(index) is { Route: null } i1 && i1.Summary.Contains("lighthouse") && i1.Summary.Contains("Optimizations only"), "SteamVR with an Index");
    var varjo = none with { ProcessRunning = _ => false, ActiveOpenXrRuntime = () => @"C:\Program Files\Varjo\varjo-openxr\VarjoOpenXR.json" };
    Require(SetupDetection.DetectActiveRoute(varjo) is { Route: null } v1 && v1.Summary.StartsWith("No running headset software was detected.", StringComparison.Ordinal) && v1.Summary.Contains("Your OpenXR runtime is Varjo:") && v1.Summary.Contains("Optimizations only"), "Varjo active");
    Require(!SetupDetection.DetectActiveRoute(varjo with { ActiveOpenXrRuntime = () => @"C:\VD\virtualdesktop-openxr.json" }).Summary.Contains("Optimizations only"), "VDXR without its Streamer");
    Require(!SetupDetection.DetectActiveRoute(varjo with { ActiveOpenXrRuntime = () => @"C:\Program Files\Pimax\Runtime\PiOpenXR_64.json" }).Summary.Contains("Optimizations only"), "Pimax's runtime is not another");
    var idle = none with { ProcessRunning = _ => false, ActiveOpenXrRuntime = () => null };
    var result = SetupDetection.Detect(new VrProfile(), new(), idle);
    Require(result.Active.Route is null && result.Detected.Count == 0 && result.Notes.Count > 0 && result.Profile == new VrProfile());
});
Test("Readiness blocks a profile whose route does not match the running headset", () =>
{
    var previous = Readiness.ActiveRouteProvider;
    try
    {
        Readiness.ActiveRouteProvider = () => new(RuntimeKind.SboysSteamVr, "SteamVR is running the headset through Sboys.", TrackingKind.Slam);
        var pimax = Readiness.Check(new VrProfile(), new(), new ControlService(root, Path.Combine(root, "route-mismatch/state")));
        Require(pimax.Checks.Single(c => c.Id == "route-mismatch").State == CheckState.Error);
        var sboys = Readiness.Check(new VrProfile { Runtime = RuntimeKind.SboysSteamVr }, new(), new ControlService(root, Path.Combine(root, "route-mismatch/state2")));
        Require(sboys.Checks.Single(c => c.Id == "route-mismatch").State == CheckState.Pass);
    }
    finally { Readiness.ActiveRouteProvider = previous; }
});
const string Vdxr = @"C:\Program Files\Virtual Desktop Streamer\OpenXR\virtualdesktop-openxr.json";
Test("Virtual Desktop route: found only while the Streamer runs with VDXR as the active OpenXR runtime", () =>
{
    var sources = new DetectionSources { SteamVrServerLog = Path.Combine(root, "missing.txt"), PimaxPlaySettings = Path.Combine(root, "missing.json"), NeuralRuntimeFolders = [],
        ProcessRunning = name => name == "VirtualDesktop.Streamer", ActiveOpenXrRuntime = () => Vdxr };
    var active = SetupDetection.DetectActiveRoute(sources);
    Require(active.Route == RuntimeKind.VirtualDesktop && SetupDetection.RouteName(RuntimeKind.VirtualDesktop).StartsWith("Quest 3 VD"), "Streamer + VDXR");
    Require(SetupDetection.DetectActiveRoute(sources with { ActiveOpenXrRuntime = () => @"C:\Program Files\Pimax\Runtime\PiOpenXR_64.json" }).Route is null, "Streamer with another runtime active");
    Require(SetupDetection.DetectActiveRoute(sources with { ActiveOpenXrRuntime = () => null }).Route is null, "no active runtime");
    Require(SetupDetection.DetectActiveRoute(sources with { ProcessRunning = _ => false }).Route is null, "VDXR active but the Streamer not running");
    Require(WindowsInventory.IsVirtualDesktopRuntime(Vdxr) && WindowsInventory.IsVirtualDesktopRuntime(Vdxr.ToUpperInvariant()) && !WindowsInventory.IsVirtualDesktopRuntime(null)
        && !WindowsInventory.IsVirtualDesktopRuntime(@"C:\Program Files (x86)\Steam\steamapps\common\SteamVR\steamxr_win64.json"), "VDXR is known by its manifest's file name");
    var inventory = new InventorySnapshot { VirtualDesktopRuntime = Vdxr, PimaxRuntime = @"C:\pimax.json", SteamVrRuntime = @"C:\steam.json" };
    Require(HeadsetRoute.Manifest(new VrProfile { Runtime = RuntimeKind.VirtualDesktop }, inventory) == Vdxr && HeadsetRoute.Manifest(new VrProfile(), inventory) == @"C:\pimax.json", "DCS is pointed at VDXR");
});
Test("Virtual Desktop route: fixed focus, own focus values, no Pimax-only parts", () =>
{
    var vd = new VrProfile { Runtime = RuntimeKind.VirtualDesktop, QuadViews = QuadProvider.PimaxNative, Gaze = GazeMode.EyeTracked, FoveaSource = FoveaSource.PimaxPlay, PauseTobiiDesktop = true };
    Require(ProfileValidation.Validate(vd).Any(i => i.Code == "vd-gaze" && i.Severity == IssueSeverity.Error) && ProfileValidation.Validate(vd).Any(i => i.Code == "quad-runtime"), "raw profile errors");
    var resolved = ProfileValidation.ResolveFeatures(vd);
    Require(resolved is { QuadViews: QuadProvider.QuadViewsFoveated, Gaze: GazeMode.Fixed, FoveaSource: FoveaSource.Profile }, "ResolveFeatures settles it");
    Require(!ProfileValidation.Validate(resolved).Any(i => i.Code is "vd-gaze" or "quad-runtime"), "the settled profile has no route errors");
    Require(!PimaxFovea.UsesPimaxPlay(vd with { QuadViews = QuadProvider.QuadViewsFoveated }) && !PimaxFovea.Resolve(vd with { QuadViews = QuadProvider.QuadViewsFoveated }).Applies, "Pimax Play is never read");
    Require(!vd.UsesTobiiPause && (vd with { Runtime = RuntimeKind.Pimax }).UsesTobiiPause, "the desktop Tobii pause is Pimax-only");
    Require(HeadsetRefresh.Detect(RuntimeKind.VirtualDesktop) is null, "the refresh rate is the profile's");
    var quest = HeadsetRoute.WithQuest3Focus(new VrProfile());
    Require(quest is { Gaze: GazeMode.Fixed, FoveaSource: FoveaSource.Profile, FoveaWidth: .55, FoveaHeight: .75, PeripheralScale: .40, QuadFocusScale: 1.0, QuadEdgeBlend: .2 }, "Quest 3 starting values");
    var preset = ProfilePresets.All.Single(p => p.Id == "vd-quadviews");
    Require(preset.Runtime == RuntimeKind.VirtualDesktop && preset == HeadsetRoute.WithQuest3Focus(preset) && ProfileValidation.ResolveFeatures(preset) == preset, "the preset uses them and is already settled");
    Require(!ProfileValidation.Validate(preset).Any(i => i.Severity == IssueSeverity.Error), "the preset validates");
    // The runtime must be on this PC (or the profile names its own file).
    Require(ProfileValidation.Validate(preset, new InventorySnapshot()).Any(i => i.Code == "vd-not-found" && i.Severity == IssueSeverity.Error), "VDXR missing");
    Require(!ProfileValidation.Validate(preset, new InventorySnapshot { VirtualDesktopRuntime = Vdxr }).Any(i => i.Code == "vd-not-found"), "VDXR found");
    Require(!ProfileValidation.Validate(preset with { Desktop = true }, new InventorySnapshot()).Any(i => i.Code == "vd-not-found"), "Optimizations only needs no headset");
    // DLSS 5 is the same OpenXR path as on the other routes: available on VD too, with the focus adapter under Quad Views.
    Require(ProfileValidation.ResolveFeatures(preset with { NeuralRendering = true }) is { NeuralRendering: true, QuadFocusAdapter: true }, "VD keeps DLSS 5");
    Require(!ProfileValidation.Validate(ProfileValidation.ResolveFeatures(preset with { NeuralRendering = true })).Any(i => i.Code.StartsWith("vd-", StringComparison.Ordinal)), "no VD error for DLSS 5");
    // Pupil shift needs eye tracking, which VD never has (fixed focus).
    Require(!ProfileValidation.ResolveFeatures(preset with { PupilShift = true }).UsesPupilShift, "no pupil shift on VD");
    // Quest 3 refresh: 72-120 Hz on VD (144 from another headset is refused); other routes and Optimizations only keep 50-240.
    Require(ProfileValidation.Validate(preset with { HeadsetRefreshHz = 144 }).Any(i => i.Code == "vd-refresh" && i.Severity == IssueSeverity.Error), "144 Hz refused on VD");
    Require(new[] { 72.0, 80, 90, 120 }.All(hz => !ProfileValidation.Validate(preset with { HeadsetRefreshHz = hz }).Any(i => i.Code == "vd-refresh")), "Quest 3 rates accepted");
    Require(new[] { 100.0, 85, 72.5 }.All(hz => ProfileValidation.Validate(preset with { HeadsetRefreshHz = hz }).Any(i => i.Code == "vd-refresh")), "rates between them refused");
    Require(!ProfileValidation.Validate(preset with { HeadsetRefreshHz = 144, Desktop = true }).Any(i => i.Code == "vd-refresh"), "Optimizations only ignores the refresh rate");
    Require(!ProfileValidation.Validate(new VrProfile { HeadsetRefreshHz = 144 }).Any(i => i.Code == "vd-refresh"), "Pimax keeps 144 Hz");
    // Frame generation checks name the VD app and its own reprojection (SSW), not Pimax Play / SteamVR.
    var vdFg = FramePacing.Checks(preset with { FrameGen = FrameGeneration.Nvidia }, new InventorySnapshot());
    Require(vdFg.Single(c => c.Id == "refresh-rate").Detail.Contains("in the Virtual Desktop app") && !vdFg.Single(c => c.Id == "refresh-rate").Detail.Contains("Pimax"), "VD refresh check names the VD app");
    Require(vdFg.Single(c => c.Id == "runtime-reprojection").Detail.Contains("Synchronous Spacewarp (SSW)") && !vdFg.Single(c => c.Id == "runtime-reprojection").Detail.Contains("Pimax"), "VD reprojection check names SSW");
    Require(FramePacing.Checks(new VrProfile { FrameGen = FrameGeneration.Nvidia }, new InventorySnapshot()).Single(c => c.Id == "runtime-reprojection").Detail.Contains("Smart Smoothing"), "Pimax wording unchanged");
});
Test("Virtual Desktop route: readiness checks and Detect my setup", () =>
{
    var previous = Readiness.ActiveRouteProvider;
    try
    {
        var preset = ProfilePresets.All.Single(p => p.Id == "vd-quadviews");
        Readiness.ActiveRouteProvider = () => new(null, "No headset route is running.", TrackingKind.Unknown);
        var idle = Readiness.Check(preset, new() { VirtualDesktopRuntime = Vdxr }, new ControlService(root, Path.Combine(root, "vd-route/state")));
        Require(idle.Checks.Single(c => c.Id == "virtual-desktop") is { State: CheckState.Warning, Guide: "virtualdesktop" }, "not streaming yet: a warning with VD's guide");
        Readiness.ActiveRouteProvider = () => new(RuntimeKind.VirtualDesktop, "Virtual Desktop is running and VDXR is the active OpenXR runtime.", TrackingKind.Unknown);
        var streaming = Readiness.Check(preset, new() { VirtualDesktopRuntime = Vdxr }, new ControlService(root, Path.Combine(root, "vd-route/state2")));
        Require(streaming.Checks.Single(c => c.Id == "route-mismatch").State == CheckState.Pass && streaming.Checks.All(c => c.Id != "virtual-desktop"), "streaming: the route matches");
        var pimax = Readiness.Check(new VrProfile(), new(), new ControlService(root, Path.Combine(root, "vd-route/state3")));
        Require(pimax.Checks.Single(c => c.Id == "route-mismatch") is { State: CheckState.Error } m && m.Detail.Contains("the Pimax runtime"), "a Pimax profile while VD streams is blocked");
    }
    finally { Readiness.ActiveRouteProvider = previous; }
    // Detect my setup with VD streaming: the route is VD and Pimax Play's values (present on this fixture) are not used.
    var pimaxPlay = Make("vd-detect/global.json", PimaxJson(1, .66, .20, .66, .66));
    var sources = new DetectionSources { SteamVrServerLog = Path.Combine(root, "missing.txt"), PimaxPlaySettings = pimaxPlay, NeuralRuntimeFolders = [],
        ProcessRunning = name => name is "VirtualDesktop.Streamer", ActiveOpenXrRuntime = () => Vdxr };
    var detected = SetupDetection.Detect(new VrProfile { QuadViews = QuadProvider.QuadViewsFoveated }, new InventorySnapshot { VirtualDesktopRuntime = Vdxr }, sources).Profile;
    Require(detected.Runtime == RuntimeKind.VirtualDesktop && detected == HeadsetRoute.WithQuest3Focus(detected), "Quest 3 values, not Pimax Play's: " + detected.FoveaWidth + " x " + detected.FoveaHeight);
    // Pimax Play running beside VD: either headset may be in use, nothing is picked (the profile keeps its route).
    var both = SetupDetection.Detect(new VrProfile { QuadViews = QuadProvider.QuadViewsFoveated }, new InventorySnapshot { VirtualDesktopRuntime = Vdxr },
        sources with { ProcessRunning = name => name is "VirtualDesktop.Streamer" or "pi_server" });
    Require(both.Active.Route is null && both.Profile.Runtime == RuntimeKind.Pimax && both.Notes.Any(n => n.Contains("both running")), "VD and Pimax Play both running: ambiguous");
    // The refresh rate of another headset (144 Hz) moves to the nearest Quest 3 rate, so the detected profile validates.
    var fromPimax = SetupDetection.Detect(new VrProfile { QuadViews = QuadProvider.QuadViewsFoveated, HeadsetRefreshHz = 144 }, new InventorySnapshot { VirtualDesktopRuntime = Vdxr }, sources);
    Require(fromPimax.Profile.HeadsetRefreshHz == 120 && fromPimax.Detected.Any(d => d.Field == "headsetRefreshHz") && !ProfileValidation.Validate(fromPimax.Profile).Any(i => i.Code == "vd-refresh"), "144 Hz snapped to 120 Hz");
    Require(HeadsetRoute.NearestQuest3RefreshHz(85) == 80 && HeadsetRoute.NearestQuest3RefreshHz(60) == 72 && HeadsetRoute.NearestQuest3RefreshHz(100) == 90 && HeadsetRoute.NearestQuest3RefreshHz(90) == 90, "nearest Quest 3 rate (lower on a tie)");
    // Detecting again on a VD profile keeps the focus tuned in the headset; only the route change sets the starting values.
    var tuned = detected with { FoveaWidth = .62, FoveaHeight = .8, PeripheralScale = .35, HeadsetRefreshHz = 90 };
    var again = SetupDetection.Detect(tuned, new InventorySnapshot { VirtualDesktopRuntime = Vdxr }, sources).Profile;
    Require(again is { FoveaWidth: .62, FoveaHeight: .8, PeripheralScale: .35, HeadsetRefreshHz: 90, Gaze: GazeMode.Fixed }, "a tuned VD focus survives Detect: " + again.FoveaWidth + " x " + again.FoveaHeight);
});
Test("Cheeky package never extracts the version.dll fallback loader", () =>
{
    Require(PackageCatalog.Get("cheeky").ExcludedEntries!.Contains("version.dll"));
    var z = Zip("excluded.zip", ("dxgi.dll", "a"), ("version.dll", "b"), ("CheekyFoveatedDLSS/x.dll", "c"));
    var d = Path.Combine(root, "excluded"); ComponentCache.ExtractZip(z, d, ["version.dll"]);
    Require(File.Exists(Path.Combine(d, "dxgi.dll")) && !File.Exists(Path.Combine(d, "version.dll")) && File.Exists(Path.Combine(d, "CheekyFoveatedDLSS/x.dll")));
});
Test("SteamVR route is found even when its HMD line is older than the log tail", () =>
{
    var log = Path.Combine(root, "long-vrserver.txt");
    File.WriteAllText(log, "start [Info] - Active HMD set to CustomHeadsetOpenVR.PimaxSlamCustomHMD\n" + string.Concat(Enumerable.Repeat("[Info] - frame timing filler line for a long session\n", 20000)));
    var sources = new DetectionSources { SteamVrServerLog = log, ProcessRunning = name => name == "vrserver" };
    Require(SetupDetection.DetectActiveRoute(sources).Route == RuntimeKind.SboysSteamVr && new FileInfo(log).Length > 600 * 1024);
});
Test("Sboys versions newer than 1.3.0 pass, betas do not", () =>
{
    InventorySnapshot With(string version) => new() { Drivers = [new("CustomHeadsetOpenVR", root, true, false, version)] };
    var service = new ControlService(root, Path.Combine(root, "sboys-versions/state"));
    var p = new VrProfile { Runtime = RuntimeKind.SboysSteamVr };
    Require(Readiness.Check(p, With("1.4.0"), service).Checks.Single(c => c.Id == "sboys-version").State == CheckState.Pass);
    Require(Readiness.Check(p, With("1.3.0-beta.2"), service).Checks.Single(c => c.Id == "sboys-version").State == CheckState.Error);
});
Test("INI journals with unqualified keys from earlier builds still match", () =>
{
    var text = "[CheekyFoveatedDLSS]\nEnabled=1\nNrIntensity=0.349999994\n";
    Require(IniFile.Matches(text, new Dictionary<string, string> { ["Enabled"] = "1", ["NrIntensity"] = "0.35" }));
    Require(!IniFile.Matches(text, new Dictionary<string, string> { ["Enabled"] = "0" }));
    Require(!IniFile.Matches("[A]\nX=1\n[B]\nX=1\n", new Dictionary<string, string> { ["X"] = "1" })); // ambiguous name
});
Test("Application update and uninstall tolerate an owned file removed by antivirus", () =>
{
    var destination = Path.Combine(root, "av-install");
    var first = ReleaseFixture("av-first", "1.0.0", "first");
    File.WriteAllText(Path.Combine(first, "extra.dll"), "quarantined later");
    var manifest = JsonData.Deserialize<ReleaseManifest>(File.ReadAllText(Path.Combine(first, "release-manifest.json")));
    var files = manifest.Files.Append(new ReleaseFile("extra.dll", Hashing.FileSha256(Path.Combine(first, "extra.dll")), new FileInfo(Path.Combine(first, "extra.dll")).Length)).ToList();
    AtomicFile.WriteText(Path.Combine(first, "release-manifest.json"), JsonData.Serialize(manifest with { Files = files }));
    var installer = new ApplicationInstaller(destination);
    installer.Install(first);
    File.Delete(Path.Combine(destination, "extra.dll")); // what Defender does with a quarantined file
    File.Delete(Path.Combine(destination, "app.bin"));    // a missing file that the next version ships again
    installer.Install(ReleaseFixture("av-second", "1.0.1", "second"));
    Require(File.ReadAllText(Path.Combine(destination, "app.bin")) == "second" && !File.Exists(Path.Combine(destination, "extra.dll")));
    Require(installer.Uninstall().Complete && !File.Exists(Path.Combine(destination, "app.bin")));
});

// --- CPU Boost: topology parsing, plan building, restore bookkeeping and CLI parsing (no real processes) ---
const string Ryzen9800X3DCpuInfo =
    "CPU cores: 8, threads: 16\nCPU: AMD Ryzen 7 9800X3D 8-Core Processor\n" +
    "logical cores with performance class 6: {4, 5, 6, 7}\nlogical cores with performance class 5: {8, 9}\n" +
    "logical cores with performance class 4: {2, 3}\nlogical cores with performance class 3: {10, 11}\n" +
    "logical cores with performance class 2: {0, 1}\nlogical cores with performance class 1: {12, 13}\n" +
    "logical cores with performance class 0: {14, 15}\ncommon cores: {10, 11, 0, 1, 12, 13, 14, 15}\n" +
    "render cores: {4, 5, 6, 7, 8, 9, 2, 3}\nIO cores: {}\nunavailable cores: {}\n";
Test("Topology parses the 9800X3D CPPC block", () =>
{
    var topo = CpuTopology.ParseDcsLog(Ryzen9800X3DCpuInfo);
    Require(topo is not null && topo.Source == CoreRankingSource.DcsLog && topo.HasRanking);
    Require(topo!.LogicalCount == 16);
    Require(topo.RenderCores.SequenceEqual(new[] { 4, 5, 6, 7, 8, 9, 2, 3 }));
    Require(topo.VrRuntimeCores.SequenceEqual(new[] { 10, 11, 0, 1, 12, 13, 14, 15 }));
    Require(topo.BackgroundCores.SequenceEqual(new[] { 14, 15 })); // lowest performance class, at least two, never all
});
Test("Topology yields no ranking for a homogeneous CPU", () =>
{
    Require(CpuTopology.ParseDcsLog("logical cores with performance class 0: {0, 1, 2, 3}\nrender cores: {0, 1, 2, 3}\ncommon cores: {}") is null);
    Require(CpuTopology.ParseDcsLog("no cpu information here") is null);
});
Test("Topology Detect never throws and reports a logical count", () => { var t = CpuTopology.Detect(); Require(t is not null && t.LogicalCount > 0); });
var boostTopo = CpuTopology.ParseDcsLog(Ryzen9800X3DCpuInfo)!;
BoostSnapshot BoostFixture() => new(new List<BoostProcessFact>
{
    new(100, "DCS", 50, true),
    new(50, "msedge", 1, true),      // the only msedge is an ancestor of DCS
    new(1, "explorer", 0, true),
    new(200, "pi_server", 1, false), // a service under another account -> needs administrator
    new(300, "PimaxClient", 1, true),
}, DcsPid: 100);
Test("Boost plan lists Pimax services, DCS and admin need, and excludes an ancestor background app", () =>
{
    var plan = BoostPlanner.Compose(new VrProfile { CpuBoost = true }, boostTopo, BoostFixture());
    Require(plan.Source == CoreRankingSource.DcsLog && plan.RenderCores.SequenceEqual(boostTopo.RenderCores));
    var dcs = plan.Processes.Single(p => p.Category == "DCS");
    Require(dcs is { Running: true, NeedsAdministrator: false } && dcs.Action.Contains("all 16 CPUs"));
    var pi = plan.Processes.Single(p => p.Name == "pi_server");
    Require(pi is { Category: "VR runtime", Running: true, NeedsAdministrator: true });
    Require(plan.Processes.Single(p => p.Name == "PimaxClient").Running);
    Require(plan.Processes.Single(p => p.Name == "msedge") is { Category: "Background", Running: false });
    Require(plan.Notes.Any(n => n.Contains("Skipped background app msedge")));
    // The prefetch fix is an engine optimization now, no longer part of what CPU Boost does.
    Require(plan.Notes.All(n => !n.Contains("refetch", StringComparison.Ordinal)));
});
Test("Boost plan never moves Virtual Desktop's streamer or service on the Quest 3 VD route, even when listed", () =>
{
    var fixture = BoostFixture() with { Processes = [.. BoostFixture().Processes, new(400, "VirtualDesktop.Streamer", 1, true), new(401, "VirtualDesktop.Service", 1, true)] };
    var vd = HeadsetRoute.WithQuest3Focus(new VrProfile { CpuBoost = true, Runtime = RuntimeKind.VirtualDesktop, QuadViews = QuadProvider.QuadViewsFoveated, BoostMoveBackgroundApps = true, BoostBackgroundApps = ["VirtualDesktop.*"] });
    var plan = BoostPlanner.Compose(vd, boostTopo, fixture);
    Require(!plan.Processes.Any(p => p.Name.StartsWith("VirtualDesktop", StringComparison.Ordinal) && p.Running) && !plan.Processes.Any(p => p.Category == "VR runtime"), "nothing of VD is moved");
    Require(plan.Notes.Any(n => n.Contains("Quest 3 VD route")), "the plan says so");
    Require(BoostPlanner.IsProtectedName("VirtualDesktop.Streamer.exe", vd) && !BoostPlanner.IsProtectedName("VirtualDesktop.Streamer", vd with { Runtime = RuntimeKind.Pimax }), "protected on this route only");
    Require(ProfileValidation.Validate(vd).Any(i => i.Code == "boost-vd-stream" && i.Severity == IssueSeverity.Error), "validation refuses the listing");
    Require(!ProfileValidation.Validate(vd with { Runtime = RuntimeKind.Pimax }).Any(i => i.Code == "boost-vd-stream"), "other routes may list it");
});
Test("Boost plan leaves SteamVR compositor untouched on the Sboys route", () =>
{
    var plan = BoostPlanner.Compose(new VrProfile { CpuBoost = true, Runtime = RuntimeKind.SboysSteamVr, QuadViews = QuadProvider.None }, boostTopo, BoostFixture());
    Require(!plan.Processes.Any(p => p.Category == "VR runtime"));
    Require(plan.Notes.Any(n => n.Contains("SteamVR route")));
});
Test("Boost plan with no ranking only touches DCS priority", () =>
{
    var plan = BoostPlanner.Compose(new VrProfile { CpuBoost = true }, CpuTopology.None("homogeneous fixture"), BoostFixture());
    Require(plan.Source == CoreRankingSource.None);
    Require(!plan.Processes.Any(p => p.Category is "VR runtime" or "Background"));
    Require(plan.Processes.Any(p => p.Category == "DCS"));
    Require(plan.Notes.Any(n => n.Contains("No CPU core ranking")));
});
Test("Boost plan ancestor walk collects the DCS parent chain", () =>
{
    var snap = new BoostSnapshot(new List<BoostProcessFact> { new(100, "DCS", 50, true), new(50, "steam", 1, true), new(1, "explorer", 0, true) }, 100);
    var ancestors = BoostPlanner.AncestorPids(snap);
    Require(ancestors.SetEquals(new[] { 50, 1 }) && !ancestors.Contains(100));
});
Test("Boost ledger records once, normalizes inherited masks, and matches by identity", () =>
{
    var ledger = new BoostLedger();
    ulong all = 0xFFFF, vr = 0xFC00, bg = 0xF000; var ours = new[] { vr, bg };
    Require(ledger.TryRecord(10, "msedge", 123, all, "Normal", bg, "BelowNormal", all, ours, out var c1));
    Require(c1.OriginalAffinity == all && c1.OriginalPriority == "Normal" && c1.AppliedAffinity == bg);
    Require(!ledger.TryRecord(10, "msedge", 123, bg, "BelowNormal", bg, "BelowNormal", all, ours, out _));
    Require(ledger.Changes.Count == 1);
    Require(ledger.TryRecord(20, "child", 5, bg, "BelowNormal", bg, "BelowNormal", all, ours, out var c2));
    Require(c2.OriginalAffinity == all && c2.OriginalPriority == "Normal"); // inherited our mask -> real original is all CPUs
    Require(BoostLedger.SameProcess(c1, "msedge", 123) && !BoostLedger.SameProcess(c1, "msedge", 999) && !BoostLedger.SameProcess(c1, "other", 123));
});
Test("Boost CLI arguments parse and reject bad input", () =>
{
    var a = BoostArguments.Parse(new[] { "--profile", "p.json", "--dcs-pid", "42", "--state", "s" });
    Require(a is { ProfilePath: "p.json", DcsPid: 42, StateRoot: "s", Error: null, Help: false });
    Require(BoostArguments.Parse(new[] { "--dcs-pid", "x" }).Error is not null);
    Require(BoostArguments.Parse(new[] { "--dcs-pid", "-3" }).Error is not null);
    Require(BoostArguments.Parse(new[] { "--profile" }).Error is not null);
    Require(BoostArguments.Parse(new[] { "--bogus" }).Error is not null);
    Require(BoostArguments.Parse(new[] { "--help" }).Help);
    Require(BoostArguments.Parse(Array.Empty<string>()) is { Error: null, Help: false, ProfilePath: null, DcsPid: null });
    Require(BoostArguments.Parse(new[] { "--dcs-exe", @"C:\DCS\bin\DCS.exe", "--dcs-log", @"C:\SG\DCS\Logs\dcs.log" }) is { DcsExecutable: @"C:\DCS\bin\DCS.exe", DcsLog: @"C:\SG\DCS\Logs\dcs.log", Error: null });
    Require(BoostArguments.Parse(new[] { "--dcs-exe" }).Error is not null && BoostArguments.Parse(new[] { "--dcs-log" }).Error is not null);
});
Test("Boost name matching honours * and ? anywhere, case-insensitively, with optional .exe", () =>
{
    Require(BoostPlanner.MatchesProcessName("platform_runtime_*_service", "platform_runtime_VR4_service"));
    Require(BoostPlanner.MatchesProcessName("platform_runtime_*_service", "Platform_Runtime_x_Service.exe"));
    Require(!BoostPlanner.MatchesProcessName("platform_runtime_*_service", "platform_runtime_VR4_service_helper"));
    Require(BoostPlanner.MatchesProcessName("pi_?erver", "pi_server") && !BoostPlanner.MatchesProcessName("pi_?erver", "pi_serverx"));
    Require(BoostPlanner.MatchesProcessName("msedge.exe", "MSEDGE") && BoostPlanner.MatchesProcessName("msedge", "msedge.exe"));
    Require(BoostPlanner.MatchesProcessName("*edge*", "msedgewebview2") && BoostPlanner.MatchesProcessName("ms*", "ms"));
    Require(!BoostPlanner.MatchesProcessName("msedge", "msedgewebview2") && !BoostPlanner.MatchesProcessName("chrome", "chrom"));
    Require(BoostPlanner.MatchesProcessName("*", "anything") && BoostPlanner.MatchesProcessName("D*", "DCS"));
});
Test("Boost plan resolves a mid-pattern wildcard and never picks DCS or protected processes", () =>
{
    var snap = new BoostSnapshot(new List<BoostProcessFact>
    {
        new(100, "DCS", 50, true), new(50, "steam", 1, true), new(1, "explorer", 0, true),
        new(400, "platform_runtime_VR4_service", 1, true), new(500, "DcsVr.Cli", 1, true), new(600, "audiodg", 1, true),
    }, 100);
    var plan = BoostPlanner.Compose(new VrProfile { CpuBoost = true, BoostBackgroundApps = ["D*", "a*"] }, boostTopo, snap);
    Require(plan.Processes.Single(p => p.Name == "platform_runtime_*_service").Running, "mid-pattern wildcard matched");
    Require(plan.Processes.Single(p => p.Name == "D*") is { Running: false }, "D* never resolves to DCS or the helper");
    Require(plan.Processes.Single(p => p.Name == "a*") is { Running: false }, "a* never resolves to audiodg");
    Require(plan.Notes.Any(n => n.Contains("Skipped background app D*")));
});
Test("Boost validation refuses patterns that match protected processes or every process, and warns on High", () =>
{
    var p = new VrProfile { CpuBoost = true };
    foreach (var pattern in new[] { "D*", "s*", "*team", "DCS_upd?ter", "audiodg", "DcsVr.Cli", "csrss.exe", "svc*", "*e*" })
        Require(ProfileValidation.Validate(p with { BoostBackgroundApps = [pattern] }).Any(i => i.Code == "boost-launcher" && i.Severity == IssueSeverity.Error), pattern);
    foreach (var pattern in new[] { "*", "**", "*.exe", "?*", "???" })
        Require(ProfileValidation.Validate(p with { FreeVram = true, FreeVramApps = [pattern] }).Any(i => i.Code == "boost-app-wildcard" && i.Severity == IssueSeverity.Error), pattern);
    foreach (var pattern in new[] { "msedge*", "platform_runtime_*_service", "Spot?fy", "ms-teams" })
        Require(!ProfileValidation.Validate(p with { BoostBackgroundApps = [pattern], FreeVram = true, FreeVramApps = [pattern] }).Any(i => i.Severity == IssueSeverity.Error && i.Code.StartsWith("boost")), pattern);
    var high = ProfileValidation.Validate(p with { BoostDcsPriority = BoostPriority.High });
    Require(high.Any(i => i is { Code: "boost-high-priority", Severity: IssueSeverity.Warning } && i.Message.Contains("compositor")));
    Require(!high.Any(i => i.Code.StartsWith("boost") && i.Severity == IssueSeverity.Error));
    Require(!ProfileValidation.Validate(p).Any(i => i.Code == "boost-high-priority"));
});
Test("Boost ledger keys by PID and start time and re-records a recycled PID", () =>
{
    var ledger = new BoostLedger();
    ulong all = 0xFFFF, bg = 0xC000; var ours = new[] { 0x0F00UL, bg };
    Require(ledger.TryRecord(10, "msedge", 100, all, "Normal", bg, "BelowNormal", all, ours, out _) && ledger.Contains(10, 100));
    Require(!ledger.TryRecord(10, "msedge", 100, bg, "BelowNormal", bg, "BelowNormal", all, ours, out _));
    Require(ledger.TryRecord(10, "chrome", 200, 0x00FF, "High", bg, "BelowNormal", all, ours, out var recycled), "a new process with the same PID is recorded");
    Require(recycled is { Name: "chrome", StartTicks: 200, OriginalAffinity: 0x00FF, OriginalPriority: "High" });
    Require(ledger.Changes.Count == 1 && !ledger.Contains(10, 100) && ledger.Contains(10, 200));
});
Test("Boost attach follows the Steam self-restart and never picks a young or foreign DCS", () =>
{
    var now = new DateTime(2026, 10, 4, 12, 0, 0);
    var min = TimeSpan.FromSeconds(20);
    const string exe = @"C:\Games\DCS World\bin\DCS.exe";
    var first = new DcsCandidate(111, now.AddSeconds(-5), exe);
    var restarted = new DcsCandidate(222, now.AddSeconds(-30), exe);
    var foreign = new DcsCandidate(333, now.AddMinutes(-10), @"D:\Other\bin\DCS.exe");
    Require(BoostAttach.Choose([first], 111, exe, min, now) is null, "the hinted DCS is too young");
    Require(BoostAttach.Choose([first with { StartTime = now.AddSeconds(-25) }], 111, exe, min, now) == 111);
    Require(BoostAttach.Choose([restarted], 111, exe, min, now) == 222, "hint exited: the restarted DCS from the same executable");
    Require(BoostAttach.Choose([restarted with { StartTime = now.AddSeconds(-3) }], 111, exe, min, now) is null, "the restarted DCS must also run long enough");
    Require(BoostAttach.Choose([foreign], 111, exe, min, now) is null, "another installation is never chosen");
    Require(BoostAttach.Choose([foreign with { ImagePath = null }], 111, exe, min, now) is null, "an unreadable path is not trusted");
    Require(BoostAttach.Choose([foreign, restarted], 222, exe, min, now) == 222, "a live hint wins");
    Require(BoostAttach.Choose([foreign], null, null, min, now) == 333, "no hint and no executable: any DCS");
    Require(BoostAttach.Choose([], 111, exe, min, now) is null);
});
Test("Boost topology is limited to the system mask and skips affinity with several processor groups", () =>
{
    var multi = CpuTopology.LimitToSystem(boostTopo, processorGroups: 2, systemMask: ulong.MaxValue, processorCount: 128);
    Require(!multi.HasRanking && multi.Source == CoreRankingSource.None && multi.Description.Contains("processor groups") && multi.LogicalCount == 128);
    Require(!CpuTopology.LimitToSystem(boostTopo, 1, 0, 72).HasRanking, "more than 64 logical CPUs");
    var plan = BoostPlanner.Compose(new VrProfile { CpuBoost = true }, multi, BoostFixture());
    Require(plan.Notes.Any(n => n.Contains("processor groups")) && !plan.Processes.Any(p => p.Category is "VR runtime" or "Background"));
    Require(plan.Processes.Single(p => p.Category == "DCS").Action.Contains("affinity unchanged"));
    var exact = CpuTopology.LimitToSystem(boostTopo, 1, 0xFFFF, 16);
    Require(exact.HasRanking && exact.AllCpusMask == 0xFFFF && exact.LogicalCount == 16 && exact.BackgroundCores.SequenceEqual(new[] { 14, 15 }));
    var partial = CpuTopology.LimitToSystem(boostTopo, 1, 0x3FFF, 14); // CPUs 14 and 15 unavailable to this PC
    Require(!partial.HasRanking && partial.AllCpusMask == 0x3FFF, "background cores outside the system mask give no ranking");
    var trimmed = CpuTopology.LimitToSystem(boostTopo, 1, 0xFFF3, 14); // render CPUs 2 and 3 unavailable
    Require(trimmed.HasRanking && !trimmed.RenderCores.Contains(2) && !trimmed.RenderCores.Contains(3) && trimmed.RenderCores.Contains(4) && trimmed.LogicalCount == 14);
});
Test("Boost reads dcs.log while DCS holds it open for writing, and only its head", () =>
{
    var log = PathPolicy.UnderRoot(root, "boost-log/Logs/dcs.log"); Directory.CreateDirectory(Path.GetDirectoryName(log)!);
    using (var writer = new FileStream(log, FileMode.Create, FileAccess.Write, FileShare.Read))
    {
        var bytes = Encoding.UTF8.GetBytes(Ryzen9800X3DCpuInfo + new string('x', 100_000)); writer.Write(bytes); writer.Flush();
        Throws<IOException>(() => File.ReadAllText(log)); // the old read: sharing violation while DCS writes
        var head = CpuTopology.ReadLogHead(log);
        Require(head.Length == CpuTopology.LogHeadBytes && head.StartsWith("CPU cores: 8"));
        var detected = CpuTopology.Detect(log);
        Require(detected.Source == CoreRankingSource.DcsLog || Environment.ProcessorCount < 16 || Environment.ProcessorCount > 64, detected.Description);
    }
    Require(BoostRuntime.DcsLogFromOptions(@"C:\Users\x\Saved Games\DCS.openbeta\Config\options.lua") == @"C:\Users\x\Saved Games\DCS.openbeta\Logs\dcs.log");
    Require(BoostRuntime.DcsLogFromOptions(null) is null);
});
Test("DCS-running guard compares canonical paths through junctions, Saved Games and the managed folder", () =>
{
    var install = PathPolicy.UnderRoot(root, "guard/install/DCS World"); Directory.CreateDirectory(Path.Combine(install, "bin"));
    var link = PathPolicy.UnderRoot(root, "guard/linked-dcs");
    using (var mklink = Process.Start(new ProcessStartInfo("cmd.exe") { ArgumentList = { "/c", "mklink", "/J", link, install }, UseShellExecute = false, CreateNoWindow = true, RedirectStandardOutput = true })!)
    { mklink.StandardOutput.ReadToEnd(); mklink.WaitForExit(); }
    var savedGames = PathPolicy.UnderRoot(root, "guard/Saved Games"); var managed = PathPolicy.UnderRoot(root, "guard/state/managed");
    Directory.CreateDirectory(Path.Combine(savedGames, "DCS.openbeta", "Config")); Directory.CreateDirectory(managed);
    var sg = new[] { savedGames };
    Require(Directory.Exists(Path.Combine(link, "bin")), "junction created");
    Require(ControlService.UsedByRunningDcs(Path.Combine(link, "bin", "dxgi.dll"), install, sg, managed), "a file reached through a junction is inside the running install");
    Require(ControlService.UsedByRunningDcs(Path.Combine(install, "bin", "dxgi.dll"), link, sg, managed), "the running install seen through a junction");
    Require(ControlService.UsedByRunningDcs(Path.Combine(savedGames, "DCS.openbeta", "Config", "options.lua"), install, sg, managed));
    Require(ControlService.UsedByRunningDcs(Path.Combine(managed, "cheeky", "dxgi.dll"), install, sg, managed), "managed components are in use while DCS runs");
    Require(!ControlService.UsedByRunningDcs(Path.Combine(savedGames, "Other", "file.txt"), install, sg, managed));
    Require(!ControlService.UsedByRunningDcs(PathPolicy.UnderRoot(root, "guard/fixture/options.lua"), install, sg, managed), "fixture files elsewhere stay allowed");
    Require(!ControlService.UsedByRunningDcs(install + "-other\\bin\\DCS.exe", install, sg, managed), "a sibling with a common prefix is not inside");
    Directory.Delete(link); // removes the junction only
});
Test("A running DCS refuses Apply and Restore for its files; none running, or files elsewhere, are allowed", () =>
{
    var install = PathPolicy.UnderRoot(root, "running-dcs/DCS World"); var exe = Make("running-dcs/DCS World/bin/DCS.exe", "fixture");
    var managed = PathPolicy.UnderRoot(root, "running-dcs/state/managed"); var elsewhere = PathPolicy.UnderRoot(root, "running-dcs/elsewhere/file.txt");
    var previous = DcsProcess.Provider;
    try
    {
        ControlService.EnsureDcsClosed([Path.Combine(install, "bin", "dxgi.dll")], managed); // the test seam: none running
        DcsProcess.Provider = () => [new(4242, exe)];
        Require(DcsProcess.AnyRunning());
        Throws<InvalidOperationException>(() => ControlService.EnsureDcsClosed([Path.Combine(install, "bin", "dxgi.dll")], managed));
        Throws<InvalidOperationException>(() => ControlService.EnsureDcsClosed([Path.Combine(managed, "cheeky", "dxgi.dll")], managed));
        Throws<InvalidOperationException>(() => ControlService.EnsureDcsClosed(null, managed));
        ControlService.EnsureDcsClosed([elsewhere], managed);
        DcsProcess.Provider = () => [new(4242, null)]; // location unreadable: any DCS blocks
        Throws<InvalidOperationException>(() => ControlService.EnsureDcsClosed([elsewhere], managed));
    }
    finally { DcsProcess.Provider = previous; }
});
Test("Boost helper command passes the DCS executable and log, hidden when elevated", () =>
{
    foreach (var elevated in new[] { false, true })
    {
        var prefix = "boost-start/" + elevated;
        var exe = Make(prefix + "/install/bin/DCS.exe", "Never execute this fixture"); var options = Make(prefix + "/sg/DCS/Config/options.lua", Lua);
        var runtime = Make(prefix + "/runtime.json", "{\"runtime\":{\"library_path\":\"runtime.dll\"}}"); Make(prefix + "/runtime.dll", "Never load this fixture");
        var cli = Make(prefix + "/cli/DcsVr.Cli.exe", "Never execute this fixture");
        var service = new ControlService(root, Path.Combine(root, prefix, "state"));
        var profile = new VrProfile { CpuBoost = true, BoostPrefetch = PrefetchFix.Off, BoostElevated = elevated };
        service.Apply(service.Preview(profile, new() { DcsExecutable = exe, OptionsPath = options, PimaxRuntime = runtime }));
        var start = service.BuildCpuBoostStart(4242, Path.GetDirectoryName(cli))!;
        var args = start.ArgumentList.ToList();
        string? After(string option) { var i = args.IndexOf(option); return i >= 0 && i + 1 < args.Count ? args[i + 1] : null; }
        Require(start.FileName == cli && args[0] == "boost" && After("--dcs-pid") == "4242");
        Require(After("--dcs-exe") == exe, "launched executable passed");
        Require(After("--dcs-log") == Path.GetFullPath(Path.Combine(root, prefix, "sg", "DCS", "Logs", "dcs.log")), "log next to the applied options.lua");
        Require(elevated ? start is { UseShellExecute: true, Verb: "runas", WindowStyle: ProcessWindowStyle.Hidden } : start is { UseShellExecute: false, CreateNoWindow: true });
        Require(BoostArguments.Parse(args.Skip(1).ToArray()) is { Error: null, DcsPid: 4242 } parsed && parsed.DcsExecutable == exe);
        Require(service.RestoreOriginals().Complete);
    }
});

Test("Desktop Tobii pause: only the desktop tracker's services, never the headset's; the helper starts elevated for it", () =>
{
    // Service names and image paths as installed on the test PC (Tobii Experience 4.72, Eye Tracker 5, Pimax Crystal Super).
    Require(TobiiDesktop.IsDesktopService("Tobii Service", @"""C:\Program Files\Tobii\Tobii EyeX\Tobii.Service.exe"" -WaitForEULA=0"));
    Require(TobiiDesktop.IsDesktopService("TobiiIS5LEYETRACKER5", @"C:\WINDOWS\System32\DriverStore\FileRepository\eyetracker5.inf_amd64_a\platform_runtime_IS5LEYETRACKER5_service.exe"));
    Require(!TobiiDesktop.IsDesktopService("Tobii VR4PIMAXP3B Platform Runtime", @"C:\Program Files\Pimax\Runtime\EyeTrackingServer\platform_runtime\platform_runtime_VR4PIMAXP3B_service.exe"), "the headset's runtime is never paused");
    Require(!TobiiDesktop.IsDesktopService("TobiiXR5", @"C:\Somewhere\platform_runtime_XR5EYECHIP_WIN10_x64.exe"));
    Require(!TobiiDesktop.IsDesktopService("TobiiGeneric", @"C:\WINDOWS\System32\DriverStore\FileRepository\tobii_generic.inf_amd64_8\TobiiVirtualDevice.exe"));
    Require(!TobiiDesktop.IsDesktopService("Tobii Service", @"C:\Program Files\Pimax\Tobii.Service.exe") && !TobiiDesktop.IsDesktopService("Other Service", @"C:\x\platform_runtime_IS5.exe"));
    var on = new VrProfile { PauseTobiiDesktop = true };
    Require(on.UsesBoostHelper && on.BoostHelperElevated && !new VrProfile().BoostHelperElevated && new VrProfile { CpuBoost = true, BoostElevated = true }.BoostHelperElevated);
    var prefix = "boost-start/tobii";
    var exe = Make(prefix + "/install/bin/DCS.exe", "Never execute this fixture"); var options = Make(prefix + "/sg/DCS/Config/options.lua", Lua);
    var runtime = Make(prefix + "/runtime.json", "{\"runtime\":{\"library_path\":\"runtime.dll\"}}"); Make(prefix + "/runtime.dll", "Never load this fixture");
    var cli = Make(prefix + "/cli/DcsVr.Cli.exe", "Never execute this fixture");
    var service = new ControlService(root, Path.Combine(root, prefix, "state"));
    service.Apply(service.Preview(on with { QuadViews = QuadProvider.None }, new() { DcsExecutable = exe, OptionsPath = options, PimaxRuntime = runtime }));
    Require(service.BuildCpuBoostStart(4242, Path.GetDirectoryName(cli)) is { UseShellExecute: true, Verb: "runas" }, "Tobii pause alone starts the helper elevated");
    Require(service.RestoreOriginals().Complete);
});

Test("Profiles saved without foveaSource keep their own focus values; new profiles follow Pimax Play", () =>
{
    Require(new VrProfile().FoveaSource == FoveaSource.PimaxPlay && ProfilePresets.All.All(p => p.FoveaSource == (p.Runtime == RuntimeKind.VirtualDesktop ? FoveaSource.Profile : FoveaSource.PimaxPlay)),
        "New profiles and presets follow Pimax Play (Virtual Desktop presets use their own values)");
    var node = System.Text.Json.Nodes.JsonNode.Parse(JsonData.Serialize(new VrProfile { QuadViews = QuadProvider.QuadViewsFoveated, FoveaWidth = .44 }))!.AsObject();
    Require(JsonData.Deserialize<VrProfile>(node.ToJsonString()).FoveaSource == FoveaSource.PimaxPlay, "A saved source is kept");
    node.Remove("foveaSource");
    var legacy = JsonData.Deserialize<VrProfile>(node.ToJsonString());
    Require(legacy.FoveaSource == FoveaSource.Profile && legacy.FoveaWidth == .44, "A profile saved before the setting keeps its own values");
    Require(JsonData.Deserialize<VrProfile>("{\"schemaVersion\":1,\"id\":\"legacy\",\"name\":\"Legacy\"}").FoveaSource == FoveaSource.Profile);
    Require(JsonData.Deserialize<VrProfile>(JsonData.Serialize(legacy)) == legacy, "Saving it again writes the source");
    // Import, and the applied profile.json the interface shows at startup, read through the same JSON reader.
    var file = Make("legacy-fovea/profile.json", node.ToJsonString());
    Require(new ControlService(root, Path.Combine(root, "legacy-fovea/state")).LoadProfile(file).FoveaSource == FoveaSource.Profile, "Import");
    Require(JsonData.Deserialize<VrProfile>(File.ReadAllText(file)) is { FoveaSource: FoveaSource.Profile, FoveaWidth: .44 }, "Applied profile.json at startup");
    Throws<System.Text.Json.JsonException>(() => JsonData.Deserialize<VrProfile>("{\"foveaSource\":\"PimaxPlay\",\"fakeSetting\":1}"));
});
Test("Default focus values keep their stored fractions; Pimax's Center and Peripheral Resolution match them", () =>
{
    var p = new VrProfile();
    Require(p.FoveaWidth == .57 && p.FoveaHeight == .34 && p.QuadFocusScale == 1.125 && p.PeripheralScale == .19);
    var converted = PimaxFovea.Convert(new(.66, .20, .66, .66), new(.20, .66, .66, .66), .25, .1919, true);
    Require(Math.Abs(converted.Width - .43) < 1e-9 && Math.Abs(converted.Height - .66) < 1e-9 && converted.FocusScale == p.QuadFocusScale && Math.Abs(converted.PeripheralScale - p.PeripheralScale) < .01);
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
    Require(messages.Contains("Bundled Quad Views as the Quad Views provider") && messages.Contains("Alternative Quad Views provider folder") && !messages.Contains("enable the focus adapter"), messages);
});
Test("Pimax notes say when the focus resolution or periphery is clamped", () =>
{
    var clamped = PimaxFovea.Read(Make("pimax-clamped/global.json", PimaxJson(1, .66, .20, .66, .66, gaze: 3, periphery: .1)))!;
    Require(clamped.Converted.FocusScale == 2 && clamped.Converted.PeripheralScale == .15);
    var notes = PimaxFovea.Notes(clamped);
    Require(notes.Any(n => n.Contains("clamped to 2×")) && notes.Any(n => n.Contains("clamped to 0.15×")), string.Join("\n", notes));
    var normal = PimaxFovea.Notes(PimaxFovea.Read(Make("pimax-normal/global.json", PimaxJson(1, .66, .20, .66, .66)))!);
    Require(!normal.Any(n => n.Contains("clamped")));
});
Test("Applied profile.json keeps the user's focus values; Pimax Play's converted values go to the provider and pimax-fovea.json", () =>
{
    var source = Path.Combine(workspace, "external/quadviews/bin/x64/Release");
    var quadDir = Path.Combine(root, "fovea-saved/dist/components/quadviews"); Directory.CreateDirectory(quadDir);
    foreach (var name in new[] { "XR_APILAYER_MBUCCHIA_quad_views_foveated.dll", "openxr-api-layer.json", "settings.cfg" })
    { File.Copy(Path.Combine(source, name), Path.Combine(quadDir, name)); File.WriteAllText(Path.Combine(quadDir, name + ".sha256"), Hashing.FileSha256(Path.Combine(quadDir, name))); }
    var exe = Make("fovea-saved/bin/DCS.exe", "fixture"); var options = Make("fovea-saved/options.lua", Lua);
    var runtime = Make("fovea-saved/runtime.json", "{\"runtime\":{\"library_path\":\"runtime.dll\"}}"); Make("fovea-saved/runtime.dll", "fixture");
    var pimax = Make("fovea-saved/global.json", PimaxJson(1, .66, .20, .66, .66));
    var previous = PimaxFovea.SettingsPath; PimaxFovea.SettingsPath = pimax;
    try
    {
        var service = new ControlService(Path.Combine(root, "fovea-saved/dist"), Path.Combine(root, "fovea-saved/state"));
        var draft = new VrProfile { QuadViews = QuadProvider.QuadViewsFoveated, FoveaWidth = .44, FoveaHeight = .41, QuadFocusScale = 1.3, PeripheralScale = .5 };
        var plan = service.Preview(draft, new() { DcsExecutable = exe, OptionsPath = options, PimaxRuntime = runtime });
        string Text(string file) => Encoding.UTF8.GetString(plan.Files.Single(f => Path.GetFileName(f.Path) == file).Content);
        Require(JsonData.Deserialize<VrProfile>(Text("profile.json")) == draft, "profile.json holds the user's own draft");
        Require(Text("settings.cfg").Contains("horizontal_focus_section=0.43") && Text("settings.cfg").Contains("peripheral_multiplier=0.198062") && Text("settings.cfg").Contains("focus_multiplier=1.125"), "The provider gets Pimax's values");
        var written = JsonData.Deserialize<AppliedFovea>(Text(AppliedFovea.FileName));
        Require(written.Stamp == PimaxFovea.Read(pimax)!.Stamp && Math.Abs(written.FoveaWidth - .43) < 1e-9 && Math.Abs(written.FoveaHeight - .66) < 1e-9);
        var journal = service.Apply(plan).Current;
        var saved = journal.Entries.Single(e => Path.GetFileName(e.Path) == "profile.json").Path;
        VrProfile Applied() => JsonData.Deserialize<VrProfile>(File.ReadAllText(saved));
        Require(Applied() == draft && PimaxFovea.ChangedSinceApply(Applied(), PimaxFovea.ReadApplied(saved)) is null, "Unchanged Pimax values are not reported");
        File.WriteAllText(pimax, PimaxJson(0, .33, .33, .33, .33));
        Require(PimaxFovea.ChangedSinceApply(Applied(), PimaxFovea.ReadApplied(saved)) is { } changed && changed.Contains("Pimax Play now: Quick 33% × 33% · 113% · 20%"), "Launch warns after a Pimax change");
        Require(service.RestoreOriginals().Complete && File.ReadAllText(options) == Lua && !File.Exists(saved) && !File.Exists(Path.Combine(Path.GetDirectoryName(saved)!, AppliedFovea.FileName)));
        // A profile that uses its own values writes no pimax-fovea.json.
        Require(service.Preview(draft with { FoveaSource = FoveaSource.Profile }, new() { DcsExecutable = exe, OptionsPath = options, PimaxRuntime = runtime }).Files.All(f => Path.GetFileName(f.Path) != AppliedFovea.FileName));
    }
    finally { PimaxFovea.SettingsPath = previous; }
});
// ---- Launch DCS: one click brings the installed profile in line with the draft, then launches ---------------------
(ControlService Service, InventorySnapshot Inventory, string Options, string Runtime) SyncFixture(string name)
{
    var prefix = "launch-sync/" + name;
    var exe = Make(prefix + "/bin/DCS.exe", "Never execute this fixture"); var options = Make(prefix + "/options.lua", Lua);
    Make(prefix + "/runtime.dll", "Never load this fixture"); var runtime = Make(prefix + "/runtime.json", "{\"runtime\":{\"library_path\":\"runtime.dll\"}}");
    return (new ControlService(root, Path.Combine(root, prefix, "state")), new() { DcsExecutable = exe, OptionsPath = options, PimaxRuntime = runtime }, options, runtime);
}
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
        Require(File.ReadAllText(settings).Contains("horizontal_focus_section=0.43"), "Applied with Pimax Fine 33/10");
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
        // An edited settings.cfg is not updated in place: the profile is written again in full, over the edit.
        File.WriteAllText(pimax, PimaxJson(1, .66, .20, .66, .66)); AtomicFile.WriteText(settings, File.ReadAllText(settings) + "# user\n");
        Require(service.SyncApplied(draft, inventory).Kind == LaunchSyncKind.Applied && !File.ReadAllText(settings).EndsWith("# user\n") && File.ReadAllText(settings).Contains("horizontal_focus_section=0.43"), "Written again");
        Require(service.RestoreOriginals().Complete && File.ReadAllText(options) == Lua && !File.Exists(settings) && !File.Exists(fovea), "Back to stock DCS after in-place updates completes");
    }
    finally { PimaxFovea.SettingsPath = previous; }
});
// ---- Saved DLSS 5 runtime copy ------------------------------------------------------------------------------------
// The user-supplied NVIDIA runtime is never in the repository: tests that need a genuinely signed file use
// DCSVR_TEST_NEURAL_PATH (as the release and WebView checks do), then the copy kept in the neutral demo folder
// (DcsVrDemo\Downloads at the root of the system drive or of this checkout's drive: scripts/build-release.ps1 makes its
// demo folder at the root of the checkout's drive), then the usual download folder, and skip without one. The demo
// folder is nobody's own, so its file counts only as NVIDIA's signed x64 runtime of a supported version.
string? RealNeuralRuntime()
{
    var demo = new[] { Path.GetPathRoot(Environment.SystemDirectory), Path.GetPathRoot(workspace) }.Where(r => !string.IsNullOrEmpty(r)).Distinct(StringComparer.OrdinalIgnoreCase)
        .Select(r => ((string?)Path.Combine(r!, "DcsVrDemo", "Downloads", "nvngx_dlssnr.dll"), true));
    return PickNeuralRuntime([(Environment.GetEnvironmentVariable("DCSVR_TEST_NEURAL_PATH"), false), .. demo,
        (Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.UserProfile), "Downloads", "DLSSNR Package", "nvngx_dlssnr.dll"), false)]);
}
/// <summary>The first candidate that exists; one marked Signed must also be NVIDIA's signed x64 runtime of a supported version.</summary>
string? PickNeuralRuntime(IEnumerable<(string? Path, bool Signed)> candidates)
{
    foreach (var (candidate, signed) in candidates)
    {
        if (string.IsNullOrWhiteSpace(candidate) || !File.Exists(candidate)) continue;
        if (signed && !(NativeBinary.Inspect(candidate) is { IsX64: true, TrustedSignature: true } found && NativeBinary.IsNvidiaSigner(found.Signer) && NativeBinary.SupportsNeuralContract(found.Version))) continue;
        return Path.GetFullPath(candidate);
    }
    return null;
}
Test("The tests' DLSS 5 runtime: the demo folder's file counts only when NVIDIA signed it", () =>
{
    var junk = Make("neural-candidates/DcsVrDemo/Downloads/nvngx_dlssnr.dll", "MZ not a real runtime"); var other = Make("neural-candidates/own/nvngx_dlssnr.dll", "the pilot's own choice");
    var missing = Path.Combine(root, "neural-candidates/none/nvngx_dlssnr.dll");
    Require(PickNeuralRuntime([(null, false), ("", false), (missing, false), (junk, true), (other, false)]) == other, "An unsigned file in the demo folder is passed over");
    Require(PickNeuralRuntime([(missing, false), (junk, true)]) is null, "Nothing else: no runtime, the tests skip");
    Require(PickNeuralRuntime([(other, false), (junk, true)]) == other && PickNeuralRuntime([(junk, false)]) == junk, "A named file is taken as it is, first come first");
    // A signed x64 DLL that is not NVIDIA's (the .NET runtime's own) is not the runtime either.
    var signedOther = Path.Combine(root, "neural-candidates/signed/nvngx_dlssnr.dll"); Directory.CreateDirectory(Path.GetDirectoryName(signedOther)!);
    File.Copy(Path.Combine(System.Runtime.InteropServices.RuntimeEnvironment.GetRuntimeDirectory(), "coreclr.dll"), signedOther, true);
    Require(NativeBinary.Inspect(signedOther) is { IsX64: true, TrustedSignature: true } && PickNeuralRuntime([(signedOther, true)]) is null, "Signed by someone else");
    if (RealNeuralRuntime() is { } real && !NativeBinary.IsModifiedRuntime(NativeBinary.Inspect(real))) Require(PickNeuralRuntime([(real, true), (other, false)]) == real, "NVIDIA's signed runtime passes the check");
});
/// <summary>A stereo DLSS 5 distribution (Cheeky components with their hash files) and DCS fixture for ControlService.Preview.</summary>
(ControlService Service, InventorySnapshot Inventory, string Options) NeuralFixture(string name)
{
    var prefix = "saved-runtime/" + name;
    var distribution = Path.Combine(root, prefix, "dist");
    foreach (var file in new[] { "components/cheeky/dxgi.dll", "components/cheeky/CheekyFoveatedDLSS/CheekyFoveatedDLSSHost.dll", "components/cheeky/CheekyFoveatedDLSS/CheekyFoveatedDLSSRuntime.dll", "components/CheekyOpenXRLayer.dll" })
    {
        var path = Make(prefix + "/dist/" + file, "Never load this fixture: " + file);
        AtomicFile.WriteText(path + ".sha256", Hashing.FileSha256(path));
    }
    var exe = Make(prefix + "/bin/DCS.exe", "Never execute this fixture"); var options = Make(prefix + "/options.lua", Lua);
    Make(prefix + "/runtime.dll", "Never load this fixture"); var runtime = Make(prefix + "/runtime.json", "{\"runtime\":{\"library_path\":\"runtime.dll\"}}");
    return (new ControlService(distribution, Path.Combine(root, prefix, "state")), new() { DcsExecutable = exe, OptionsPath = options, PimaxRuntime = runtime }, options);
}
var stereoNeural = new VrProfile { Id = "stereo-dlss5", QuadViews = QuadProvider.None, FrameGen = FrameGeneration.Off, NeuralRendering = true, NeuralRuntimePath = null };
Test("Saved runtime: an invalid or wrongly named file is refused and nothing is saved", () =>
{
    var service = new ControlService(root, Path.Combine(root, "saved-runtime/invalid/state"));
    var junk = Make("saved-runtime/invalid/source/nvngx_dlssnr.dll", "MZ not a real runtime");
    Throws<InvalidDataException>(() => service.RememberNeuralRuntime(junk));
    // Signed x64 Windows code that is not NVIDIA's runtime.
    var signed = PathPolicy.UnderRoot(root, "saved-runtime/invalid/signed/nvngx_dlssnr.dll"); Directory.CreateDirectory(Path.GetDirectoryName(signed)!);
    File.Copy(Path.Combine(Environment.SystemDirectory, "ntdll.dll"), signed);
    Throws<InvalidDataException>(() => service.RememberNeuralRuntime(signed));
    Throws<InvalidDataException>(() => service.RememberNeuralRuntime(Make("saved-runtime/invalid/source/other.dll", "MZ")));
    Require(service.SavedRuntime.Read() is null && !File.Exists(service.SavedRuntime.DllPath), "Nothing saved");
    Require(service.ResolveNeuralRuntime(stereoNeural).NeuralRuntimePath is null, "Without a saved copy the path stays empty");
    Require(ProfileValidation.Validate(service.ResolveNeuralRuntime(stereoNeural)).Any(i => i.Code == "neural-runtime" && i.Severity == IssueSeverity.Error), "The file is still asked for");
    Require(!service.ForgetNeuralRuntime(), "Forget without a copy is harmless");
});
Test("Saved runtime: a selected signed runtime is saved once and used by drafts without their own file", () =>
{
    if (RealNeuralRuntime() is not { } real) { Skip("no signed nvngx_dlssnr.dll (set DCSVR_TEST_NEURAL_PATH)"); return; }
    var service = new ControlService(root, Path.Combine(root, "saved-runtime/select/state"));
    var saved = service.RememberNeuralRuntime(real);
    Require(saved.Path == Path.Combine(service.StateRoot, "runtimes", "nvngx_dlssnr.dll") && saved.OriginalPath == real && NativeBinary.SupportsNeuralContract(saved.Version), "Recorded");
    Require(Hashing.FileSha256(saved.Path) == saved.Sha256 && saved.Sha256 == Hashing.FileSha256(real) && saved.Bytes == new FileInfo(real).Length, "Exact bytes");
    var record = JsonData.Deserialize<SavedNeuralRuntime>(File.ReadAllText(service.SavedRuntime.InfoPath));
    Require(record.Sha256 == saved.Sha256 && record.Version == saved.Version && record.OriginalPath == real && record.SavedAt == saved.SavedAt && !record.Forgotten, "JSON next to the copy");
    var written = File.GetLastWriteTimeUtc(saved.Path);
    Require(service.RememberNeuralRuntime(real).SavedAt == saved.SavedAt && File.GetLastWriteTimeUtc(saved.Path) == written, "The same file again changes nothing");
    Require(Directory.GetFiles(Path.Combine(service.StateRoot, "runtimes")).Length == 2, "Only the copy and its record, no leftovers");
    // A draft without a runtime path, or with one that no longer exists, uses the saved copy; its own file wins.
    Require(service.ResolveNeuralRuntime(stereoNeural).NeuralRuntimePath == saved.Path);
    Require(service.ResolveNeuralRuntime(stereoNeural with { NeuralRuntimePath = Path.Combine(root, "moved-away/nvngx_dlssnr.dll") }).NeuralRuntimePath == saved.Path, "A missing original falls back to the copy");
    Require(service.ResolveNeuralRuntime(stereoNeural with { NeuralRuntimePath = real }).NeuralRuntimePath == real, "An explicit file is kept");
    Require(service.ResolveNeuralRuntime(stereoNeural with { NeuralRendering = false }).NeuralRuntimePath is null, "Untouched without DLSS 5");
    Require(!ProfileValidation.Validate(service.ResolveNeuralRuntime(stereoNeural)).Any(i => i.Code == "neural-runtime"), "Validation accepts an empty path with a saved copy");
    Require(service.ForgetNeuralRuntime() == false && service.SavedRuntime.Read() is null && !File.Exists(saved.Path), "Forget deletes the copy when nothing applied uses it");
    Require(service.ResolveNeuralRuntime(stereoNeural).NeuralRuntimePath is null, "Forgotten copy no longer used");
});
Test("Saved runtime: NVIDIA's runtime changed by a compatibility patch is accepted when selected, never by Detect", () =>
{
    if (RealNeuralRuntime() is not { } real) { Skip("no signed nvngx_dlssnr.dll (set DCSVR_TEST_NEURAL_PATH)"); return; }
    // The RTX 20/30/40 patches rewrite GPU code inside NVIDIA's file: version and certificate stay, the signature breaks.
    var patched = PathPolicy.UnderRoot(root, "saved-runtime/patched/source/nvngx_dlssnr.dll"); Directory.CreateDirectory(Path.GetDirectoryName(patched)!);
    var bytes = File.ReadAllBytes(real); bytes[bytes.Length / 2] ^= 0xFF; File.WriteAllBytes(patched, bytes);
    var inspection = NativeBinary.Inspect(patched);
    Require(!inspection.TrustedSignature && NativeBinary.SupportsNeuralContract(inspection.Version) && NativeBinary.IsModifiedRuntime(inspection), "Fixture: signature broken, version kept");
    Throws<InvalidDataException>(() => NativeBinary.VerifyNeuralRuntime(bytes)); // The strict check refuses it.
    Require(NativeBinary.VerifyNeuralRuntime(bytes, allowModified: true).Sha256 == Hashing.BytesSha256(bytes), "Accepted for a file the user selected");
    Require(!NativeBinary.IsModifiedRuntime(NativeBinary.Inspect(real)), "The signed original is not modified");
    var (service, inventory, _) = NeuralFixture("patched");
    var saved = service.RememberNeuralRuntime(patched);
    Require(saved.Modified && saved.Sha256 == Hashing.BytesSha256(bytes) && NativeBinary.SupportsNeuralContract(saved.Version), "Saved and recorded as modified");
    Require(JsonData.Deserialize<SavedNeuralRuntime>(File.ReadAllText(service.SavedRuntime.InfoPath)).Modified, "Recorded in the JSON");
    var deployed = service.Preview(stereoNeural, inventory).Files.Single(f => f.Path.EndsWith(@"CheekyFoveatedDLSS\nvngx_dlssnr.dll", StringComparison.OrdinalIgnoreCase));
    Require(Hashing.BytesSha256(deployed.Content) == saved.Sha256, "Deployed from the saved copy");
    Require(service.Preview(stereoNeural with { NeuralRuntimePath = patched }, inventory).Files.Any(f => f.Path.EndsWith("nvngx_dlssnr.dll")), "Also as the profile's own file");
    Require(!service.RememberNeuralRuntime(real).Modified, "Selecting the signed file again replaces it, not modified");
    // Detect only ever picks validly signed files, even when a patched one sits in the folder it searches.
    var downloads = PathPolicy.UnderRoot(root, "saved-runtime/patched-detect/downloads"); Directory.CreateDirectory(Path.Combine(downloads, "DLSSNR"));
    File.Copy(patched, Path.Combine(downloads, "DLSSNR", "nvngx_dlssnr.dll"));
    var store = new NeuralRuntimeStore(Path.Combine(root, "saved-runtime/patched-detect/state/runtimes"));
    var sources = new DetectionSources { SteamVrServerLog = Path.Combine(root, "missing.txt"), PimaxPlaySettings = Path.Combine(root, "missing.json"), NeuralRuntimeFolders = [downloads], ProcessRunning = _ => false, SavedRuntimes = store };
    SetupDetection.Detect(stereoNeural, new(), sources);
    Require(store.Current() is null, "Detect ignored the patched file");
});
Test("Saved runtime: deployment copies the hash-checked saved copy; Forget while applied keeps it until restore", () =>
{
    if (RealNeuralRuntime() is not { } real) { Skip("no signed nvngx_dlssnr.dll (set DCSVR_TEST_NEURAL_PATH)"); return; }
    var (service, inventory, options) = NeuralFixture("deploy");
    var original = File.ReadAllText(options);
    Throws<InvalidDataException>(() => service.Preview(stereoNeural, inventory)); // Nothing selected yet.
    var saved = service.RememberNeuralRuntime(real);
    var plan = service.Preview(stereoNeural, inventory);
    var deployed = plan.Files.Single(f => f.Path.EndsWith(@"CheekyFoveatedDLSS\nvngx_dlssnr.dll", StringComparison.OrdinalIgnoreCase));
    Require(Hashing.BytesSha256(deployed.Content) == saved.Sha256, "Deployed from the saved copy");
    var profileJson = JsonData.Deserialize<VrProfile>(Encoding.UTF8.GetString(plan.Files.Single(f => f.Path.EndsWith("profile.json")).Content));
    Require(profileJson.NeuralRuntimePath is null, "profile.json keeps the empty path meaning the saved copy");
    var readiness = Readiness.Check(stereoNeural, inventory, service);
    Require(readiness.Checks.Single(c => c.Id == "deployment").State == CheckState.Pass && !readiness.Checks.Any(c => c.Id == "neural-runtime"), "Readiness uses the saved copy");
    service.Apply(plan);
    Require(service.AppliedUsesSavedRuntime());
    Require(service.ForgetNeuralRuntime(), "Kept while the applied profile was installed from it");
    Require(File.Exists(saved.Path) && service.SavedRuntime.Read()!.Forgotten && service.SavedRuntime.Current() is null, "Kept, but not used for new drafts");
    Require(service.ResolveNeuralRuntime(stereoNeural).NeuralRuntimePath is null);
    Require(service.RestoreOriginals().Complete && File.ReadAllText(options) == original);
    Require(!File.Exists(saved.Path) && service.SavedRuntime.Read() is null, "Deleted once that profile is restored");
    // A saved copy that changed after it was saved is refused, even with the same length.
    saved = service.RememberNeuralRuntime(real);
    using (var stream = new FileStream(saved.Path, FileMode.Open, FileAccess.ReadWrite)) { stream.Position = stream.Length - 1; var last = stream.ReadByte(); stream.Position = stream.Length - 1; stream.WriteByte((byte)(last ^ 0xFF)); }
    try { service.Preview(stereoNeural, inventory); throw new Exception("A changed saved copy was deployed"); }
    catch (InvalidDataException e) { Require(e.Message.Contains("changed since it was saved"), e.Message); }
    Require(service.RememberNeuralRuntime(real).Sha256 == Hashing.FileSha256(saved.Path), "Selecting the file again repairs the copy");
    Require(service.Preview(stereoNeural, inventory).Files.Any(f => f.Path.EndsWith("nvngx_dlssnr.dll")));
});
Test("Saved runtime: Detect saves a found runtime and uses the copy for a profile whose file moved", () =>
{
    if (RealNeuralRuntime() is not { } real) { Skip("no signed nvngx_dlssnr.dll (set DCSVR_TEST_NEURAL_PATH)"); return; }
    var folder = PathPolicy.UnderRoot(root, "saved-runtime/detect/downloads/DLSSNR"); Directory.CreateDirectory(folder);
    var found = Path.Combine(folder, "nvngx_dlssnr.dll"); File.Copy(real, found);
    var store = new NeuralRuntimeStore(Path.Combine(root, "saved-runtime/detect/state/runtimes"));
    var sources = new DetectionSources { SteamVrServerLog = Path.Combine(root, "missing.txt"), PimaxPlaySettings = Path.Combine(root, "missing.json"), NeuralRuntimeFolders = [Path.GetDirectoryName(folder)!], ProcessRunning = _ => false, SavedRuntimes = store };
    var first = SetupDetection.Detect(stereoNeural, new(), sources);
    Require(store.Current() is { } copy && copy.OriginalPath == found && first.Profile.NeuralRuntimePath is null, "Found file saved, profile uses the copy");
    // Whichever supported version the runtime at hand is (310.8 or 310.9).
    Require(first.Detected.Single(d => d.Field == "neuralRuntimePath").Value is var shown && shown.StartsWith("Saved copy · version 310", StringComparison.Ordinal) && NativeBinary.SupportsNeuralContract(shown["Saved copy · version ".Length..]), "The saved copy's version is shown");
    File.Delete(found);
    var moved = SetupDetection.Detect(stereoNeural with { NeuralRuntimePath = found }, new(), sources with { NeuralRuntimeFolders = [] });
    Require(moved.Profile.NeuralRuntimePath is null && moved.Detected.Any(d => d.Field == "neuralRuntimePath"), "A profile whose file is gone switches to the copy");
    var again = SetupDetection.Detect(stereoNeural, new(), sources with { NeuralRuntimeFolders = [] });
    Require(again.Profile.NeuralRuntimePath is null && again.Detected.All(d => d.Field != "neuralRuntimePath") && again.Notes.Any(n => n.Contains("saved copy")), "Nothing to change when the copy is already used");
});
Test("Readiness text uses one number format on any Windows language", () =>
{
    var previous = System.Globalization.CultureInfo.CurrentCulture;
    System.Globalization.CultureInfo.CurrentCulture = new System.Globalization.CultureInfo("it-IT");
    try
    {
        var p = new VrProfile { QuadViews = QuadProvider.QuadViewsFoveated, FrameGen = FrameGeneration.Nvidia, NeuralRendering = true, FpsLimit = FpsLimitMode.Custom, RenderedFpsCap = 47.5,
            HeadsetRefreshHz = 90.5, QuadFocusScale = 1.25 };
        var details = string.Join("\n", FramePacing.Checks(p, new InventorySnapshot()).Select(c => c.Detail));
        Require(details.Contains("47.5 FPS") && details.Contains("90.5 Hz") && !details.Contains("47,5") && !details.Contains("90,5"), details);
    }
    finally { System.Globalization.CultureInfo.CurrentCulture = previous; }
});

// --- Flight helpers: Free VRAM before flight, Small DCS window in VR, Lower the monitor while flying (no real processes or displays) ---
BoostSnapshot VramFixture() => new(new List<BoostProcessFact>
{
    new(100, "DCS", 50, true), new(50, "steam", 1, true), new(1, "explorer", 0, true),
    new(10, "NVIDIA Overlay", 9, true), new(11, "NVIDIA Overlay", 10, true), new(9, "nvcontainer", 1, false),
    new(20, "msedge", 1, true), new(21, "msedge", 20, true), new(22, "msedgewebview2", 1, true),
    new(30, "HueSync", 1, true), new(40, "RazerCortex", 41, false), new(60, "dwm", 1, false), new(70, "audiodg", 1, false),
}, DcsPid: 100);
Test("Free VRAM closes only listed programs, never DCS, its ancestors, launchers or protected processes", () =>
{
    var snapshot = VramFixture();
    var excluded = new HashSet<int>(BoostPlanner.AncestorPids(snapshot)) { 100 };
    var pids = FreeVram.Targets(snapshot, new VrProfile().FreeVramApps, excluded).Select(t => t.Pid).Order().ToArray();
    Require(pids.SequenceEqual([10, 11, 20, 21, 30, 40]), string.Join(",", pids)); // msedgewebview2 is not msedge
    var hostile = FreeVram.Targets(snapshot, ["D*", "s*", "*team", "dwm", "audio*", "explorer", "nv*"], excluded).Select(t => t.Name).ToArray();
    Require(hostile.SequenceEqual(["NVIDIA Overlay", "NVIDIA Overlay", "nvcontainer"]), "only unprotected processes match: " + string.Join(",", hostile));
    var steamParent = snapshot with { Processes = [.. snapshot.Processes.Select(p => p.Pid == 100 ? p with { ParentPid = 20 } : p)] };
    var ancestors = new HashSet<int>(BoostPlanner.AncestorPids(steamParent)) { 100 };
    Require(!FreeVram.Targets(steamParent, ["msedge"], ancestors).Any(t => t.Pid == 20), "a listed program that started DCS is never closed");
    Require(new VrProfile().FreeVramApps.SequenceEqual(VrProfile.DefaultFreeVramApps) && !VrProfile.DefaultFreeVramApps.Any(n => n.Contains("Discord", StringComparison.OrdinalIgnoreCase) || n.Contains("obs", StringComparison.OrdinalIgnoreCase)));
    var p = new VrProfile { FreeVram = true };
    Require(!ProfileValidation.Validate(p).Any(i => i.Severity == IssueSeverity.Error), "the default list is valid");
    foreach (var bad in new[] { "DCS", "steam", "explorer", "D*", "dwm" })
        Require(ProfileValidation.Validate(p with { FreeVramApps = [bad] }).Any(i => i.Code == "boost-launcher" && i.Severity == IssueSeverity.Error), bad);
    Require(ProfileValidation.Validate(p with { FreeVramApps = ["*"] }).Any(i => i.Code == "boost-app-wildcard"));
    Require(!ProfileValidation.Validate(new VrProfile { FreeVramApps = ["steam"] }).Any(i => i.Code.StartsWith("boost")), "the list is checked only when the feature is on");
    Require(new VrProfile { FreeVram = true }.UsesBoostHelper && new VrProfile { LowerMonitor = true }.UsesBoostHelper && !new VrProfile { SmallDcsWindow = true }.UsesBoostHelper && !new VrProfile().UsesBoostHelper);
});
Test("What Boost will do shows each program's approximate VRAM and the total it would free", () =>
{
    var memory = new Dictionary<int, long> { [10] = 1200L << 20, [11] = 180L << 20, [20] = 120L << 20, [30] = 250L << 20, [100] = 9000L << 20, [60] = 4000L << 20 };
    var plan = BoostPlanner.Compose(new VrProfile(), boostTopo, VramFixture(), memory, new FakeDisplays());
    var overlay = plan.FreeVram!.Single(v => v.Name == "NVIDIA Overlay");
    Require(overlay is { Processes: 2, DedicatedBytes: 1380L << 20, NeedsAdministrator: false, Skipped: false });
    Require(plan.FreeVram!.Single(v => v.Name == "RazerCortex") is { Processes: 1, NeedsAdministrator: true, DedicatedBytes: 0 });
    Require(plan.FreeVram!.Single(v => v.Name == "ChatGPT") is { Processes: 0 });
    Require(plan.FreeVramBytes == (1380L + 120 + 250) << 20, "DCS and dwm are never counted: " + plan.FreeVramBytes);
    Require(BoostPlanner.Compose(new VrProfile(), boostTopo, VramFixture()).FreeVramBytes is null, "no counters, no total");
    Require(plan.Monitor is { Device: @"\\.\DISPLAY1", Offered: true } && plan.Monitor.Current == new DisplayMode(3840, 2160, 144) && plan.Monitor.Flight == new DisplayMode(1920, 1080, 60));
    Require(plan.SmallWindow!.Contains("graphics.width = 1280") && !plan.Processes.Any(p => p.Category == "Close"));
    var odd = BoostPlanner.Compose(new VrProfile { FlightDisplayWidth = 1366, FlightDisplayHeight = 768, FlightDisplayRefresh = 59 }, boostTopo, VramFixture(), memory, new FakeDisplays());
    Require(odd.Monitor is { Offered: false } && odd.Monitor.Note.Contains("does not report"));
});
Test("Free VRAM reopens each program once, as it was started, and never its helpers or what is running again", () =>
{
    const string edge = @"C:\Program Files (x86)\Microsoft\Edge\Application\msedge.exe", overlay = @"C:\Program Files\NVIDIA Corporation\NVIDIA App\CEF\NVIDIA Overlay.exe";
    const string razer = @"C:\Program Files\Razer\RazerAppEngine\app-4.0.827\RazerAppEngine.exe", hue = @"C:\Program Files\Hue Sync\HueSync.exe";
    var closed = new List<ClosedProcess>
    {
        new(20, 1, "msedge", edge, $"\"{edge}\" --profile-directory=Default"),
        new(21, 20, "msedge", edge, $"\"{edge}\" --type=renderer --lang=en-US"),
        new(23, 999, "msedge", edge, $"\"{edge}\" --type=crashpad-handler"), // a helper whose parent was not closed
        new(10, 9, "NVIDIA Overlay", overlay, $"\"{overlay}\""),
        new(30, 1, "HueSync", hue, $"\"{hue}\" "),
        new(31, 1, "HueSync", hue, $"\"{hue}\""), // a second instance with the same command line: started once
        new(50, 77, "RazerAppEngine", razer, " --url-params=apps=synapse,chroma-app --launch-force-hidden=synapse,chroma-app --autoStart=1"),
        new(60, 1, "RazerCortex", null, null), // unreadable (elevated): never started blindly
    };
    var targets = FreeVram.ReopenTargets(closed, runningImages: [overlay]); // NVIDIA App started its overlay again
    Require(targets.Count == 3, string.Join(" | ", targets));
    Require(targets[0] == new ReopenTarget("msedge", edge, "--profile-directory=Default"));
    Require(targets[1] == new ReopenTarget("HueSync", hue, ""));
    Require(targets[2] == new ReopenTarget("RazerAppEngine", razer, "--url-params=apps=synapse,chroma-app --launch-force-hidden=synapse,chroma-app --autoStart=1"), "a command line without the program is all arguments");
    Require(FreeVram.Arguments("msedge.exe --new-window", edge) == "--new-window" && FreeVram.Arguments("msedge --new-window", edge) == "--new-window");
    Require(FreeVram.Arguments($"{hue}", hue) == "" && FreeVram.Arguments(null, hue) == "" && FreeVram.Arguments("\"unterminated", hue) == "\"unterminated");
    Require(FreeVram.IsHelperProcess("--type=gpu-process") && FreeVram.IsHelperProcess("x \"--type=utility\"") && !FreeVram.IsHelperProcess("--typeface=x"));
    Require(FreeVram.ReopenTargets([], []).Count == 0);
    // Edge kept in the background (no visible window) comes back in the background, not as a new browser window.
    var background = FreeVram.ReopenTargets([new(20, 1, "msedge", edge, $"\"{edge}\" --profile-directory=Default", HadWindow: false), new(21, 20, "msedge", edge, $"\"{edge}\" --type=renderer")], []);
    Require(background.Single() == new ReopenTarget("msedge", edge, "--profile-directory=Default --no-startup-window"), string.Join(" | ", background));
    // A windowless program that is not a browser (no helper processes) starts with its own arguments only.
    Require(FreeVram.ReopenTargets([new(30, 1, "HueSync", hue, $"\"{hue}\" -silent", HadWindow: false)], []).Single().Arguments == "-silent");
});
Test("A profile with the old close list keeps closing those apps through Free VRAM", () =>
{
    var json = JsonData.Serialize(new VrProfile { CpuBoost = true }).Replace("\"boostCloseApps\": []", "\"boostCloseApps\": [\"notepad\", \"Spotify\"]");
    var node = System.Text.Json.Nodes.JsonNode.Parse(json)!.AsObject();
    foreach (var key in new[] { "freeVram", "freeVramApps", "freeVramReopen", "freeVramForce" }) node.Remove(key);
    var migrated = JsonData.Deserialize<VrProfile>(node.ToJsonString());
    Require(migrated is { FreeVram: true, FreeVramForce: true, FreeVramReopen: false } && migrated.FreeVramApps.SequenceEqual(["notepad", "Spotify"]) && migrated.BoostCloseApps.Count == 0);
    node["cpuBoost"] = false;
    Require(JsonData.Deserialize<VrProfile>(node.ToJsonString()) is { FreeVram: false }, "the old list did nothing without CPU Boost");
    var current = JsonData.Deserialize<VrProfile>(JsonData.Serialize(new VrProfile { FreeVram = true }));
    Require(current is { FreeVram: true, FreeVramReopen: true, FreeVramForce: false } && current == new VrProfile { FreeVram = true }, "new profiles round-trip unchanged");
});
Test("Small DCS window owns graphics width, height, fullScreen and aspect, and Back to stock DCS puts the user's values back", () =>
{
    var exe = Make("small-window/bin/DCS.exe", "fixture"); var runtime = Make("small-window/runtime.json", "{\"runtime\":{\"library_path\":\"runtime.dll\"}}"); Make("small-window/runtime.dll", "fixture");
    const string original = "options = {\n\t[\"graphics\"] = {\n\t\t[\"aspect\"] = 2.3888888888889,\n\t\t[\"fullScreen\"] = true,\n\t\t[\"height\"] = 1440,\n\t\t[\"sync\"] = false,\n\t\t[\"width\"] = 3440,\n\t},\n\t[\"VR\"] = {\n\t\t[\"enable\"] = true,\n\t},\n}\n";
    var options = Make("small-window/options.lua", original);
    var inventory = new InventorySnapshot { DcsExecutable = exe, OptionsPath = options, PimaxRuntime = runtime };
    var planner = new DeploymentPlanner(new(null, null, null)); var managed = Path.Combine(root, "small-window/managed");
    var p = new VrProfile { QuadViews = QuadProvider.None, KeepDcsLauncher = true, SmallDcsWindow = true };
    var plan = planner.Build(p, inventory, managed);
    var changes = plan.Files.Single(f => f.Path == options).LuaChanges!.ToDictionary(c => c.Path);
    Require(changes.Keys.Order().SequenceEqual(["graphics.aspect", "graphics.fullScreen", "graphics.height", "graphics.width"]), string.Join(",", changes.Keys));
    Require(changes["graphics.width"] is { PreviousRaw: "3440", InstalledRaw: "1280" } && changes["graphics.height"] is { PreviousRaw: "1440", InstalledRaw: "720" } && changes["graphics.fullScreen"] is { PreviousRaw: "true", InstalledRaw: "false" });
    var store = new OriginalsStore(Path.Combine(root, "originals/small-window")); store.Apply(plan);
    var lua = new LuaOptions(File.ReadAllText(options));
    Require(lua.Get("graphics", "width") == "1280" && lua.Get("graphics", "height") == "720" && lua.Get("graphics", "fullScreen") == "false" && lua.Get("graphics", "sync") == "false");
    Require(store.OwnedSettings(options)!.Keys.Order().SequenceEqual(["graphics.aspect", "graphics.fullScreen", "graphics.height", "graphics.width"]), "the four keys are owned");
    // Turned off in the next profile: the user's own values come back with it, without a restore in between.
    var off = planner.Build(p with { SmallDcsWindow = false }, inventory, managed, ownedSettings: store.OwnedSettings(options));
    store.Apply(off);
    Require(File.ReadAllText(options) == original, "turning it off puts the user's values back");
    store.Apply(planner.Build(p, inventory, managed, ownedSettings: store.OwnedSettings(options)));
    Require(store.RestoreOriginals().Complete && File.ReadAllText(options) == original, "Back to stock DCS is byte-exact");
    var already = Make("small-window/already.lua", "options = {\n\t[\"graphics\"] = {\n\t\t[\"fullScreen\"] = false,\n\t\t[\"height\"] = 720,\n\t\t[\"width\"] = 1280,\n\t},\n\t[\"VR\"] = {\n\t\t[\"enable\"] = true,\n\t},\n}\n");
    Require(planner.Build(p, inventory with { OptionsPath = already }, Path.Combine(root, "small-window/managed2")).Files.All(f => f.Path != already), "already small: options.lua is not touched");
});
Test("Monitor mode: set for the flight only, put back exactly, kept when the user changed it, and recovered after a crash", () =>
{
    var marker = Path.Combine(root, "display/boost/display-mode.json");
    var displays = new FakeDisplays();
    var original = displays.Current(@"\\.\DISPLAY1")!;
    var session = new FlightDisplay(displays, marker);
    Require(session.Apply(new(1920, 1080, 60)).Contains("-> 1920×1080 at 60 Hz") && displays.Mode.Mode == new DisplayMode(1920, 1080, 60) && File.Exists(marker));
    Require(displays.Mode with { Width = 3840, Height = 2160, Refresh = 144 } == original, "depth and position are kept");
    Require(session.Apply(new(1280, 720, 60)).Contains("already changed") && displays.Sets == 1, "applied once");
    Require(session.Restore()!.Contains("back to 3840×2160 at 144 Hz") && displays.Mode == original && !File.Exists(marker));
    Require(session.Restore() is null && displays.Sets == 2, "restored once");
    // Unsupported and unchanged modes are never set.
    Require(new FlightDisplay(displays, marker).Apply(new(1366, 768, 59)).Contains("does not report") && displays.Sets == 2 && !File.Exists(marker));
    Require(new FlightDisplay(displays, marker).Apply(new(3840, 2160, 144)).Contains("nothing changed") && displays.Sets == 2);
    // Windows refuses the mode: nothing is recorded.
    displays.Refuse = true; Require(new FlightDisplay(displays, marker).Apply(new(1920, 1080, 60)).Contains("refused") && !File.Exists(marker) && displays.Mode == original); displays.Refuse = false;
    // The user picked another mode during the flight: it is kept.
    var kept = new FlightDisplay(displays, marker); kept.Apply(new(1920, 1080, 60));
    displays.Mode = displays.Mode with { Width = 2560, Height = 1440, Refresh = 120 };
    Require(kept.Restore()!.Contains("left as it is") && displays.Mode.Mode == new DisplayMode(2560, 1440, 120) && !File.Exists(marker));
    // The helper was ended after the change: the marker sets it back at the next start, once.
    displays.Mode = original;
    new FlightDisplay(displays, marker).Apply(new(1920, 1080, 60));
    Require(File.Exists(marker) && JsonData.Deserialize<DisplayMarker>(File.ReadAllText(marker)) is { Device: @"\\.\DISPLAY1", Applied: { Width: 1920 } } m && m.Previous == original);
    Require(FlightDisplay.RestoreLeftover(displays, marker)!.Contains("back to") && displays.Mode == original && !File.Exists(marker));
    Require(FlightDisplay.RestoreLeftover(displays, marker) is null, "no marker, nothing to do");
    // After a restart Windows already shows the saved mode: the marker is only removed.
    new FlightDisplay(displays, marker).Apply(new(1920, 1080, 60)); displays.Mode = original; var sets = displays.Sets;
    Require(FlightDisplay.RestoreLeftover(displays, marker)!.Contains("not the flight mode") && displays.Sets == sets && !File.Exists(marker));
    // Setting the exact mode back fails: the registry mode is used, and the marker stays when that fails too.
    new FlightDisplay(displays, marker).Apply(new(1920, 1080, 60)); displays.Refuse = true;
    Require(FlightDisplay.RestoreLeftover(displays, marker)!.Contains("could not be set back") && File.Exists(marker));
    displays.Refuse = false; displays.RefuseExact = true;
    Require(FlightDisplay.RestoreLeftover(displays, marker)!.Contains("back to") && displays.Resets == 1 && displays.Mode == original && !File.Exists(marker));
    var stateRoot = Path.Combine(root, "display");
    Require(Path.GetFullPath(BoostRuntime.DisplayMarkerPath(stateRoot)) == Path.GetFullPath(marker) && BoostRuntime.RestoreLeftoverDisplay(stateRoot, displays) is null, "the app start restore reads the helper's marker");
    Require(ProfileValidation.Validate(new VrProfile { LowerMonitor = true, FlightDisplayWidth = 100 }).Any(i => i.Code == "monitor-mode") && !ProfileValidation.Validate(new VrProfile { LowerMonitor = true }).Any(i => i.Code == "monitor-mode"));
});

// --- Updates: versions, release selection, the 6-hour throttle, signatures, release notes, app settings (no network) ---
Test("Release versions read tags with or without v and order pre-releases before their release", () =>
{
    Require(ReleaseVersion.Parse("v0.5.6-preview") is { Major: 0, Minor: 5, Patch: 6, Suffix: "preview" } && ReleaseVersion.Parse("0.5.6") is { Suffix: "" });
    Require(ReleaseVersion.IsNewer("v0.5.6-preview", "0.5.5-preview") && ReleaseVersion.IsNewer("0.5.6", "0.5.6-preview") && !ReleaseVersion.IsNewer("0.5.6-preview", "0.5.6"));
    Require(ReleaseVersion.IsNewer("v1.0.0-preview", "0.99.99") && ReleaseVersion.IsNewer("0.10.0", "0.9.9") && !ReleaseVersion.IsNewer("v0.5.5-preview", "0.5.5-preview"));
    Require(ReleaseVersion.IsNewer("0.5.6-preview.10", "0.5.6-preview.9") && ReleaseVersion.IsNewer("0.5.6-rc", "0.5.6-preview") && ReleaseVersion.IsNewer("0.5.6-preview.1", "0.5.6-preview"));
    Require(ReleaseVersion.Parse(ProductInfo.Version) is not null, "the product version is a release version");
    foreach (var bad in new[] { "", "latest", "v1.2", "v1.2.3.4", "1.2.3-", "1.2.3-pre view", "vv1.2.3", "1.2.3+build", "v1.2.3-preview..1", "x1.2.3", "1234567.0.0", "v٠.5.11", "0.٥.1" })
        Require(ReleaseVersion.Parse(bad) is null && !ReleaseVersion.IsNewer(bad, "0.0.1"), "malformed tag accepted: " + bad);
});
Exception? Failure(Task task) { try { task.Wait(); return null; } catch (AggregateException e) { return e.InnerException; } }
const string ReleaseDownload = "https://github.com/NIGos/dcs-control/releases/download/";
string ReleaseList(params object[] releases) => System.Text.Json.JsonSerializer.Serialize(releases);
object GitHubRelease(string tag, bool draft = false, bool assets = true, string? body = null, string? assetRoot = null) => new
{
    tag_name = tag, draft, prerelease = tag.Contains('-'), html_url = Updates.ReleasesPage + "/tag/" + tag, body = body ?? "Notes for " + tag, published_at = "2026-10-11T10:00:00Z",
    assets = assets ? new object[] {
        new { name = $"DcsControl-{tag.TrimStart('v')}-win-x64.zip", browser_download_url = (assetRoot ?? ReleaseDownload + tag + "/") + $"DcsControl-{tag.TrimStart('v')}-win-x64.zip", size = 900 },
        new { name = $"DcsControl-{tag.TrimStart('v')}-Setup.exe", browser_download_url = (assetRoot ?? ReleaseDownload + tag + "/") + $"DcsControl-{tag.TrimStart('v')}-Setup.exe", size = 1000 },
        new { name = $"DcsControl-{tag.TrimStart('v')}-Setup.exe.sig", browser_download_url = (assetRoot ?? ReleaseDownload + tag + "/") + $"DcsControl-{tag.TrimStart('v')}-Setup.exe.sig", size = 88 } } : Array.Empty<object>()
};
Test("Release selection ignores drafts and malformed tags, takes the highest newer release and finds its setup and signature", () =>
{
    var json = ReleaseList(GitHubRelease("v9.0.0", draft: true), GitHubRelease("nightly"), GitHubRelease("v0.5.7-preview"), GitHubRelease("v0.5.8-preview", body: "**New** things"), GitHubRelease("v0.5.4-preview"));
    var update = Updates.Select(json, "0.5.6-preview")!;
    Require(update.Version == "0.5.8-preview" && update.Tag == "v0.5.8-preview" && update.Short == "0.5.8" && update.Notes == "**New** things" && update.PageUrl == Updates.ReleasesPage + "/tag/v0.5.8-preview");
    Require(update.CanInstall && update.SetupName == "DcsControl-0.5.8-preview-Setup.exe" && update.SetupUrl == ReleaseDownload + "v0.5.8-preview/DcsControl-0.5.8-preview-Setup.exe"
        && update.SignatureUrl == update.SetupUrl + ".sig" && update.SetupBytes == 1000 && update.Published == new DateTimeOffset(2026, 10, 11, 10, 0, 0, TimeSpan.Zero));
    Require(Updates.Select(json, "0.5.8-preview") is null && Updates.Select(json, "0.5.8") is null && Updates.Select("[]", "0.5.6-preview") is null, "nothing newer, nothing offered");
    Require(Updates.Select(ReleaseList(GitHubRelease("v0.5.7")), "0.5.7-preview")?.Version == "0.5.7", "the release after its pre-release");
    // A release without a setup (or with assets off this repository's download path) can only be opened on GitHub.
    Require(Updates.Select(ReleaseList(GitHubRelease("v0.5.7-preview", assets: false)), "0.5.6-preview") is { CanInstall: false, SetupUrl: null });
    Require(Updates.Select(ReleaseList(GitHubRelease("v0.5.7-preview", assetRoot: "https://example.com/NIGos/dcs-control/releases/download/v0.5.7-preview/")), "0.5.6-preview") is { CanInstall: false });
    Require(Updates.Select(ReleaseList(new { tag_name = "v0.5.7", draft = false, html_url = "https://evil.example/", body = (string?)null }), "0.5.6") is { PageUrl: Updates.ReleasesPage, Notes: "" });
    Throws<System.Text.Json.JsonException>(() => Updates.Select("<html>", "0.5.6"));
});
Test("Update downloads only from this repository's release assets", () =>
{
    Require(Updates.AllowedAssetUrl(ReleaseDownload + "v0.5.7-preview/DcsControl-0.5.7-preview-Setup.exe"));
    foreach (var url in new[] { "http://github.com/NIGos/dcs-control/releases/download/v1/x.exe", "https://github.com.evil.example/NIGos/dcs-control/releases/download/v1/x.exe",
        "https://github.com/Other/dcs-control/releases/download/v1/x.exe", "https://github.com:8443/NIGos/dcs-control/releases/download/v1/x.exe", "https://github.com/NIGos/dcs-control/releases/download/../../x.exe", "not a url" })
        Require(!Updates.AllowedAssetUrl(url), "allowed: " + url);
});
Test("The diagnostic package keeps a long log's start and end", () =>
{
    var path = Path.Combine(root, "diagnostic-head-tail.log"); Directory.CreateDirectory(root);
    File.WriteAllText(path, "startup line\n" + string.Concat(Enumerable.Range(0, 2000).Select(i => $"block {i}\n")) + "last line\n");
    var cut = Diagnostics.HeadAndTail(path, 100, 100);
    Require(cut.StartsWith("startup line\n", StringComparison.Ordinal) && cut.EndsWith("last line\n", StringComparison.Ordinal) && cut.Contains("bytes left out by the diagnostic package", StringComparison.Ordinal), cut);
    Require(cut.Split('\n').All(l => l.Length == 0 || l.StartsWith("block ", StringComparison.Ordinal) || l.StartsWith("startup", StringComparison.Ordinal) || l.StartsWith("last", StringComparison.Ordinal) || l.StartsWith("[...", StringComparison.Ordinal)), "only whole lines");
    Require(Diagnostics.HeadAndTail(path, 1 << 20, 1 << 20) == File.ReadAllText(path), "a short file is whole");
});
Test("NVIDIA MFAA On is named before the flight and in the engine status; Threaded optimization Off is not blamed", () =>
{
    var previous = NvidiaSettings.ThreadedOptimizationForDcs;
    try
    {
        var profile = new VrProfile { EngineOptimizations = true };
        // Threaded optimization Off kept the driver's command lists in a live test (RTX 5090, driver 32.0.16.2114,
        // DriverCommandLists=1): no warning, and the advice does not name it. The diagnostic package still records it.
        foreach (var any in new ThreadedOptimizationSetting?[] { new(ThreadedOptimization.Off, true), new(ThreadedOptimization.Off, false), new(ThreadedOptimization.Auto, false), null })
        {
            NvidiaSettings.ThreadedOptimizationForDcs = () => any;
            Require(!ProfileValidation.Validate(profile).Any(i => i.Code == "nvidia-threaded-optimization" || i.Message.Contains("Threaded optimization", StringComparison.Ordinal)), "no Threaded optimization warning for " + any);
            Require(!EngineOptimizations.NoCommandListsAdvice().Contains("Threaded optimization", StringComparison.Ordinal), "advice does not blame Threaded optimization for " + any);
        }
        // MFAA on: named with where to turn it off (GitHub issue #1).
        NvidiaSettings.ThreadedOptimizationForDcs = () => new(ThreadedOptimization.Off, true);
        var previousMfaa = NvidiaSettings.MfaaForDcs;
        try
        {
            NvidiaSettings.MfaaForDcs = () => new(true, true);
            Require(ProfileValidation.Validate(profile).Single(i => i.Code == "nvidia-mfaa").Message.Contains("MFAA is On in the DCS program profile", StringComparison.Ordinal), "MFAA warning");
            Require(EngineOptimizations.NoCommandListsAdvice().Contains("Antialiasing - MFAA is On", StringComparison.Ordinal), "MFAA advice");
            // Multi-threading without driver support turned on (on NVIDIA the pilot's choice): the recorders still run, on emulated lists.
            var mfaaOn = ProfileValidation.Validate(profile with { EngineRecordersEmulatedLists = true }).Single(i => i.Code == "nvidia-mfaa").Message;
            var mfaaOff = ProfileValidation.Validate(profile with { EngineRecordersEmulatedLists = false }).Single(i => i.Code == "nvidia-mfaa").Message;
            Require(mfaaOn.Contains("run only on the lists Windows emulates", StringComparison.Ordinal) && !mfaaOn.Contains("cannot run", StringComparison.Ordinal)
                && mfaaOff.Contains("cannot run", StringComparison.Ordinal), "MFAA warning: smaller gain with emulated lists on, cannot run with them off");
            Require(EngineOptimizations.EmulatedListsAdvice("gbuffer recorder: no driver command lists; RecordersEmulatedLists on")!.Contains("Antialiasing - MFAA is On", StringComparison.Ordinal), "emulated lists on NVIDIA: MFAA named");
            NvidiaSettings.MfaaForDcs = () => new(false, true);
            Require(!ProfileValidation.Validate(profile).Any(i => i.Code == "nvidia-mfaa"), "MFAA off: nothing");
        }
        finally { NvidiaSettings.MfaaForDcs = previousMfaa; }
        // NVIDIA card, setting fine or unreadable: the other causes; no NVIDIA card: the driver itself.
        Require(EngineOptimizations.NoCommandListsAdvice().Contains("integrated graphics", StringComparison.Ordinal));
        var adapters = GpuInfo.Adapters;
        try { GpuInfo.Adapters = () => [new("AMD Radeon RX 7900 XTX", "AMD", "31.0")]; Require(EngineOptimizations.NoCommandListsAdvice().Contains("common on AMD", StringComparison.Ordinal) && EngineOptimizations.NoCommandListsAdvice().Contains("without driver support", StringComparison.Ordinal), "AMD: names the opt-in"); }
        finally { GpuInfo.Adapters = adapters; }
        // Recorders on emulated lists: nothing to fix on AMD; on a PC with an NVIDIA card, what gives the full gain.
        const string igpu = "env: GPU Intel(R) UHD Graphics 770 (DCS's device, vendor 0x8086), driver 31.0; DriverCommandLists=0 (recorders on emulated lists); feature level b100";
        Require(EngineOptimizations.EmulatedListsAdvice(igpu) is { } onIgpu && onIgpu.Contains("emulates", StringComparison.Ordinal) && onIgpu.Contains("DCS runs on Intel(R) UHD Graphics 770, not on the NVIDIA card", StringComparison.Ordinal), "NVIDIA PC, DCS on the iGPU: named from the GPU line");
        Require(EngineOptimizations.EmulatedListsAdvice("shadow recorder: no driver command lists; RecordersEmulatedLists on")!.Contains("no other program wraps DCS's graphics", StringComparison.Ordinal), "NVIDIA PC, recorder line only: the general NVIDIA causes");
        try { GpuInfo.Adapters = () => [new("AMD Radeon RX 7900 XTX", "AMD", "31.0")]; Require(EngineOptimizations.EmulatedListsAdvice(igpu) is null, "AMD only: emulated lists are as good as it gets, no advice"); }
        finally { GpuInfo.Adapters = adapters; }
        // The module's own line (0.5.7) says which capability, the creation flags and DCS's adapter.
        const string line = "shadow recorder: the D3D11 device lacks what the recorder needs: DriverCommandLists=0 ConstantBufferOffsetting=1 ID3D11DeviceContext1=1 creation flags 0x0 on {0} (vendor {1}, LUID 0:1) -- hint; unavailable";
        Require(EngineOptimizations.NoCommandListsAdvice(string.Format(System.Globalization.CultureInfo.InvariantCulture, line, "AMD Radeon(TM) Graphics", "0x1002")).Contains("DCS runs on AMD Radeon(TM) Graphics, not on the NVIDIA card", StringComparison.Ordinal), "integrated graphics");
        Require(EngineOptimizations.NoCommandListsAdvice(string.Format(System.Globalization.CultureInfo.InvariantCulture, line, "NVIDIA GeForce RTX 4090", "0x10de").Replace("flags 0x0", "flags 0x8 (PREVENT_INTERNAL_THREADING_OPTIMIZATIONS)", StringComparison.Ordinal)).Contains("hooked into DCS", StringComparison.Ordinal), "injector flag");
        Require(EngineOptimizations.NoCommandListsAdvice("x: DriverCommandLists=1 ConstantBufferOffsetting=0 ID3D11DeviceContext1=1 on Y (vendor 0x10de)").Contains("ConstantBufferOffsetting missing", StringComparison.Ordinal), "another capability");
    }
    finally { NvidiaSettings.ThreadedOptimizationForDcs = previous; }
});
Test("A panel-only profile with bundled Quad Views plans through the service with the fork's OFXR in pass-through", () =>
{
    var dist = Path.Combine(root, "panel-only/dist");
    var quadSource = Path.Combine(workspace, "external/quadviews/bin/x64/Release");
    var quadDir = Path.Combine(dist, "components/quadviews"); Directory.CreateDirectory(quadDir);
    foreach (var name in new[] { "XR_APILAYER_MBUCCHIA_quad_views_foveated.dll", "openxr-api-layer.json", "settings.cfg" })
    { File.Copy(Path.Combine(quadSource, name), Path.Combine(quadDir, name), true); File.WriteAllText(Path.Combine(quadDir, name + ".sha256"), Hashing.FileSha256(Path.Combine(quadDir, name))); }
    var ofxrDir = Path.Combine(dist, "components/ofxr"); Directory.CreateDirectory(ofxrDir);
    var ofxrDll = Path.Combine(ofxrDir, "XR_APILAYER_XRFrameBridge_diagnostic.dll");
    File.Copy(DeferredOfxr, ofxrDll, true); File.WriteAllText(ofxrDll + ".sha256", Hashing.FileSha256(ofxrDll));
    var exe = Make("panel-only/bin/DCS.exe", "fixture"); var options = Make("panel-only/options.lua", Lua);
    var runtime = Make("panel-only/runtime.json", "{\"runtime\":{\"library_path\":\"runtime.dll\"}}"); Make("panel-only/runtime.dll", "fixture");
    var service = new ControlService(dist, Path.Combine(root, "panel-only/state"));
    var draft = new VrProfile { QuadViews = QuadProvider.QuadViewsFoveated, FrameGen = FrameGeneration.Off, HeadsetPanel = true };
    var plan = service.Preview(draft, new() { DcsExecutable = exe, OptionsPath = options, PimaxRuntime = runtime });
    var ini = Encoding.Unicode.GetString(plan.Files.Single(f => f.Path.EndsWith("ofxr_bridge.ini")).Content).ReplaceLineEndings("\n");
    Require(plan.LaunchEnvironment["XR_ENABLE_API_LAYERS"].Split(';').Contains("XR_APILAYER_XRFrameBridge_diagnostic") && ini.Contains("enabled=0\n") && ini.Contains("d3d11_bridge=0\n"), "OFXR deployed in pass-through");
    Require(plan.LaunchEnvironment["DCSVR_DIAG_HOTKEY"] != "0:0", "the panel key works without frame generation");
    // Without the panel, nothing of OFXR.
    plan = service.Preview(draft with { HeadsetPanel = false }, new() { DcsExecutable = exe, OptionsPath = options, PimaxRuntime = runtime });
    Require(!plan.LaunchEnvironment["XR_ENABLE_API_LAYERS"].Contains("XRFrameBridge") && plan.LaunchEnvironment["DCSVR_DIAG_HOTKEY"] == "0:0", "no OFXR without frame generation or the panel");
});
Test("0.7: frame generation's cockpit exports and Far depth with Engine Optimizations off install the module in Perception-only mode", () =>
{
    var fg = new VrProfile { FrameGen = FrameGeneration.Nvidia, QuadViews = QuadProvider.QuadViewsFoveated };
    var ini = ConfigurationWriters.DcsQvCull(fg).ReplaceLineEndings("\n");
    Require(fg.UsesEngineModule && !fg.EngineModuleRequired && ini.Contains("PerceptionOnly=1\n") && ini.Contains("\nCockpitMaskExport=1\n") && ini.Contains("\nCockpitDepthExport=1\n") && ini.Contains("\nCockpitMotionExport=1\n")
        && ini.Contains("\nSymbologyExport=0\n") && ini.Contains("\nFarDepthExport=0\n") && ini.Contains("\nCockpitTrueIpd=0\n"), "frame generation alone: the three exports, nothing else");
    var far = ConfigurationWriters.DcsQvCull(fg with { FrameGen = FrameGeneration.Off, FarDepth = true }).ReplaceLineEndings("\n");
    Require((fg with { FrameGen = FrameGeneration.Off, FarDepth = true }).UsesEngineModule && far.Contains("PerceptionOnly=1\n") && far.Contains("\nFarDepthExport=1\n") && far.Contains("\nCockpitMaskExport=0\n"), "Far depth alone: its export only");
    Require(!(fg with { Desktop = true }).UsesEngineModule && !new VrProfile().UsesEngineModule && !(fg with { FrameGen = FrameGeneration.Off }).UsesEngineModule, "not for a desktop flight or with everything off");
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
Test("The in-headset panel without frame generation loads OFXR only to draw it: no generation, no D3D11 bridge", () =>
{
    var panelOnly = new VrProfile { FrameGen = FrameGeneration.Off, HeadsetPanel = true };
    Require(panelOnly.UsesHeadsetPanel && !new VrProfile { FrameGen = FrameGeneration.Off }.UsesHeadsetPanel && new VrProfile { FrameGen = FrameGeneration.Nvidia }.UsesHeadsetPanel, "who gets the panel");
    Require(!(panelOnly with { Desktop = true }).UsesHeadsetPanel, "never on a monitor");
    var ini = ConfigurationWriters.Ofxr(panelOnly with { ShowOverlay = true }).ReplaceLineEndings("\n");
    Require(ini.Contains("enabled=0\n") && ini.Contains("d3d11_bridge=0\n") && ini.Contains("position=off"), "pass-through OFXR: " + ini);
    var generating = ConfigurationWriters.Ofxr(new VrProfile { FrameGen = FrameGeneration.Nvidia }).ReplaceLineEndings("\n");
    Require(generating.Contains("enabled=1\n") && generating.Contains("d3d11_bridge=1\n"), "frame generation unchanged");
    Require(ProfileValidation.Validate(panelOnly with { DiagnosticOverlayKey = "Ctrl+Alt+F11" }).Any(i => i.Code.StartsWith("diagnostic-hotkey", StringComparison.Ordinal)), "the panel key is checked without frame generation too");
    Require(ini.Contains("logging_enabled=0\n") && ini.Contains("visibility_mask=0\n"), "no flight log, no visibility mask for the panel alone");
    Require(generating.Contains("logging_enabled=1\n") && generating.Contains("visibility_mask=1\n"), "frame generation keeps them");
    Require(!(panelOnly with { DiagnosticOverlayKey = "0:0", DiagnosticOverlayAtStart = false }).UsesHeadsetPanel && (panelOnly with { DiagnosticOverlayKey = "0:0", DiagnosticOverlayAtStart = true }).UsesHeadsetPanel, "a panel that can never show loads nothing");
    Require(ProfileValidation.Validate(panelOnly with { NeuralRendering = true, NeuralRuntimePath = "x.dll", NeuralToggleKey = NeuralHotkeys.DiagnosticDefault }).Any(i => i.Code == "hotkey-conflict"), "DLSS 5 and the panel cannot share a key without frame generation either");
});
Test("The update check asks GitHub at most every 6 hours unless forced, and offline keeps what it knew", () =>
{
    var state = Path.Combine(root, "updates/throttle"); var now = new DateTimeOffset(2026, 10, 11, 8, 0, 0, TimeSpan.Zero);
    var handler = new UrlFixtureHandler(new() { [Updates.ReleasesUrl] = Encoding.UTF8.GetBytes(ReleaseList(GitHubRelease("v0.5.7-preview"))) });
    var updates = new Updates(state, handler, () => now, "0.5.6-preview");
    Require(updates.Check().Result is { Error: null, Update.Version: "0.5.7-preview" } && handler.Requests.Count == 1);
    now = now.AddHours(5.9); Require(updates.Check().Result.Update?.Version == "0.5.7-preview" && handler.Requests.Count == 1, "within 6 hours the cached check answers");
    Require(updates.Check(force: true).Result.Update is not null && handler.Requests.Count == 2, "Check now always asks");
    now = now.AddHours(6.1); Require(updates.Check().Result.Update is not null && handler.Requests.Count == 3, "after 6 hours it asks again");
    Require(handler.Requests.All(r => r == Updates.ReleasesUrl) && handler.UserAgents.All(a => a.StartsWith("DcsControl/", StringComparison.Ordinal)), "only the release list, with a User-Agent");
    // Offline: an error, not an exception, and the update found before is kept.
    handler.Offline = true; now = now.AddHours(7);
    var offline = updates.Check().Result;
    Require(offline.Error is { Length: > 0 } && offline.Update?.Version == "0.5.7-preview" && offline.CheckedAt == now, "offline keeps the known update");
    // A failed check is tried again after 30 minutes, not 6 hours.
    handler.Offline = false; var asked = handler.Requests.Count;
    now = now.AddMinutes(20); Require(updates.Check().Result.Error is not null && handler.Requests.Count == asked, "a failed check is kept for a while");
    now = now.AddMinutes(15); Require(updates.Check().Result.Error is null && handler.Requests.Count == asked + 1, "a failed check is retried after 30 minutes");
    handler.Offline = true;
    Require(new Updates(Path.Combine(root, "updates/offline-first"), handler, () => now, "0.5.6-preview").Check().Result is { Update: null, Error: not null });
    // A new installed version starts over: the cache was for another version, and an update that is no longer newer is dropped.
    Require(new Updates(state, handler, () => now, "0.5.7-preview").Cached() is null);
    AtomicFile.WriteText(updates.CachePath, "{ not json"); Require(updates.Cached() is null && updates.Check().Result.Error is not null, "a damaged cache is ignored");
});
Test("Release signatures: ECDSA P-256 over SHA-256 in IEEE P1363 form, a changed file or signature is refused", () =>
{
    using var key = System.Security.Cryptography.ECDsa.Create(System.Security.Cryptography.ECCurve.NamedCurves.nistP256);
    var publicPem = key.ExportSubjectPublicKeyInfoPem(); var data = Encoding.UTF8.GetBytes("setup bytes");
    var signature = key.SignData(data, System.Security.Cryptography.HashAlgorithmName.SHA256, System.Security.Cryptography.DSASignatureFormat.IeeeP1363FixedFieldConcatenation);
    Require(signature.Length == 64 && Updates.Verify(new MemoryStream(data), signature, publicPem));
    var changed = (byte[])data.Clone(); changed[0] ^= 1; Require(!Updates.Verify(new MemoryStream(changed), signature, publicPem), "changed file");
    var forged = (byte[])signature.Clone(); forged[10] ^= 1; Require(!Updates.Verify(new MemoryStream(data), forged, publicPem), "changed signature");
    Require(!Updates.Verify(new MemoryStream(data), signature, Updates.PublicKeyPem), "another key");
    using var p384 = System.Security.Cryptography.ECDsa.Create(System.Security.Cryptography.ECCurve.NamedCurves.nistP384);
    Require(!Updates.Verify(new MemoryStream(data), new byte[96], p384.ExportSubjectPublicKeyInfoPem()), "only P-256");
    Require(Updates.ParseSignature(Encoding.ASCII.GetBytes(Convert.ToBase64String(signature) + "\r\n")).SequenceEqual(signature));
    Throws<InvalidDataException>(() => Updates.ParseSignature(Encoding.ASCII.GetBytes("not base64!")));
    Throws<InvalidDataException>(() => Updates.ParseSignature(Encoding.ASCII.GetBytes(Convert.ToBase64String(new byte[70]))));
});
Test("The embedded release key is an ECDSA P-256 public key (and no private key)", () =>
{
    using var key = System.Security.Cryptography.ECDsa.Create(); key.ImportFromPem(Updates.PublicKeyPem);
    Require(key.KeySize == 256 && (key.ExportParameters(false).Curve.Oid is { } curve && (curve.Value == "1.2.840.10045.3.1.7" || curve.FriendlyName is "nistP256" or "ECDSA_P256")) && !Updates.PublicKeyPem.Contains("PRIVATE", StringComparison.Ordinal));
    Throws<System.Security.Cryptography.CryptographicException>(() => key.ExportParameters(true));
});
Test("A downloaded setup is kept only when its signature verifies; otherwise it is deleted", () =>
{
    using var key = System.Security.Cryptography.ECDsa.Create(System.Security.Cryptography.ECCurve.NamedCurves.nistP256);
    var setup = Encoding.UTF8.GetBytes("MZ setup fixture"); var update = Updates.Select(ReleaseList(GitHubRelease("v0.5.7-preview")), "0.5.6-preview")! with { SetupBytes = setup.Length };
    var signature = Encoding.ASCII.GetBytes(Convert.ToBase64String(key.SignData(setup, System.Security.Cryptography.HashAlgorithmName.SHA256, System.Security.Cryptography.DSASignatureFormat.IeeeP1363FixedFieldConcatenation)));
    var handler = new UrlFixtureHandler(new() { [update.SetupUrl!] = setup, [update.SignatureUrl!] = signature });
    var downloads = Path.Combine(root, "updates/downloads");
    var updates = new Updates(Path.Combine(root, "updates/download-state"), handler, currentVersion: "0.5.6-preview", publicKeyPem: key.ExportSubjectPublicKeyInfoPem(), downloadRoot: downloads);
    var path = updates.Download(update).Result;
    Require(path == Path.GetFullPath(Path.Combine(downloads, "0.5.7-preview", "DcsControl-0.5.7-preview-Setup.exe")) && File.ReadAllBytes(path).SequenceEqual(setup) && updates.VerifyFile(path));
    File.WriteAllBytes(path, [.. setup, 0]); Require(!updates.VerifyFile(path), "a setup changed after the download is refused");
    // Signed with another key (or altered on the way): refused and nothing is left behind.
    var tampered = (byte[])setup.Clone(); tampered[3] ^= 1; handler.Answers[update.SetupUrl!] = tampered;
    var refused = false; try { updates.Download(update).Wait(); } catch (AggregateException e) when (e.InnerException is InvalidDataException) { refused = true; }
    Require(refused && Directory.GetFiles(downloads, "*", SearchOption.AllDirectories).Length == 0, "the refused setup and its signature are deleted");
    Require(Failure(new Updates(Path.Combine(root, "updates/download-state"), handler, downloadRoot: downloads).Download(update)) is InvalidDataException, "the embedded key refuses a setup signed with another key");
    // A release without a setup, or a size that does not match, never reaches the signature check.
    Require(Failure(updates.Download(update with { SetupUrl = null })) is InvalidOperationException);
    handler.Answers[update.SetupUrl!] = setup; Require(Failure(updates.Download(update with { SetupBytes = 5 })) is IOException);
    updates.CleanDownloads(); Require(!Directory.EnumerateFileSystemEntries(downloads).Any());
});
Test("The installer script ends a failure with its cause as the last line, which the setup's failure page shows", () =>
{
    var cli = System.Reflection.Assembly.GetExecutingAssembly().GetCustomAttributes(typeof(System.Reflection.AssemblyMetadataAttribute), false)
        .Cast<System.Reflection.AssemblyMetadataAttribute>().FirstOrDefault(a => a.Key == "DcsVrCliPath")?.Value;
    var powershell = Path.Combine(Environment.SystemDirectory, "WindowsPowerShell", "v1.0", "powershell.exe");
    if (cli is null || !File.Exists(cli)) { Skip("the CLI built with the tests was not found (" + (cli ?? "no DcsVrCliPath") + ")"); return; }
    if (!File.Exists(powershell)) { Skip("Windows PowerShell was not found"); return; }
    // A release folder as the setup unpacks it, without its manifest: the program refuses it.
    var release = Path.Combine(root, "installer-script", "release"); var files = Directory.CreateDirectory(Path.Combine(release, "files")).FullName;
    foreach (var file in Directory.EnumerateFiles(Path.GetDirectoryName(cli)!)) File.Copy(file, Path.Combine(files, Path.GetFileName(file)));
    var script = Path.Combine(Directory.CreateDirectory(Path.Combine(files, "scripts")).FullName, "installer.ps1");
    File.Copy(Path.Combine(workspace, "scripts", "installer.ps1"), script);
    // As the setup runs it: no window, output and errors appended to one log, whose last line is shown.
    (int Code, string[] Lines) Run(string name, string destination)
    {
        var log = Path.Combine(root, "installer-script", name + ".log");
        var start = new ProcessStartInfo(Path.Combine(Environment.SystemDirectory, "cmd.exe")) { UseShellExecute = false, CreateNoWindow = true,
            Arguments = $"/d /s /c \"\"{powershell}\" -NoProfile -NonInteractive -ExecutionPolicy Bypass -File \"{script}\" -Action Verify -Destination \"{destination}\" -NoShortcut > \"{log}\" 2>&1\"" };
        using var process = Process.Start(start)!;
        if (!process.WaitForExit(120000)) { process.Kill(true); throw new Exception("the installer script timed out"); }
        return (process.ExitCode, [.. File.ReadAllLines(log).Select(l => l.TrimEnd()).Where(l => l.Length > 0)]);
    }
    bool Plain(string[] lines) => lines.Length > 0 && !lines.Any(l => l.Contains("FullyQualifiedErrorId") || l.Contains("CategoryInfo") || l.TrimStart().StartsWith("+ ") || l.StartsWith("At "));
    // The program fails: its own message stays last.
    var direct = new ProcessStartInfo(Path.Combine(files, Path.GetFileName(cli))) { UseShellExecute = false, RedirectStandardError = true, RedirectStandardOutput = true, CreateNoWindow = true };
    foreach (var argument in new[] { "app-verify", "--source", release, "--destination", Path.Combine(root, "installer-script", "installed") }) direct.ArgumentList.Add(argument);
    string cause;
    using (var process = Process.Start(direct)!) { var error = process.StandardError.ReadToEndAsync(); process.StandardOutput.ReadToEnd(); Require(process.WaitForExit(120000) && process.ExitCode != 0); cause = error.Result.Trim(); }
    var refused = Run("refused", Path.Combine(root, "installer-script", "installed"));
    Require(cause.Length > 0 && !cause.Contains('\n') && refused.Code == 1 && Plain(refused.Lines) && refused.Lines[^1] == cause, cause + " / " + string.Join(" | ", refused.Lines));
    // The script itself fails (here a folder name Windows refuses): the cause, not PowerShell's error report.
    var thrown = Run("thrown", @"C:\dcs<control");
    Require(thrown.Code == 1 && Plain(thrown.Lines) && thrown.Lines[^1].Contains("path", StringComparison.OrdinalIgnoreCase), string.Join(" | ", thrown.Lines));
    Require(!Directory.Exists(Path.Combine(root, "installer-script", "installed")), "nothing was installed");
});
Test("The setup's failure page says this version is installed only after the program's own line", () =>
{
    var cli = System.Reflection.Assembly.GetExecutingAssembly().GetCustomAttributes(typeof(System.Reflection.AssemblyMetadataAttribute), false)
        .Cast<System.Reflection.AssemblyMetadataAttribute>().FirstOrDefault(a => a.Key == "DcsVrCliPath")?.Value;
    if (cli is null || !File.Exists(cli)) { Skip("the CLI built with the tests was not found (" + (cli ?? "no DcsVrCliPath") + ")"); return; }
    // What the setup looks for in its log before it says "installed, but its shortcuts ... may be missing".
    var setup = File.ReadAllText(Path.Combine(workspace, "native", "setup", "setup.cpp"));
    var declared = System.Text.RegularExpressions.Regex.Match(setup, "constexpr char kPlacedLine\\[\\] = \"([^\"]+)\";");
    Require(declared.Success && setup.Contains("ReadBytes(g_log, 1 << 16).find(kPlacedLine)"), "the setup decides by the program's line in this run's log");
    var line = declared.Groups[1].Value;
    (int Code, string Output, string Error) Install(string release, string destination)
    {
        var start = new ProcessStartInfo(cli) { UseShellExecute = false, RedirectStandardError = true, RedirectStandardOutput = true, CreateNoWindow = true };
        foreach (var argument in new[] { "app-install", "--source", release, "--destination", destination }) start.ArgumentList.Add(argument);
        using var process = Process.Start(start)!;
        var error = process.StandardError.ReadToEndAsync(); var output = process.StandardOutput.ReadToEnd();
        if (!process.WaitForExit(120000)) { process.Kill(true); throw new Exception("app-install timed out"); }
        return (process.ExitCode, output, error.Result);
    }
    var release = ReleaseFixture("placed-line", "9.9.9", "one"); var destination = Path.Combine(root, "placed-line-installed");
    var first = Install(release, destination);
    Require(first.Code == 0 && first.Output.Contains(line), "the program says when the files are in place: " + first.Output + first.Error);
    // The same version again over a file changed since: refused before anything is written. The ledger already names
    // this version, and the line is not there.
    File.AppendAllText(Path.Combine(destination, "readme.txt"), "edited");
    var refused = Install(release, destination);
    Require(refused.Code == 1 && !refused.Output.Contains(line) && !refused.Error.Contains(line) && refused.Error.Contains("Modified or missing application file retained")
        && File.ReadAllText(Path.Combine(destination, "installation.json")).Contains("9.9.9"), refused.Output + refused.Error);
});
Test("A setup that was ended leaves its unpacked package in the temporary folder: old ones are removed, nothing else", () =>
{
    var temp = Path.Combine(root, "updates/setup-leftovers"); var now = new DateTimeOffset(2026, 11, 16, 12, 0, 0, TimeSpan.Zero);
    string Folder(string name, TimeSpan age)
    {
        var folder = Directory.CreateDirectory(Path.Combine(temp, name)).FullName;
        File.WriteAllText(Path.Combine(Directory.CreateDirectory(Path.Combine(folder, "package", "files")).FullName, "DcsVr.Cli.exe"), "payload");
        File.SetAttributes(Path.Combine(folder, "package", "files", "DcsVr.Cli.exe"), FileAttributes.ReadOnly);
        var at = (now - age).UtcDateTime; Directory.SetCreationTimeUtc(folder, at); Directory.SetLastWriteTimeUtc(folder, at);
        return folder;
    }
    var stale = Folder("DcsControl-Setup-4242-987654321", TimeSpan.FromDays(3));
    var running = Folder("DcsControl-Setup-4243-987654999", TimeSpan.FromMinutes(5));
    var almost = Folder("DcsControl-Setup-4244-1", Updates.SetupLeftoverAge - TimeSpan.FromMinutes(1));
    var other = new[] { Folder("DcsControl-Setup-notes", TimeSpan.FromDays(30)), Folder("DcsControl-Setup-1-2-copy", TimeSpan.FromDays(30)), Folder("DcsControl-update", TimeSpan.FromDays(30)), Folder("DcsControl-Uninstall-1-2", TimeSpan.FromDays(30)) };
    var log = Path.Combine(temp, "DcsControl-Setup.log"); File.WriteAllText(log, "log"); File.SetLastWriteTimeUtc(log, (now - TimeSpan.FromDays(30)).UtcDateTime);
    var updates = new Updates(Path.Combine(root, "updates/setup-leftovers-state"), clock: () => now, downloadRoot: Path.Combine(temp, "DcsControl-update"));
    Require(updates.CleanSetupLeftovers(temp) == 1 && !Directory.Exists(stale), "the old working folder goes, read-only files included");
    Require(Directory.Exists(running) && Directory.Exists(almost), "a setup that may still be running is left alone");
    Require(other.All(Directory.Exists) && File.Exists(log), "only folders with a setup's own name");
    Require(updates.CleanSetupLeftovers(temp) == 0 && updates.CleanSetupLeftovers(Path.Combine(temp, "missing")) == 0);
});
Test("Release notes: the section of the running version, from its heading to the next", () =>
{
    var notes = "# 0.5.7 preview\r\n\r\n**New** in 0.5.7.\r\n- one\r\n\r\n# 0.5.6 preview\n\nSix.\n- a\n  - b\n\n# 0.5.5 preview\n\nFive.\n";
    Require(Updates.ReleaseNotesSection(notes, "0.5.7-preview") == "**New** in 0.5.7.\n- one" && Updates.ReleaseNotesSection(notes, "0.5.6-preview") == "Six.\n- a\n  - b");
    Require(Updates.ReleaseNotesSection(notes, "0.5.5-preview") == "Five." && Updates.ReleaseNotesSection(notes, "0.5.4-preview") is null && Updates.ReleaseNotesSection(notes, "garbage") is null);
    Require(Updates.ReleaseNotesSection("# 1.0.0\n\nFinal.", "1.0.0") == "Final." && Updates.ReleaseNotesSection("# 0.5.6 preview\n\n# 0.5.5 preview\nx", "0.5.6-preview") is null);
    var shipped = File.ReadAllText(Path.Combine(workspace, "docs/RELEASE_NOTES.md"));
    Require(Updates.ReleaseNotesSection(shipped, ProductInfo.Version) is { Length: > 100 }, "docs/RELEASE_NOTES.md has a section for " + ProductInfo.Version);
});
Test("The User Guide and the README name this version: the guide's version line, the newest New in, the downloads", () =>
{
    var version = ProductInfo.Version; var brief = ReleaseVersion.Parse(version)!.Short;
    var guide = File.ReadAllText(Path.Combine(workspace, "docs/USER_GUIDE.md")); var readme = File.ReadAllText(Path.Combine(workspace, "README.md"));
    var line = System.Text.RegularExpressions.Regex.Match(guide, @"\*\*Version ([0-9][^ ]*)");
    Require(line.Success && line.Groups[1].Value == version, "docs/USER_GUIDE.md says Version " + line.Groups[1].Value + ", the product is " + version);
    var newest = System.Text.RegularExpressions.Regex.Match(readme, @"\*\*New in ([0-9.]+):\*\*");
    Require(newest.Success && newest.Groups[1].Value == brief, "README.md's first New in is " + newest.Groups[1].Value + ", the product is " + brief);
    // Every setup and ZIP a pilot is told to download is this version's.
    foreach (var (name, text) in new[] { ("docs/USER_GUIDE.md", guide), ("README.md", readme) })
    {
        var downloads = System.Text.RegularExpressions.Regex.Matches(text, @"`DcsControl-([0-9][^`]*?)-(Setup\.exe|win-x64\.zip)`").Select(m => m.Groups[1].Value).Where(v => !v.Contains('<')).ToArray();
        Require(downloads.Length >= 2 && downloads.All(v => v == version), name + " names downloads of " + string.Join(", ", downloads.Distinct()) + ", the product is " + version);
    }
    // Not checked: the User Manual (PDF) link. The manual is made by hand for some releases only, so both files still
    // link the 0.6.5 PDF; the test only makes sure they link the same one.
    var manuals = System.Text.RegularExpressions.Regex.Matches(guide + readme, @"releases/download/v[^/]+/DcsControl-[0-9.]+-User-Manual\.pdf").Select(m => m.Value).Distinct().ToArray();
    Require(manuals.Length == 1, "One User Manual link in the guide and the README: " + string.Join(", ", manuals));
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
        ColorMode = ColorMode.Enhanced, QuadVerticalOffset = -10, FocusDlssPreset = 11, EngineDevPayloadPath = "C:/dev/p.dll", EngineDevIniPath = "C:/dev/p.ini" });
    var profiles = new[]
    {
        new VrProfile(), vr, vr with { Gaze = GazeMode.Fixed }, vr with { QuadViews = QuadProvider.None }, vr with { FrameGen = FrameGeneration.FidelityFx },
        vr with { EngineOptimizations = false }, vr with { PupilShift = false, DepthBoost = false, GazeDof = false, GVisionUseGaze = false }, vr with { Runtime = RuntimeKind.SboysSteamVr },
        // The keys written only for a non-default value that is not a switch (all switches on leaves them out).
        vr with { EngineDevMode = false, PanelGamut = 1, PeripheryDlssPreset = PeripheryDlssPreset.K, EngineShaderCachePrewarm = false, EngineShaderCompileWorkers = 2, EngineFastShaderPaths = false, BinauralExcludeContexts = "1", DepthBoostMinAglM = 150 },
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
        Add("Cheeky", ConfigurationWriters.Cheeky(p)); Add("DcsQvCull", ConfigurationWriters.DcsQvCull(p, "C:/cache", emulatedListsMatter: true)); // every key, as on an AMD PC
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
    // module's other keys are read back by its own invariant test; OFXR takes fixed sets. A component whose sources are
    // not here (an external checkout missing) is skipped.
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
    var missing = new List<string>();
    // Quad Views: its start-up parse (layer.cpp, external checkout) and the live reload's mirror (native/quadviews/dcsvr_live.h).
    var quad = new[] { Read("external/quadviews/openxr-api-layer/layer.cpp"), Read("native/quadviews/dcsvr_live.h") };
    if (quad[0] is null) missing.Add("Quad Views start-up parse (external/quadviews)");
    foreach (var text in quad.OfType<string>())
        foreach (System.Text.RegularExpressions.Match m in System.Text.RegularExpressions.Regex.Matches(text, @"name == ""(\w+)""\)\s*\{\s*(?:if \(!ToFloat\(value, f\)\) return false;\s*)?[^;{}]*?std::(clamp|max)\(([^;]*?)\);"))
        {
            var args = m.Groups[3].Value.Split(',');
            if (m.Groups[2].Value == "clamp" && args.Length == 3 && Bound(args[1]) is { } lo && Bound(args[2]) is { } hi) Range("QuadViews\t\t" + m.Groups[1].Value, lo, hi);
            else if (m.Groups[2].Value == "max" && args.Length == 2 && Bound(args[0]) is { } min) Range("QuadViews\t\t" + m.Groups[1].Value, min, double.MaxValue);
        }
    // The pupil shift layer: std::clamp(ini_float(L"Key", default, path[, L"Section"]), lo, hi).
    if (Read("native/pupil_shift/pupil_shift_layer.cpp") is { } pupil)
        foreach (System.Text.RegularExpressions.Match m in System.Text.RegularExpressions.Regex.Matches(pupil, @"std::clamp\(ini_float\(L""(\w+)"",\s*[^,()]+,\s*path(?:,\s*L""(\w+)"")?\),\s*([-\d.]+f?),\s*([-\d.]+f?)\)"))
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
    if (Read("external/cheeky/src/addon.cpp") is { } addon && Read("external/cheeky/src/settings.cpp") is { } stored)
    {
        var clamps = System.Text.RegularExpressions.Regex.Matches(stored, @"std::clamp\(\s*settings\.(\w+),\s*([-\d.]+F?),\s*([-\d.]+F?)\s*\)").Where(m => Bound(m.Groups[2].Value) is not null && Bound(m.Groups[3].Value) is not null)
            .GroupBy(m => m.Groups[1].Value).ToDictionary(g => g.Key, g => (Bound(g.First().Groups[2].Value)!.Value, Bound(g.First().Groups[3].Value)!.Value));
        foreach (System.Text.RegularExpressions.Match m in System.Text.RegularExpressions.Regex.Matches(addon, @"get_config_value\(\s*nullptr,\s*config_section,\s*""(\w+)"",\s*settings\.(\w+)\s*\)"))
            if (clamps.TryGetValue(m.Groups[2].Value, out var c)) Range("Cheeky\tCheekyFoveatedDLSS\t" + m.Groups[1].Value, c.Item1, c.Item2);
    }
    else missing.Add("Cheeky (external/cheeky)");
    var vr = AllOn(new VrProfile { FrameGen = FrameGeneration.Nvidia, QuadViews = QuadProvider.QuadViewsFoveated, Gaze = GazeMode.EyeTracked, Runtime = RuntimeKind.Pimax, ColorMode = ColorMode.Enhanced });
    VrProfile[] bases = [vr, vr with { DepthBoostMode = DepthBoostMode.Enhanced, Gaze = GazeMode.Fixed }, vr with { QuadViews = QuadProvider.None }];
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
    Require(accepted > 500 && Count("QuadViews") >= (quad[0] is null ? 10 : 15) && Count("PupilShift") >= 15 && Count("DcsQvCull") >= 25 && (missing.Any(m => m.StartsWith("Cheeky")) || Count("Cheeky") >= 15),
        $"too few values checked: {accepted} accepted; keys QuadViews {Count("QuadViews")}, PupilShift {Count("PupilShift")}, DcsQvCull {Count("DcsQvCull")}, Cheeky {Count("Cheeky")}");
    Require(problems.Count == 0, string.Join("\n", problems.Distinct().Take(30)));
    if (missing.Count > 0) Skip("sources not here, not checked: " + string.Join(", ", missing));
});
Test("The engine module's invariant fixtures are what the app writes for every Engine option off and on (native/dcsqvcull/test/app_ini)", () =>
{
    // The DcsQvCull.ini the app writes with Engine Optimizations on and every Engine-page option off (GitHub #28: that
    // must be stock DCS), and with every option on. The engine module's offline tests (test/invariants_test.h) load both
    // through its own LoadConfig: all off = no engine part configured; all on = every value read as written; kill
    // switch = nothing requested. DCSVR_UPDATE_WRITTEN_KEYS=1 rewrites them, like scripts/written-keys.txt.
    // Off: every Engine-page switch off, nothing else. On: every switch of the profile on (the perception, colour and
    // VrFx keys too) and the non-switch options that add keys. Developer mode (a payload and ini built elsewhere, every
    // constant written) and the parked Three views are not options.
    static VrProfile Engine(bool on)
    {
        object o = on ? new VrProfile { EngineOptimizations = true, BoostPrefetch = PrefetchFix.Skip, FrameGen = FrameGeneration.Nvidia, QuadViews = QuadProvider.QuadViewsFoveated,
                Gaze = GazeMode.EyeTracked, Runtime = RuntimeKind.Pimax, ColorMode = ColorMode.Enhanced, PanelGamut = 1, PeripheryDlssPreset = PeripheryDlssPreset.K, FocusDlssPreset = 11, EngineShaderCompileWorkers = 2 }
            : new VrProfile { EngineOptimizations = true, BoostPrefetch = PrefetchFix.Off };
        foreach (var prop in typeof(VrProfile).GetProperties().Where(x => x.PropertyType == typeof(bool) && x.SetMethod is { IsPublic: true } && (on || x.Name.StartsWith("Engine", StringComparison.Ordinal))
            && x.Name is not (nameof(VrProfile.EngineOptimizations) or nameof(VrProfile.EngineDevMode) or nameof(VrProfile.EngineThreeViews) or nameof(VrProfile.Desktop))))
            prop.SetValue(o, on);
        // The pilot's choice (null is automatic, off on the tests' NVIDIA card).
        typeof(VrProfile).GetProperty(nameof(VrProfile.EngineRecordersEmulatedLists))!.SetValue(o, on);
        return (VrProfile)o;
    }
    // [Model] ShadowRecorderHelpers follows this PC's processor count: the fixture holds the value for more than 8. Written as on a PC
    // without driver command lists (AMD), so [Model] RecordersEmulatedLists is in the all-on fixture.
    static string Fixture(VrProfile p) => System.Text.RegularExpressions.Regex.Replace(ConfigurationWriters.DcsQvCull(p, emulatedListsMatter: true).ReplaceLineEndings("\n"), @"(?m)^ShadowRecorderHelpers=\d+$", "ShadowRecorderHelpers=3");
    var folder = Path.Combine(workspace, "native/dcsqvcull/test/app_ini");
    var stale = new List<string>();
    foreach (var (name, profile) in new[] { ("engine_all_off.ini", Engine(false)), ("engine_all_on.ini", Engine(true)) })
    {
        var text = Fixture(profile); var path = Path.Combine(folder, name);
        if (Environment.GetEnvironmentVariable("DCSVR_UPDATE_WRITTEN_KEYS") == "1") { Directory.CreateDirectory(folder); File.WriteAllText(path, text); }
        if (!File.Exists(path) || File.ReadAllText(path).ReplaceLineEndings("\n") != text) stale.Add(name);
    }
    Require(stale.Count == 0, "native/dcsqvcull/test/app_ini is not what the writer emits (run the tests with DCSVR_UPDATE_WRITTEN_KEYS=1): " + string.Join(", ", stale));
    var off = Fixture(Engine(false));
    Require(off.Contains("\nChainFast=0\n") && off.Contains("\nShaderFast=0") && off.Contains("PerceptionOnly=0") && !off.Contains("EarlyShaders") && !off.Contains("SkipHiddenWater"), "all off writes the #28 keys 0 and no 0.7 opt-in key:\n" + off);
});
Test("The OpenXR runtime of another headset is named (Varjo, Meta, Virtual Desktop, WMR); Pimax's and SteamVR's are not 'other'", () =>
{
    Require(OpenXrRuntimeNames.Other(@"C:\Program Files\Pimax\Runtime\PiOpenXR_64.json") is null && OpenXrRuntimeNames.Other(@"D:\Steam\steamapps\common\SteamVR\steamxr_win64.json") is null && OpenXrRuntimeNames.Other(null) is null);
    Require(OpenXrRuntimeNames.Other(@"C:\Program Files\Varjo\varjo-openxr\VarjoOpenXR.json") == "Varjo" && OpenXrRuntimeNames.Other(@"C:\Program Files\Oculus\Support\oculus-runtime\oculus_openxr_64.json") == "Meta (Oculus)");
    Require(OpenXrRuntimeNames.Other(@"C:\Program Files\Virtual Desktop Streamer\OpenXR\virtualdesktop-openxr.json") == "Virtual Desktop (VDXR)" && OpenXrRuntimeNames.Other(@"C:\Windows\system32\MixedRealityRuntime.json") == "Windows Mixed Reality");
    Require(OpenXrRuntimeNames.Other(@"E:\Tools\SomeRuntime\some_runtime.json") == "some_runtime", "an unknown runtime by its file name");
    Require(new InventorySnapshot { ActiveRuntime = @"C:\Program Files\Varjo\varjo-openxr\VarjoOpenXR.json" }.OtherOpenXrRuntime == "Varjo" && JsonData.Serialize(new InventorySnapshot { ActiveRuntime = "x/VarjoOpenXR.json" }).Replace(" ", "").Contains("\"otherOpenXrRuntime\":\"Varjo\""), "the interface gets it with the inventory");
});
Test("DLSS 5 focus: a central area is round with a round focus, and the focus preset reaches Cheeky", () =>
{
    var focus = new VrProfile { NeuralRendering = true, QuadViews = QuadProvider.QuadViewsFoveated, QuadFocusAdapter = true, NeuralFocusArea = 90, FocusDlssPreset = 11 };
    var ini = ConfigurationWriters.Cheeky(focus);
    Require(focus.UsesCentralNeuralArea && (!focus.QuadRoundFocus || ini.Contains("NrRoundness=1")) && ini.Contains("NrWidth=0.9") && ini.Contains("CenterPreset=11"), ini);
    Require(ConfigurationWriters.Cheeky(focus with { FocusDlssPreset = 0 }).Contains("CenterPreset=0"));
    Require(ProfileValidation.Validate(focus with { FocusDlssPreset = 10 }).Any(i => i.Code == "focus-preset"), "J is not offered");
});
Test("autoexec.cfg: HUD_MFD_after_DLSS is found only on a live line", () =>
{
    Require(FramePacing.HudAfterDlss("max_fps = 90\nHUD_MFD_after_DLSS = true\n") && FramePacing.HudAfterDlss("options.graphics.HUD_MFD_after_DLSS=true"));
    Require(!FramePacing.HudAfterDlss("-- HUD_MFD_after_DLSS = true") && !FramePacing.HudAfterDlss("HUD_MFD_after_DLSS = false") && !FramePacing.HudAfterDlss(""));
    Require(!FramePacing.HudAfterDlss("--[[\nHUD_MFD_after_DLSS = true\n--]]"), "inside a block comment");
    Require(!FramePacing.HudAfterDlss("HUD_MFD_after_DLSS = true\nHUD_MFD_after_DLSS = false"), "the last assignment wins");
});
Test("Far depth and Periphery stability run only with the bundled Quad Views provider, never an alternative one", () =>
{
    var bundled = new VrProfile { QuadViews = QuadProvider.QuadViewsFoveated, FarDepth = true, PeripheryStability = true, EngineOptimizations = true };
    Require(bundled.UsesBundledQuadViews && bundled.UsesFarDepth && bundled.UsesPeripheryStability);
    var other = bundled with { QuadViewsLayerDirectory = "D:/Other Quad Views" };
    Require(!other.UsesBundledQuadViews && !other.UsesFarDepth && !other.UsesPeripheryStability, "An alternative provider has neither pass");
    Require(ProfileValidation.Validate(other).Any(i => i.Message.Contains("Far depth", StringComparison.Ordinal)), "and the checks say so");
});
Test("Engine settings: Cache distant shadows is off by default and written explicitly either way", () =>
{
    // Framegen's cockpit mask: exported only with frame generation (the module still waits for the layer's heartbeat).
    Require(ConfigurationWriters.DcsQvCull(new VrProfile { EngineOptimizations = true, FrameGen = FrameGeneration.Nvidia }).Contains("CockpitMaskExport=1")
        && ConfigurationWriters.DcsQvCull(new VrProfile { EngineOptimizations = true }).Contains("CockpitMaskExport=0"), "Cockpit mask follows Framegen");
    Require(ConfigurationWriters.DcsQvCull(new VrProfile { EngineOptimizations = true, FrameGen = FrameGeneration.Nvidia }) is var fg && fg.Contains("CockpitDepthExport=1") && fg.Contains("CockpitMotionExport=1")
        && ConfigurationWriters.DcsQvCull(new VrProfile { EngineOptimizations = true }).Contains("CockpitMotionExport=0"), "Depth and motion follow Framegen");
    var stock = ConfigurationWriters.DcsQvCull(new VrProfile { EngineOptimizations = true }).ReplaceLineEndings("\n");
    Require(stock.Contains("[Shadows]\nCascadeCache=0\n"), "Off by default, written");
    var on = ConfigurationWriters.DcsQvCull(new VrProfile { EngineOptimizations = true, EngineShadowCache = true }).ReplaceLineEndings("\n");
    Require(on.Contains("[Shadows]\nCascadeCache=1\n") && !on.Contains("CascadeCacheMask") && !on.Contains("CascadeCacheMaxAge"), "On when chosen; the sub-keys keep the module's defaults");
});
Test("Engine settings 0.7: Skip hidden water and Skip unused effects are written only when on and usable; Three views never", () =>
{
    var engine = new VrProfile { EngineOptimizations = true, FrameGen = FrameGeneration.Off, QuadViews = QuadProvider.QuadViewsFoveated };
    var off = ConfigurationWriters.DcsQvCull(engine).ReplaceLineEndings("\n");
    Require(!off.Contains("ThreeViews") && !off.Contains("[Views]") && !off.Contains("SkipHiddenWater") && !off.Contains("[Water]") && !off.Contains("EarlyShaders"), "Off: the file is as before");
    var on = ConfigurationWriters.DcsQvCull(engine with { EngineWaterSkip = true, EngineIdleEffectSkip = true }).ReplaceLineEndings("\n");
    Require(on.Contains("\n[Water]\n") && on.Contains("\nSkipHiddenWater=3\n"), "Skip hidden water: the no-submit mode");
    var d3d = on[on.IndexOf("[D3D]\n", StringComparison.Ordinal)..on.IndexOf("[Shadows]", StringComparison.Ordinal)];
    Require(d3d.Contains("\nEarlyShaders=3\n"), "Skip unused effects: both early-shader skips, in [D3D]");
    Require(on.Split('\n').Count(l => l is "[Water]" or "[D3D]") == 2, "One section of each name (GetPrivateProfile reads the first)");
    var perceptionOnly = ConfigurationWriters.DcsQvCull(engine with { EngineOptimizations = false, EngineWaterSkip = true, EngineIdleEffectSkip = true });
    Require(!perceptionOnly.Contains("SkipHiddenWater") && !perceptionOnly.Contains("EarlyShaders"), "Engine parts: not with the engine off");
    Require(LiveSettings.Find("engineThreeViews") is null && LiveSettings.Find("engineWaterSkip") is not null && LiveSettings.Find("engineIdleEffectSkip") is not null
        && LiveSettings.IsLiveKey(LiveSettings.EngineFile, "Water.SkipHiddenWater", null, "3") && LiveSettings.IsLiveKey(LiveSettings.EngineFile, "D3D.EarlyShaders", "3", null), "Live like the other engine parts");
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
        Require(!ini.Contains("ThreeViews") && !ini.Contains("[Views]"), "No [Views] ThreeViews key from the app");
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
        && !loaded.EngineWaterSkip && !loaded.EngineIdleEffectSkip, "the off-by-default 0.7 settings are off");
    Require(loaded.QuadSaccadeTail == defaults.QuadSaccadeTail && loaded.QuadLostGazeEase == defaults.QuadLostGazeEase
        && loaded.EngineFastShaderPaths == defaults.EngineFastShaderPaths, "the on-by-default 0.7 settings take the 0.7 defaults");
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
Test("CPU Boost: processes changed by a helper that was ended are restored at the next start, only the same process", () =>
{
    var state = PathPolicy.UnderRoot(root, "boost-ledger/state"); Directory.CreateDirectory(Path.Combine(state, "boost"));
    using var self = Process.GetCurrentProcess();
    var before = self.PriorityClass;
    try
    {
        self.PriorityClass = ProcessPriorityClass.BelowNormal;
        var start = self.StartTime.Ticks; var affinity = (ulong)(long)self.ProcessorAffinity;
        // What a helper recorded before it was ended: this process, and one whose PID came back as another process.
        var ledger = new[] { new BoostChange(self.Id, self.ProcessName, start, affinity, "Normal", affinity, "BelowNormal"),
                             new BoostChange(self.Id, self.ProcessName, start - 1, affinity, "High", affinity, "BelowNormal") };
        AtomicFile.WriteText(BoostRuntime.LedgerPath(state), JsonData.Serialize(ledger));
        Require(BoostRuntime.RestoreLeftoverProcesses(state) == 1, "Only the same process (PID and start time) is restored");
        self.Refresh();
        Require(self.PriorityClass == ProcessPriorityClass.Normal, "Its original priority is back");
        Require(!File.Exists(BoostRuntime.LedgerPath(state)) && BoostRuntime.RestoreLeftoverProcesses(state) is null, "The record is gone; a second start does nothing");
    }
    finally { self.PriorityClass = before; }
});
Test("Import: a JSON file that is not a DCS Control profile is refused with a plain message", () =>
{
    var service = new ControlService(root, Path.Combine(root, "import-json/state"));
    var report = Make("import-json/dcs-control-report.json", "{\"schemaVersion\":1,\"version\":\"0.5.10-preview\",\"inventory\":{}}");
    try { service.LoadProfile(report); throw new Exception("A report was imported as a profile"); }
    catch (InvalidDataException e) { Require(e.Message.Contains("not a DCS Control profile"), e.Message); }
});
// --- Go back to the previous version: what was replaced, the settings copies, the earlier setup, no nag (no network) ---
// A state folder as a version leaves it: the draft, presets and the active preset's name.
string RollbackState(string name, string draft, params (string Preset, string Text)[] presets)
{
    var state = Path.Combine(root, "rollback", name, "state"); Directory.CreateDirectory(state);
    File.WriteAllText(Path.Combine(state, "draft.json"), draft);
    foreach (var (preset, text) in presets) { Directory.CreateDirectory(Path.Combine(state, "presets")); File.WriteAllText(Path.Combine(state, "presets", preset), text); }
    return state;
}
string? StateText(string state, string relative) => File.Exists(Path.Combine(state, relative)) ? File.ReadAllText(Path.Combine(state, relative)) : null;
Test("An installation records the version it replaced and copies that version's settings; a reinstall, a first install and a scratch install do not", () =>
{
    var six = ReleaseFixture("rollback-record-6", "0.6.6-preview", "six"); var seven = ReleaseFixture("rollback-record-7", "0.6.7-preview", "seven");
    var target = Path.Combine(root, "rollback/record/app"); var installer = new ApplicationInstaller(target);
    var state = RollbackState("record", "draft-6", ("Day.json", "day-6"), ("active.txt", "Day"));
    installer.Install(six, stateRoot: state);
    Require(new Rollback(state, target, "0.6.6-preview").Recorded is null && !Directory.Exists(Path.Combine(state, "versions")) && installer.InstalledVersion() == "0.6.6-preview", "a first install replaced nothing");
    Require(new Rollback(state, target, "0.6.6-preview").Target() is { Version: null, Reason: null }, "nothing on record: the previous release is looked up when asked");
    installer.Install(seven, stateRoot: state);
    var record = new Rollback(state, target, "0.6.7-preview").Recorded;
    Require(record is { Version: "0.6.6-preview", ReplacedBy: "0.6.7-preview" } && File.Exists(Path.Combine(target, ".installer", "previous.json")), "the update records what it replaced");
    Require(StateText(state, "versions/0.6.6-preview/draft.json") == "draft-6" && StateText(state, "versions/0.6.6-preview/presets/Day.json") == "day-6" && StateText(state, "versions/0.6.6-preview/presets/active.txt") == "Day", "the settings as 0.6.6 left them");
    Require(StateText(state, "draft.json") == "draft-6" && new Rollback(state, target, "0.6.7-preview").HasSnapshot("0.6.6-preview") && new Rollback(state, target, "0.6.7-preview").SetAside() is null, "the state itself is untouched; nothing is set aside");
    File.WriteAllText(Path.Combine(state, "draft.json"), "draft-7");
    installer.Install(seven, stateRoot: state);
    Require(new Rollback(state, target, "0.6.7-preview").Recorded == record && StateText(state, "versions/0.6.6-preview/draft.json") == "draft-6", "a reinstall of the same version changes neither");
    // A test installation (no state folder given) records the version, never copies settings.
    var scratch = Path.Combine(root, "rollback/record/scratch"); var other = RollbackState("record-scratch", "mine");
    new ApplicationInstaller(scratch).Install(six); new ApplicationInstaller(scratch).Install(seven);
    Require(new Rollback(other, scratch, "0.6.7-preview").Target().Version == "0.6.6-preview" && !Directory.Exists(Path.Combine(other, "versions")) && !new ApplicationInstaller(scratch).IsRegistered(), "a scratch folder is not the pilot's installation");
    Require(installer.Uninstall().Complete && !File.Exists(Rollback.RecordPath(target)), "uninstall removes the record");
});
Test("One step back: the earlier files and the settings copy return, newer settings are kept aside and presets come back with the next update", () =>
{
    var six = ReleaseFixture("rollback-back-6", "0.6.6-preview", "six"); var seven = ReleaseFixture("rollback-back-7", "0.6.7-preview", "seven");
    var target = Path.Combine(root, "rollback/back/app"); var installer = new ApplicationInstaller(target);
    var state = RollbackState("back", "draft-6", ("Day.json", "day-6"), ("active.txt", "Day"));
    var settings = new AppSettingsStore(state); var now = new DateTimeOffset(2026, 11, 15, 12, 0, 0, TimeSpan.Zero);
    installer.Install(six, stateRoot: state); installer.Install(seven, stateRoot: state);
    // 0.6.7 in use: a draft with a setting 0.6.6 refuses, a changed preset, a new one, another active preset.
    File.WriteAllText(Path.Combine(state, "draft.json"), "draft-7 headsetPanelPosition"); File.WriteAllText(Path.Combine(state, "presets", "Day.json"), "day-7");
    File.WriteAllText(Path.Combine(state, "presets", "Night.json"), "night-7"); File.WriteAllText(Path.Combine(state, "presets", "active.txt"), "Night");
    settings.Save(new(true, "0.6.7-preview"));
    var rollback = new Rollback(state, target, "0.6.7-preview", () => now.AddDays(400));
    Require(rollback.Target() is { Version: "0.6.6-preview", Reason: null }, "one step back is the recorded version");
    var pending = rollback.Prepare("0.6.6-preview", settings);
    Require(StateText(state, "draft.json") == "draft-6" && StateText(state, "presets/Day.json") == "day-6" && StateText(state, "presets/active.txt") == "Day" && StateText(state, "presets/Night.json") is null, "0.6.6 gets the state it can read");
    var aside = Path.Combine(state, "versions", "0.6.7-preview");
    Require(pending.SetAside == "0.6.7-preview" && StateText(aside, "draft.json") == "draft-7 headsetPanelPosition" && StateText(aside, "presets/Day.json") == "day-7" && StateText(aside, "presets/Night.json") == "night-7" && StateText(aside, "presets/active.txt") == "Night", "the newer settings are kept aside, whole");
    Require(settings.Load() is { SkippedVersion: "0.6.7-preview", LastSeenVersion: "0.6.6-preview", CheckForUpdates: true }, "the version left is remembered; What's new of the earlier one stays closed");
    Require(new Updates(state, currentVersion: "0.6.6-preview", clock: () => now.AddDays(400).AddHours(1)).Cached() is { Update: null, Error: null }, "the earlier build finds a fresh check: quiet for its 6 hours");
    // The earlier version's setup runs its installer over this installation (the installer is unchanged since 0.6.3).
    installer.Install(six);
    Require(File.ReadAllText(Path.Combine(target, "app.bin")) == "six" && installer.InstalledVersion() == "0.6.6-preview" && Journals(installer) == 1 && Backups(installer) == 0, "the previous files are back");
    var earlier = new Rollback(state, target, "0.6.6-preview", () => now.AddDays(401));
    Require(earlier.Reconcile(settings) is { Undone: false, ReturnedPresets.Count: 0 } && StateText(state, "draft.json") == "draft-6" && StateText(state, "presets/Night.json") is null && settings.Load().SkippedVersion == "0.6.7-preview", "the earlier version keeps its state; newer presets stay aside");
    Require(earlier.Target() is { Version: null, Reason: { } why } && why.Contains("already went back") && earlier.SetAside()?.Version == "0.6.7-preview" && earlier.SetAside()?.Folder == Path.GetFullPath(aside), "one step only, and the kept settings are findable");
    // Flying on 0.6.6, then the update again: what was changed meanwhile wins, presets saved in 0.6.7 return.
    File.WriteAllText(Path.Combine(state, "presets", "Day.json"), "day-6b");
    installer.Install(seven, stateRoot: state);
    var again = new Rollback(state, target, "0.6.7-preview", () => now.AddDays(402));
    var reconciled = again.Reconcile(settings);
    Require(!reconciled.Undone && reconciled.ReturnedPresets.SequenceEqual(["Night"]) && StateText(state, "presets/Night.json") == "night-7" && StateText(state, "presets/Day.json") == "day-6b" && StateText(state, "draft.json") == "draft-6", "presets saved since return; nothing is overwritten");
    Require(settings.Load().SkippedVersion is null && again.Reconcile(settings).ReturnedPresets.Count == 0 && again.SetAside() is null && StateText(aside, "draft.json") == "draft-7 headsetPanelPosition", "returned once; the set-aside copy stays");
    Require(StateText(state, "versions/0.6.6-preview/presets/Day.json") == "day-6b" && again.Target().Version == "0.6.6-preview", "the copy of 0.6.6's settings is the newest one");
    // A later update copies 0.6.7's settings again: the copy set aside is renamed, never deleted.
    Rollback.Snapshot(state, "0.6.7-preview", setAside: false, now.AddDays(403));
    var keptFolders = Directory.GetDirectories(Path.Combine(state, "versions"), "0.6.7-preview kept *");
    Require(keptFolders.Length == 1 && StateText(keptFolders[0], "draft.json") == "draft-7 headsetPanelPosition" && StateText(aside, "draft.json") == "draft-6", "set-aside settings survive later copies");
});
Test("A going back that did not happen is undone at the next start; without a settings copy the earlier version starts from its defaults", () =>
{
    var six = ReleaseFixture("rollback-undo-6", "0.6.6-preview", "six"); var seven = ReleaseFixture("rollback-undo-7", "0.6.7-preview", "seven");
    var target = Path.Combine(root, "rollback/undo/app"); var installer = new ApplicationInstaller(target);
    var state = RollbackState("undo", "draft-6", ("Day.json", "day-6"));
    var settings = new AppSettingsStore(state);
    installer.Install(six, stateRoot: state); installer.Install(seven, stateRoot: state);
    File.WriteAllText(Path.Combine(state, "draft.json"), "draft-7"); File.WriteAllText(Path.Combine(state, "presets", "Night.json"), "night-7");
    settings.Save(new(false, "0.6.7-preview")); File.WriteAllText(Path.Combine(state, "updates.json"), "{}");
    // A settings file that cannot be read: nothing moves.
    var content = File.ReadAllText(settings.Path); File.WriteAllText(settings.Path, "{ damaged");
    Throws<IOException>(() => new Rollback(state, target, "0.6.7-preview").Prepare("0.6.6-preview", settings));
    Require(StateText(state, "draft.json") == "draft-7" && !Directory.Exists(Path.Combine(state, "versions", "0.6.7-preview")), "refused before anything moved");
    File.WriteAllText(settings.Path, content);
    var rollback = new Rollback(state, target, "0.6.7-preview");
    rollback.Prepare("0.6.6-preview", settings);
    Require(StateText(state, "draft.json") == "draft-6" && StateText(state, "presets/Night.json") is null);
    // An unzipped copy of 0.6.7 started meanwhile is not the installation that is going back: it leaves everything.
    Require(new Rollback(state, null, "0.6.7-preview").Reconcile(settings) is { Undone: false } && StateText(state, "draft.json") == "draft-6" && File.Exists(Path.Combine(state, "versions", "going-back.json"))
        && settings.Load().SkippedVersion == "0.6.7-preview" && StateText(state, "versions/0.6.7-preview/presets/Night.json") == "night-7", "an unzipped copy does not undo the installation's going back");
    // The setup failed or was closed: 0.6.7 starts again, nothing was installed since.
    Require(new Rollback(state, target, "0.6.7-preview").Reconcile(settings) is { Undone: true } && StateText(state, "draft.json") == "draft-7" && StateText(state, "presets/Night.json") == "night-7" && StateText(state, "presets/Day.json") == "day-6", "the settings are back as they were");
    Require(settings.Load() == new AppSettings(false, "0.6.7-preview") && !Directory.Exists(Path.Combine(state, "versions", "0.6.7-preview")) && !File.Exists(Path.Combine(state, "versions", "going-back.json")) && !File.Exists(Path.Combine(state, "updates.json")), "no skipped version, nothing left aside");
    Require(new Rollback(state, target, "0.6.7-preview").Reconcile(settings) is { Undone: false, ReturnedPresets.Count: 0 } && StateText(state, "versions/0.6.6-preview/draft.json") == "draft-6", "the next start changes nothing; the copy for going back is still there");
    // No copy of the earlier version's settings (installed before this feature, or outside the pilot's installation).
    Directory.Delete(Path.Combine(state, "versions", "0.6.6-preview"), true);
    Require(!rollback.HasSnapshot("0.6.6-preview"));
    var fresh = rollback.Prepare("0.6.6-preview", settings);
    Require(StateText(state, "draft.json") is null && Directory.GetFiles(Path.Combine(state, "presets")).Length == 0 && StateText(state, "versions/0.6.7-preview/presets/Night.json") == "night-7", "defaults for the earlier version, everything kept aside");
    rollback.Undo(fresh, settings);
    Require(StateText(state, "draft.json") == "draft-7" && StateText(state, "presets/Night.json") == "night-7" && settings.Load().SkippedVersion is null, "undone right away when the setup cannot start");
});
Test("Going back, then uninstalling and installing the newer version afresh: what the earlier version saved is kept, its presets return", () =>
{
    var six = ReleaseFixture("rollback-fresh-6", "0.6.6-preview", "six"); var seven = ReleaseFixture("rollback-fresh-7", "0.6.7-preview", "seven");
    var target = Path.Combine(root, "rollback/fresh/app"); var installer = new ApplicationInstaller(target);
    var state = RollbackState("fresh", "draft-6", ("Day.json", "day-6")); var settings = new AppSettingsStore(state);
    installer.Install(six, stateRoot: state); installer.Install(seven, stateRoot: state);
    File.WriteAllText(Path.Combine(state, "draft.json"), "draft-7"); File.WriteAllText(Path.Combine(state, "presets", "Night.json"), "night-7"); settings.Save(new(false, "0.6.7-preview"));
    var went = new DateTimeOffset(2026, 11, 20, 10, 0, 0, TimeSpan.Zero);
    new Rollback(state, target, "0.6.7-preview", () => went).Prepare("0.6.6-preview", settings);
    // 0.6.6 runs for a while, then is uninstalled and 0.6.7 installed afresh: nothing says an installation replaced it
    // (0.6.6's setup knows nothing about going back, so it leaves the note of it where it is).
    installer.Install(six);
    File.WriteAllText(Path.Combine(state, "draft.json"), "draft-6b"); File.WriteAllText(Path.Combine(state, "presets", "Dusk.json"), "dusk-6");
    Require(installer.Uninstall().Complete); installer.Install(seven, stateRoot: state);
    Require(new Rollback(state, target, "0.6.7-preview").Recorded is null, "a first installation has no note");
    var back = new Rollback(state, target, "0.6.7-preview", () => went.AddDays(3));
    Require(back.Reconcile(settings) is { Undone: true } && StateText(state, "draft.json") == "draft-7" && StateText(state, "presets/Night.json") == "night-7", "0.6.7's own settings are back");
    var kept = Directory.GetDirectories(Path.Combine(state, "versions"), "0.6.6-preview kept *").Single();
    Require(File.ReadAllText(Path.Combine(kept, "draft.json")) == "draft-6b" && File.ReadAllText(Path.Combine(kept, "presets", "Dusk.json")) == "dusk-6" && !File.Exists(Path.Combine(kept, "presets", "Day.json")), "what 0.6.6 saved since is kept, and only that");
    Require(back.Reconcile(settings) is { Undone: false } again && again.ReturnedPresets.SequenceEqual(["Dusk"]) && StateText(state, "presets/Dusk.json") == "dusk-6" && StateText(state, "draft.json") == "draft-7", "its new preset returns at the next start; nothing is overwritten");
});
Test("Updating again after going back never undoes it, even when the installer's note could not be written", () =>
{
    var six = ReleaseFixture("rollback-again-6", "0.6.6-preview", "six"); var seven = ReleaseFixture("rollback-again-7", "0.6.7-preview", "seven");
    var target = Path.Combine(root, "rollback/again/app"); var installer = new ApplicationInstaller(target);
    var state = RollbackState("again", "draft-6", ("Day.json", "day-6")); var settings = new AppSettingsStore(state);
    installer.Install(six, stateRoot: state); installer.Install(seven, stateRoot: state);
    File.WriteAllText(Path.Combine(state, "draft.json"), "draft-7"); settings.Save(new(false, "0.6.7-preview"));
    new Rollback(state, target, "0.6.7-preview").Prepare("0.6.6-preview", settings);
    // 0.6.6's own setup (it leaves the note of the going back), a flight's worth of edits, then the update again.
    installer.Install(six);
    File.WriteAllText(Path.Combine(state, "draft.json"), "draft-6b"); File.WriteAllText(Path.Combine(state, "presets", "Dusk.json"), "dusk-6");
    Require(File.Exists(Path.Combine(state, "versions", "going-back.json")));
    installer.Install(seven, stateRoot: state);
    Require(!File.Exists(Path.Combine(state, "versions", "going-back.json")), "the install that changed the version ends the going back");
    // The note of what was replaced was not written (a full disk, a scanner holding the folder).
    File.Delete(Rollback.RecordPath(target));
    Require(new Rollback(state, target, "0.6.7-preview").Reconcile(settings) is { Undone: false } && StateText(state, "draft.json") == "draft-6b" && StateText(state, "presets/Dusk.json") == "dusk-6", "the draft and the preset saved since stay");
    // A reinstall of the same version changes nothing about a going back that is pending.
    new Rollback(state, target, "0.6.7-preview").Prepare("0.6.6-preview", settings);
    installer.Install(seven, stateRoot: state);
    Require(File.Exists(Path.Combine(state, "versions", "going-back.json")), "same version: the going back is still to be decided at the next start");
});
Test("A going back is not decided while the installation is unfinished (the setup was ended while it wrote files)", () =>
{
    var six = ReleaseFixture("rollback-unfinished-6", "0.6.6-preview", "six"); var seven = ReleaseFixture("rollback-unfinished-7", "0.6.7-preview", "seven");
    var target = Path.Combine(root, "rollback/unfinished/app"); var installer = new ApplicationInstaller(target);
    var state = RollbackState("unfinished", "draft-6", ("Day.json", "day-6")); var settings = new AppSettingsStore(state);
    installer.Install(six, stateRoot: state); var journal = installer.Install(seven, stateRoot: state);
    File.WriteAllText(Path.Combine(state, "draft.json"), "draft-7"); File.WriteAllText(Path.Combine(state, "presets", "Night.json"), "night-7"); settings.Save(new(false, "0.6.7-preview"));
    new Rollback(state, target, "0.6.7-preview").Prepare("0.6.6-preview", settings);
    // The earlier setup was ended while writing: the managed code that starts is still 0.6.7, on a journal left open.
    AtomicFile.WriteText(Path.Combine(installer.Transactions.StateDirectory, journal.Id, "journal.json"), JsonData.Serialize(journal with { Status = "applying" }));
    Require(new Rollback(state, target, "0.6.7-preview").Reconcile(settings) is { Undone: false, ReturnedPresets.Count: 0 }, "Start anyway decides nothing");
    Require(StateText(state, "draft.json") == "draft-6" && StateText(state, "versions/0.6.7-preview/presets/Night.json") == "night-7" && File.Exists(Path.Combine(state, "versions", "going-back.json")) && settings.Load().SkippedVersion == "0.6.7-preview", "the earlier version's settings stay in place, the copy set aside is kept");
    // A setup ran again and finished (here: the journal is whole again): the next start decides as always.
    AtomicFile.WriteText(Path.Combine(installer.Transactions.StateDirectory, journal.Id, "journal.json"), JsonData.Serialize(journal));
    Require(new Rollback(state, target, "0.6.7-preview").Reconcile(settings) is { Undone: true } && StateText(state, "draft.json") == "draft-7" && StateText(state, "presets/Night.json") == "night-7", "still 0.6.7 and nothing installed since: undone");
});
Test("Go back is refused with the reason when there is nothing to go back to", () =>
{
    var state = RollbackState("nothing", "draft"); var install = Path.Combine(root, "rollback/nothing/app");
    Require(new Rollback(state, null, "0.6.7-preview").Target() is { Version: null, Reason: { } portable } && portable.Contains("not installed"), "an unzipped copy replaced nothing");
    Require(new Rollback(state, install, "0.6.7-preview").Target() is { Version: null, Reason: null }, "nothing on record");
    Rollback.Record(install, "0.6.2-preview", "0.6.7-preview", DateTimeOffset.UtcNow);
    Require(new Rollback(state, install, "0.6.7-preview").Target() is { Version: null, Reason: { } old } && old.Contains("too old") && old.Contains("0.6.2"), "an installer that cannot read this installation's journal");
    Rollback.Record(install, "0.6.3-preview", "0.6.7-preview", DateTimeOffset.UtcNow);
    Require(new Rollback(state, install, "0.6.7-preview").Target().Version == "0.6.3-preview", "0.6.3 is the oldest");
    Rollback.Record(install, "0.6.8-preview", "0.6.7-preview", DateTimeOffset.UtcNow);
    Require(new Rollback(state, install, "0.6.7-preview").Target() is { Version: null, Reason: { } newer } && newer.Contains("already went back"), "what was replaced is newer: this is the step back");
    var recorded = File.ReadAllText(Rollback.RecordPath(install));
    Rollback.Record(install, "0.6.7-preview", "0.6.7-preview", DateTimeOffset.UtcNow); Rollback.Record(install, "garbage", "0.6.7-preview", DateTimeOffset.UtcNow);
    Require(File.ReadAllText(Rollback.RecordPath(install)) == recorded, "the same version and a malformed one are not recorded");
    File.WriteAllText(Rollback.RecordPath(install), "{ damaged"); Require(new Rollback(state, install, "0.6.7-preview").Target() is { Version: null, Reason: null }, "a damaged record is no record");
});
Test("The earlier version's setup: kept from its update and verified again, or found on GitHub; a corrupt or unsigned one is refused", () =>
{
    using var key = System.Security.Cryptography.ECDsa.Create(System.Security.Cryptography.ECCurve.NamedCurves.nistP256);
    byte[] Sign(byte[] data) => Encoding.ASCII.GetBytes(Convert.ToBase64String(key.SignData(data, System.Security.Cryptography.HashAlgorithmName.SHA256, System.Security.Cryptography.DSASignatureFormat.IeeeP1363FixedFieldConcatenation)));
    var state = Path.Combine(root, "rollback/setups/state"); var downloads = Path.Combine(root, "rollback/setups/downloads"); var pem = key.ExportSubjectPublicKeyInfoPem();
    void Downloaded(string version, byte[] setup, byte[] signature)
    {
        var folder = Path.Combine(downloads, version); Directory.CreateDirectory(folder);
        File.WriteAllBytes(Path.Combine(folder, $"DcsControl-{version}-Setup.exe"), setup); File.WriteAllBytes(Path.Combine(folder, $"DcsControl-{version}-Setup.exe.sig"), signature);
    }
    var seven = Encoding.UTF8.GetBytes("MZ setup 0.6.7"); var eight = Encoding.UTF8.GetBytes("MZ setup 0.6.8");
    // 0.6.7's first start: the setup it was installed from is kept; a download that does not verify is not.
    Downloaded("0.6.7-preview", seven, Sign(seven));
    var onSeven = new Updates(state, currentVersion: "0.6.7-preview", publicKeyPem: pem, downloadRoot: downloads);
    Require(onSeven.KeptSetup("0.6.7-preview") is null && !onSeven.HasKeptSetup("0.6.7-preview"));
    onSeven.KeepSetups(null, false); onSeven.CleanDownloads();
    var kept = onSeven.KeptSetup("0.6.7-preview");
    Require(kept == Path.Combine(onSeven.SetupsRoot, "0.6.7-preview", "DcsControl-0.6.7-preview-Setup.exe") && File.ReadAllBytes(kept!).SequenceEqual(seven) && !Directory.Exists(Path.Combine(downloads, "0.6.7-preview")), "kept in the state folder, the download folder is cleaned as before");
    Downloaded("0.6.8-preview", eight, Sign(seven));
    var onEight = new Updates(state, currentVersion: "0.6.8-preview", publicKeyPem: pem, downloadRoot: downloads);
    onEight.KeepSetups("0.6.7-preview", keepPrevious: true);
    Require(!onEight.HasKeptSetup("0.6.8-preview") && onEight.KeptSetup("0.6.7-preview") == kept, "an unverified setup is never kept; the previous version's stays");
    // The embedded release key refuses a setup signed with another key.
    Require(new Updates(state, currentVersion: "0.6.8-preview", downloadRoot: downloads).KeptSetup("0.6.7-preview") is null && !Directory.Exists(Path.Combine(onEight.SetupsRoot, "0.6.7-preview")), "a kept setup that does not verify is deleted, not started");
    Downloaded("0.6.7-preview", seven, Sign(seven)); onSeven.KeepSetups(null, false);
    File.WriteAllBytes(kept!, [.. seven, 0]);
    Require(onEight.KeptSetup("0.6.7-preview") is null && !onEight.HasKeptSetup("0.6.7-preview"), "a kept setup changed on disk is refused and removed");
    Downloaded("0.6.7-preview", seven, Sign(seven)); onSeven.KeepSetups(null, false); Require(onEight.HasKeptSetup("0.6.7-preview"));
    onEight.KeepSetups("0.6.7-preview", keepPrevious: false); Require(!onEight.HasKeptSetup("0.6.7-preview"), "after a month the previous setup goes; going back downloads it");
    onEight.CleanDownloads();
    // GitHub: the exact version on record, else the highest older release this version can go back to.
    var list = ReleaseList(GitHubRelease("v0.6.9-preview"), GitHubRelease("v0.6.8-preview"), GitHubRelease("v0.6.7-preview"), GitHubRelease("v0.6.6-preview", draft: true), GitHubRelease("v0.6.5-preview"),
        GitHubRelease("v0.6.4-preview", assets: false), GitHubRelease("v0.6.2-preview"), GitHubRelease("nightly"));
    Require(Updates.SelectOlder(list, "0.6.8-preview")?.Version == "0.6.7-preview" && Updates.SelectOlder(list, "0.6.7-preview")?.Version == "0.6.5-preview", "the highest older release; never a draft, the same or a newer one");
    Require(Updates.SelectOlder(list, "0.6.8-preview", "0.6.5-preview") is { Version: "0.6.5-preview", CanInstall: true } && Updates.SelectOlder(list, "0.6.8-preview", "0.6.6-preview") is null && Updates.SelectOlder(list, "0.6.8-preview", "0.6.9-preview") is null, "the exact version on record or nothing");
    Require(Updates.SelectOlder(list, "0.6.8-preview", "0.6.2-preview") is null && Updates.SelectOlder(list, "0.6.3-preview") is null && Updates.SelectOlder(list, "0.6.8-preview", "garbage") is null, "nothing older than 0.6.3");
    var release = Updates.SelectOlder(list, "0.6.8-preview")! with { SetupBytes = seven.Length };
    var handler = new UrlFixtureHandler(new() { [Updates.ReleasesUrl] = Encoding.UTF8.GetBytes(list), [release.SetupUrl!] = seven, [release.SignatureUrl!] = Sign(seven) });
    var online = new Updates(state, handler, currentVersion: "0.6.8-preview", publicKeyPem: pem, downloadRoot: downloads);
    Require(online.Earlier("0.6.7-preview").Result.Version == "0.6.7-preview" && online.Earlier(null).Result.Version == "0.6.7-preview");
    var path = online.Download(release).Result; Require(online.VerifyFile(path) && path.Contains("0.6.7-preview"), "the earlier setup comes through the same signed download");
    var tampered = (byte[])seven.Clone(); tampered[3] ^= 1; handler.Answers[release.SetupUrl!] = tampered;
    Require(Failure(online.Download(release)) is InvalidDataException && Directory.GetFiles(downloads, "*", SearchOption.AllDirectories).Length == 0, "a corrupt package is refused and deleted");
    handler.Answers[release.SetupUrl!] = seven; handler.Answers[release.SignatureUrl!] = Sign(eight);
    Require(Failure(online.Download(release)) is InvalidDataException, "a package with another file's signature is refused");
    Require(Failure(online.Earlier("0.6.4-preview")) is InvalidOperationException { Message: var unsigned } && unsigned.Contains("no signed setup"), "a release without a signed setup cannot be put back");
    Require(Failure(online.Earlier("0.6.6-preview")) is InvalidOperationException { Message: var missing } && missing.Contains("not among the latest releases"));
    handler.Offline = true; Require(Failure(online.Earlier("0.6.7-preview")) is InvalidOperationException { Message: var unreachable } && unreachable.Contains("GitHub could not be reached"));
});
Test("After going back, the check at start does not offer the version just left; newer ones and Check now do", () =>
{
    var now = new DateTimeOffset(2026, 11, 15, 12, 0, 0, TimeSpan.Zero);
    UpdateCheck Found(string tag) => new(now, "0.6.6-preview", Updates.Select(ReleaseList(GitHubRelease(tag)), "0.6.6-preview"), null);
    Require(Updates.Announced(Found("v0.6.7-preview"), "0.6.7-preview", asked: false) is { Update: null, Error: null }, "no nag for the version just left");
    Require(Updates.Announced(Found("v0.6.7-preview"), "0.6.7-preview", asked: true).Update?.Version == "0.6.7-preview", "Check now shows it");
    Require(Updates.Announced(Found("v0.6.8-preview"), "0.6.7-preview", asked: false).Update?.Version == "0.6.8-preview" && Updates.Announced(Found("v0.6.7"), "0.6.7-preview", asked: false).Update?.Version == "0.6.7", "anything newer is offered");
    Require(Updates.Announced(Found("v0.6.7-preview"), null, asked: false).Update is not null && Updates.Announced(Found("v0.6.7-preview"), "garbage", asked: false).Update is not null && Updates.Announced(new(now, "0.6.6-preview", null, "offline"), "0.6.7-preview", false).Error == "offline");
    var store = new AppSettingsStore(Path.Combine(root, "rollback/skipped"));
    store.Save(new(true, "0.6.6-preview", SkippedVersion: "0.6.7-preview")); Require(store.Load().SkippedVersion == "0.6.7-preview" && !store.TakeSupport(now) && store.Load().SkippedVersion == "0.6.7-preview", "saved and kept by the other settings");
    AtomicFile.WriteText(store.Path, "{\"checkForUpdates\":true,\"skippedVersion\":7}"); Require(store.Load().SkippedVersion is null);
});
Test("The installer's journal keeps the format 0.6.3 reads: going back runs an earlier setup over this installation", () =>
{
    // An earlier build reads journals strictly (an unknown property is an error). A property added here breaks Go back
    // for every version before the change: raise Rollback.Oldest with it.
    var installer = new ApplicationInstaller(Path.Combine(root, "rollback/journal/app")); installer.Install(ReleaseFixture("rollback-journal", "0.6.7-preview", "seven"));
    using var journal = System.Text.Json.JsonDocument.Parse(File.ReadAllText(Directory.GetFiles(installer.Transactions.StateDirectory, "journal.json", SearchOption.AllDirectories).Single()));
    string[] known = ["schemaVersion", "id", "profileId", "createdAt", "appVersion", "status", "consolidated", "entries"];
    string[] knownEntry = ["path", "installedSha256", "pendingSha256", "previousSha256", "backupFile", "luaChanges", "iniValues", "runtimeLogs", "root", "applied", "reverted", "deleted"];
    Require(journal.RootElement.EnumerateObject().All(p => known.Contains(p.Name)) && journal.RootElement.GetProperty("entries").EnumerateArray().All(e => e.EnumerateObject().All(p => knownEntry.Contains(p.Name))), "a new journal property: " + journal.RootElement.GetRawText()[..200]);
    Require(Rollback.Oldest == (0, 6, 3));
});
Test("App settings: update checks on by default, saved, unknown keys tolerated; What's new once per version", () =>
{
    var state = Path.Combine(root, "app-settings"); var store = new AppSettingsStore(state);
    // A settings file that cannot be read now is never saved over (the pilot's choices survive a damaged or locked file).
    Directory.CreateDirectory(state); File.WriteAllText(store.Path, "{ damaged");
    Require(store.Read() is null && store.Load() == new AppSettings() && !store.TakeWhatsNew("0.5.6-preview", true) && File.ReadAllText(store.Path) == "{ damaged", "a damaged file is left alone");
    File.Delete(store.Path);
    Require(store.Load() == new AppSettings(true, null));
    store.Save(new(false, "0.5.5-preview")); Require(new AppSettingsStore(state).Load() == new AppSettings(false, "0.5.5-preview"));
    AtomicFile.WriteText(store.Path, "{\"checkForUpdates\":false,\"aLaterSetting\":3}"); Require(store.Load() == new AppSettings(false, null));
    AtomicFile.WriteText(store.Path, "not json"); Require(store.Load() == new AppSettings(true, null));
    // A new installation records the version without showing; an update from a version that did not record it shows once.
    var fresh = new AppSettingsStore(Path.Combine(root, "app-settings-fresh"));
    Require(!fresh.TakeWhatsNew("0.5.6-preview", usedBefore: false) && fresh.Load().LastSeenVersion == "0.5.6-preview" && !fresh.TakeWhatsNew("0.5.6-preview", usedBefore: true));
    var updated = new AppSettingsStore(Path.Combine(root, "app-settings-updated"));
    Require(updated.TakeWhatsNew("0.5.6-preview", usedBefore: true) && !updated.TakeWhatsNew("0.5.6-preview", usedBefore: true));
    Require(updated.TakeWhatsNew("0.5.7-preview", usedBefore: false) && updated.Load() is { LastSeenVersion: "0.5.7-preview", CheckForUpdates: true }, "a later version shows again; the check setting is kept");

    // The Ko-fi note: not at the first start, then after a week, then at most once a month; turned off, never again.
    var support = new AppSettingsStore(Path.Combine(root, "app-settings-support")); var start = new DateTimeOffset(2026, 11, 1, 10, 0, 0, TimeSpan.Zero);
    Require(!support.TakeSupport(start) && support.Load().SupportDue == start.AddDays(AppSettingsStore.SupportFirstDays), "the first start only records the date");
    Require(!support.TakeSupport(start.AddDays(6)) && support.TakeSupport(start.AddDays(7)) && !support.TakeSupport(start.AddDays(7)), "after a week, once");
    Require(!support.TakeSupport(start.AddDays(36)) && support.TakeSupport(start.AddDays(37)), "then once a month");
    support.Save(support.Load() with { SupportOff = true });
    Require(!support.TakeSupport(start.AddDays(400)) && new AppSettingsStore(Path.Combine(root, "app-settings-support")).Load() is { SupportOff: true, LastSeenVersion: null }, "turned off stays off");
    Require(!store.TakeSupport(start), "a damaged file shows nothing and is left alone");
});
Test("Pimax eye tracking is found by its service's prefix (the name carries the headset model)", () =>
{
    // The default probe's matcher over a fixed process list.
    Func<string, bool> Running(params string[] names) => pattern => DetectionSources.AnyMatches(pattern, names);
    var sources = new DetectionSources { SteamVrServerLog = Path.Combine(root, "missing.txt"), PimaxPlaySettings = Path.Combine(root, "missing.json"), NeuralRuntimeFolders = [] };
    var p = new VrProfile { Runtime = RuntimeKind.Pimax, QuadViews = QuadProvider.QuadViewsFoveated, Gaze = GazeMode.Fixed };
    var eyes = SetupDetection.Detect(p, new InventorySnapshot(), sources with { ProcessRunning = Running("pi_server", "PiService", "platform_runtime_VR4PIMAXP3B_service") });
    Require(eyes.Profile.Gaze == GazeMode.EyeTracked, "Crystal: platform_runtime_VR4PIMAXP3B_service");
    Require(SetupDetection.Detect(p, new InventorySnapshot(), sources with { ProcessRunning = Running("pi_server", "PiService", "platform_runtime_XR5EYECHIP_WIN10_x64") }).Profile.Gaze == GazeMode.EyeTracked);
    Require(SetupDetection.Detect(p with { Gaze = GazeMode.EyeTracked }, new InventorySnapshot(), sources with { ProcessRunning = Running("pi_server", "PiService", "platform_runtime_IS5LEYETRACKER5_service") }).Profile.Gaze == GazeMode.Fixed, "a desktop Tobii is not the headset's");
    Require(!Running("vrserver_helper")("vrserver") && Running("PiService")("PiService"), "names without a wildcard stay exact");
});
Test("Flight helpers never close or move another signed-in user's programs; services are confined only", () =>
{
    var snapshot = new BoostSnapshot([new(10, "msedge", 1, true, 1), new(11, "msedge", 1, true, 2), new(12, "msedge", 1, true, 0), new(13, "msedge", 1, true, -1)], null, OwnSession: 1);
    Require(FreeVram.Targets(snapshot, ["msedge"], new HashSet<int>()).Select(t => t.Pid).SequenceEqual([10]), "only this session's programs are closed");
    Require(FreeVram.Describe(snapshot, ["msedge"], new HashSet<int>(), null).Single().Processes == 1);
    Require(snapshot.Processes.Where(p => !snapshot.OtherSession(p, services: true)).Select(p => p.Pid).SequenceEqual([10, 12]), "a service may be confined");
    Require(FreeVram.Targets(snapshot with { OwnSession = null }, ["msedge"], new HashSet<int>()).Count == 4, "a fixture without sessions filters nothing");
});
Test("Boost ledger records processes a confined program started, so the restore gives them all CPUs", () =>
{
    var ledger = new BoostLedger();
    ulong all = 0xFFFF, bg = 0xF000; var ours = new[] { 0xFC00UL, bg };
    Require(ledger.TryRecord(10, "msedge", 100, all, "Normal", bg, "BelowNormal", all, ours, out _));
    Require(ledger.TryRecordInherited(11, "msedge", 150, 10, bg, "BelowNormal", all));
    Require(ledger.Changes.Single(c => c.Pid == 11) is { OriginalAffinity: 0xFFFF, OriginalPriority: "Normal", AppliedAffinity: 0xF000, AppliedPriority: "BelowNormal" });
    Require(ledger.TryRecordInherited(12, "helper", 160, 10, 0x00FF, "BelowNormal", all), "priority alone was inherited");
    Require(ledger.Changes.Single(c => c.Pid == 12) is { OriginalAffinity: 0x00FF, OriginalPriority: "Normal" });
    Require(ledger.TryRecordInherited(13, "grandchild", 170, 11, bg, "Normal", all), "a child's own child");
    Require(!ledger.TryRecordInherited(11, "msedge", 150, 10, bg, "BelowNormal", all), "recorded once");
    Require(!ledger.TryRecordInherited(14, "own", 180, 10, 0x00FF, "High", all), "set by the program itself: left alone");
    Require(!ledger.TryRecordInherited(15, "older", 50, 10, bg, "BelowNormal", all), "started before the recorded parent: a recycled PID");
    Require(!ledger.TryRecordInherited(16, "orphan", 200, 99, bg, "BelowNormal", all), "parent not recorded");
});
Test("Programs Free VRAM closed are reopened once after a helper that was ended", () =>
{
    var app = Make("free-vram-leftover/Fixture Reopen App.exe", "");
    var path = Path.Combine(root, "free-vram-leftover/boost/closed.json"); Directory.CreateDirectory(Path.GetDirectoryName(path)!);
    AtomicFile.WriteText(path, JsonData.Serialize(new[] { new ClosedProcess(500, 1, "Fixture Reopen App", app, "\"" + app + "\" --minimized", true), new ClosedProcess(501, 500, "Fixture Reopen App", app, "\"" + app + "\" --type=renderer", false) }));
    var started = new List<ReopenTarget>();
    var done = BoostRuntime.ReopenClosedFile(path, target => { started.Add(target); return null; });
    Require(started.Count == 1 && started[0].Arguments == "--minimized" && started[0].ImagePath == app, "the program, with its own arguments; never its helper");
    Require(done is { Count: 1 } && !done[0].Contains("--minimized") && !File.Exists(path), "logged without arguments; the record is gone");
    Require(BoostRuntime.ReopenClosedFile(path, _ => throw new Exception("started twice")) is null, "once only");
    Require(BoostRuntime.ClosedPath(root) == Path.Combine(root, "boost", "closed.json"));
});
Test("A desktop Tobii left stopped is offered to the pilot, with an elevated CLI resume", () =>
{
    var state = Path.Combine(root, "tobii-left"); Make("tobii-left/boost/" + TobiiDesktop.MarkerFile, "[\"Fixture Tobii Absent\"]");
    Require(BoostRuntime.TobiiLeftPaused(state) == !BoostRuntime.HelperRunning(), "marker present and no helper");
    Require(!BoostRuntime.TobiiLeftPaused(Path.Combine(root, "tobii-none")));
    var cli = Make("tobii-cli/DcsVr.Cli.exe", "");
    var start = BoostRuntime.TobiiResumeStart(state, Path.GetDirectoryName(cli));
    Require(start is { Verb: "runas", UseShellExecute: true } && start.ArgumentList.SequenceEqual(["tobii-resume", "--state", state]));
    Require(BoostRuntime.TobiiResumeStart(state, Path.Combine(root, "no-cli")) is null);
});
Test("A Pimax server log from a past session is not the live refresh rate", () =>
{
    var runtime = Path.Combine(root, "pimax-stale-runtime"); Directory.CreateDirectory(runtime);
    var log = Path.Combine(runtime, "pvr_srv_log_26-10-01-10-00-00.txt");
    File.WriteAllText(log, string.Concat(Enumerable.Repeat("\n[PSRV] 0 Normal rendering fps:(a:90.02,c:89.996436) Missed:(a:0)", 6)));
    var running = HeadsetRefresh.PimaxRuntimeRunning;
    try
    {
        HeadsetRefresh.PimaxRuntimeRunning = () => false;
        Require(HeadsetRefresh.ReadPimaxRuntime(runtime) is { Hz: 90, Source: "Pimax Play" }, "a log written now is live");
        File.SetLastWriteTimeUtc(log, DateTime.UtcNow.AddHours(-3));
        Require(HeadsetRefresh.ReadPimaxRuntime(runtime) is null, "stale and no Pimax server: the session report is used instead");
        HeadsetRefresh.PimaxRuntimeRunning = () => true;
        Require(HeadsetRefresh.ReadPimaxRuntime(runtime) is { Hz: 90, Source: "Pimax Play, last session" }, "stale while the server runs: labelled as the last session");
    }
    finally { HeadsetRefresh.PimaxRuntimeRunning = running; }
});
Test("Small fixes: DST-safe DCS lifetime, Sboys \"1.3\", the SteamVR log read once per change", () =>
{
    // Process.StartTime is local; the helper passes UTC now. An hour of offset (or a DST change) must not matter.
    var startLocal = DateTime.Now.AddSeconds(-25);
    Require(BoostAttach.Choose([new DcsCandidate(7, startLocal, null)], null, null, TimeSpan.FromSeconds(20), DateTime.UtcNow) == 7);
    Require(BoostAttach.Choose([new DcsCandidate(7, DateTime.Now.AddSeconds(-5), null)], null, null, TimeSpan.FromSeconds(20), DateTime.UtcNow) is null);
    InventorySnapshot With(string version) => new() { Drivers = [new("CustomHeadsetOpenVR", root, true, false, version)] };
    Require(GazeBridge.RuntimeProvidesGaze(With("1.3")) && GazeBridge.RuntimeProvidesGaze(With("2.0")) && !GazeBridge.RuntimeProvidesGaze(With("1.2")));
    var log = Make("hmd-cache/vrserver.txt", "x [Info] - Active HMD set to CustomHeadsetOpenVR.AAAA\n");
    var stamp = DateTime.UtcNow.AddMinutes(-1); File.SetLastWriteTimeUtc(log, stamp);
    Require(SetupDetection.LastActiveHmd(log) == "CustomHeadsetOpenVR.AAAA");
    File.WriteAllText(log, "x [Info] - Active HMD set to CustomHeadsetOpenVR.BBBB\n"); File.SetLastWriteTimeUtc(log, stamp);
    Require(SetupDetection.LastActiveHmd(log) == "CustomHeadsetOpenVR.AAAA", "same length and time: not read again");
    File.AppendAllText(log, "y\n");
    Require(SetupDetection.LastActiveHmd(log) == "CustomHeadsetOpenVR.BBBB", "a changed log is read again");
});

// ---- End-to-end scenarios: a whole fake PC per test (DCS install, Saved Games, OpenXR runtimes, distribution, state) ----
// Only fixture folders under the test root are written; the guard against a running DCS compares these paths only.
const string E2eLua = "options = {\n\t[\"graphics\"] = {\n\t\t[\"maxFPS\"] = 120,\n\t\t[\"sync\"] = true,\n\t\t[\"Upscaling\"] = \"TAA\",\n\t\t[\"width\"] = 2560,\n\t\t[\"height\"] = 1440,\n\t\t[\"fullScreen\"] = true,\n\t\t[\"aspect\"] = 1.7777777777778,\n\t},\n\t[\"miscellaneous\"] = {\n\t\t[\"launcher\"] = true,\n\t},\n\t[\"VR\"] = {\n\t\t[\"enable\"] = false,\n\t\t[\"openxr_quadView\"] = false,\n\t\t[\"custom_IPD_enable\"] = true,\n\t\t[\"custom_IPD\"] = 63.5,\n\t},\n}\n";
// A minimal PE32+ image whose resource directory holds one resource: type `type`, the string name `name`, one language,
// `data` (Binaural.PayloadHasDefaultHrtf reads the table; nothing is ever loaded).
byte[] PeWithResource(int type, string name, byte[] data)
{
    var image = new byte[0x400];
    void U16(int o, int v) => System.Buffers.Binary.BinaryPrimitives.WriteUInt16LittleEndian(image.AsSpan(o), (ushort)v);
    void U32(int o, uint v) => System.Buffers.Binary.BinaryPrimitives.WriteUInt32LittleEndian(image.AsSpan(o), v);
    U16(0, 0x5a4d); U32(0x3c, 0x40); U32(0x40, 0x4550);
    U16(0x44, 0x8664); U16(0x46, 1); U16(0x54, 240);         // machine, one section, optional header size
    const int opt = 0x58; U16(opt, 0x20b);                   // PE32+
    U32(opt + 112 + 16, 0x1000); U32(opt + 112 + 20, 0x200); // data directory 2: resources
    var sh = opt + 240; Encoding.ASCII.GetBytes(".rsrc").CopyTo(image, sh);
    U32(sh + 8, 0x200); U32(sh + 12, 0x1000); U32(sh + 16, 0x200); U32(sh + 20, 0x200);
    const int r = 0x200;                                     // resource section: root, type, name directories, data entry, data, name
    U16(r + 14, 1); U32(r + 16, (uint)type); U32(r + 20, 0x80000000u | 0x18);
    U16(r + 0x18 + 12, 1); U32(r + 0x18 + 16, 0x80000000u | 0x70); U32(r + 0x18 + 20, 0x80000000u | 0x30);
    U16(r + 0x30 + 14, 1); U32(r + 0x30 + 16, 0x409); U32(r + 0x30 + 20, 0x48);
    U32(r + 0x48, 0x1000 + 0xb0); U32(r + 0x48 + 4, (uint)data.Length);
    U16(r + 0x70, name.Length); Encoding.Unicode.GetBytes(name).CopyTo(image, r + 0x72);
    data.CopyTo(image, r + 0xb0);
    return image;
}
// The engine payload of a release: the generic HRTF set is a resource in it (build-release.ps1 refuses a build without).
byte[] PayloadFixture() => PeWithResource(10, "HRTF_DEFAULT", Encoding.ASCII.GetBytes("DHRT (fixture set)"));
E2eFixture E2e(string name)
{
    var prefix = "e2e/" + name; var dist = Path.Combine(root, prefix, "dist");
    void Component(string relative, string content) { var path = Make(prefix + "/dist/components/" + relative, content); AtomicFile.WriteText(path + ".sha256", Hashing.FileSha256(path)); }
    foreach (var (folder, kind) in new[] { ("cheeky", "upstream"), ("cheeky-focus", "focus") })
    {
        Component(folder + "/dxgi.dll", "MZ CheekyFoveatedDLSS " + kind + " loader (fixture, never loaded)");
        Component(folder + "/CheekyFoveatedDLSS/CheekyFoveatedDLSSHost.dll", "MZ " + kind + " host (fixture)");
        Component(folder + "/CheekyFoveatedDLSS/CheekyFoveatedDLSSRuntime.dll", "MZ " + kind + " runtime (fixture)");
    }
    Component("CheekyOpenXRLayer.dll", "MZ cheeky layer (fixture)"); Component("ofxr/XR_APILAYER_XRFrameBridge_diagnostic.dll", "MZ ofxr fork (fixture)");
    Component("dcsqvcull/DcsQvCull.dll", "MZ engine loader (fixture)"); Component("dcsqvcull/DcsQvCull.lua", "-- engine hook (fixture)");
    { var payloadFile = Make(prefix + "/dist/components/dcsqvcull/DcsQvCullPayload.dll", ""); File.WriteAllBytes(payloadFile, PayloadFixture()); AtomicFile.WriteText(payloadFile + ".sha256", Hashing.FileSha256(payloadFile)); }
    Component("pupilshift/XR_APILAYER_DCSVR_pupil_shift.dll", "MZ pupil shift (fixture)");
    var quad = Path.Combine(dist, "components/quadviews"); Directory.CreateDirectory(quad);
    foreach (var file in new[] { "XR_APILAYER_MBUCCHIA_quad_views_foveated.dll", "openxr-api-layer.json", "settings.cfg" })
    { File.Copy(Path.Combine(workspace, "external/quadviews/bin/x64/Release", file), Path.Combine(quad, file)); File.WriteAllText(Path.Combine(quad, file + ".sha256"), Hashing.FileSha256(Path.Combine(quad, file))); }
    var exe = Make(prefix + "/game/bin/DCS.exe", "Never execute this fixture"); Make(prefix + "/game/bin/edCore.dll", "MZ DCS's own library (fixture)");
    var options = Make(prefix + "/sg/DCS/Config/options.lua", E2eLua); Make(prefix + "/sg/DCS/Scripts/Hooks/UserHook.lua", "-- the pilot's own hook");
    var pimax = Make(prefix + "/pimax/runtime.json", "{\"runtime\":{\"library_path\":\"runtime.dll\"}}"); Make(prefix + "/pimax/runtime.dll", "Never load this fixture");
    var steam = Make(prefix + "/steamvr/steamxr_win64.json", "{\"runtime\":{\"library_path\":\"runtime.dll\"}}"); Make(prefix + "/steamvr/runtime.dll", "Never load this fixture");
    return new(new ControlService(dist, Path.Combine(root, prefix, "state")), Path.GetFullPath(Path.Combine(root, prefix)), Path.GetFullPath(exe), Path.GetFullPath(options), pimax, steam);
}
// The inventory the app captures: the selected DCS files and the DCS settings it reads from options.lua.
InventorySnapshot E2eInventory(E2eFixture f)
{
    var lua = new LuaOptions(File.ReadAllText(f.Options)); var settings = new Dictionary<string, string>();
    foreach (var key in new[] { "VR.openxr_quadView", "VR.openxr_eyeGaze", "graphics.Upscaling", "graphics.maxFPS", "graphics.sync", "VR.custom_IPD_enable", "VR.custom_IPD" })
        if (lua.Get(key.Split('.')) is { } raw) settings[key] = raw;
    return new() { DcsExecutable = f.Exe, OptionsPath = f.Options, PimaxRuntime = f.Pimax, SteamVrRuntime = f.SteamVr, DcsSettings = settings };
}
// Every file (with its hash) and folder below the given folders of the fixture.
SortedDictionary<string, string> E2eTree(E2eFixture f, params string[] folders)
{
    var tree = new SortedDictionary<string, string>(StringComparer.OrdinalIgnoreCase);
    foreach (var folder in folders.Select(x => Path.Combine(f.Base, x)).Where(Directory.Exists))
    {
        foreach (var dir in Directory.GetDirectories(folder, "*", SearchOption.AllDirectories)) tree[Path.GetRelativePath(f.Base, dir) + "\\"] = "dir";
        foreach (var file in Directory.GetFiles(folder, "*", SearchOption.AllDirectories)) tree[Path.GetRelativePath(f.Base, file)] = Hashing.FileSha256(file);
    }
    return tree;
}
string E2eDiff(SortedDictionary<string, string> expected, SortedDictionary<string, string> actual) =>
    string.Join("; ", expected.Keys.Union(actual.Keys).Where(k => expected.GetValueOrDefault(k) != actual.GetValueOrDefault(k)).Select(k => $"{k}: {expected.GetValueOrDefault(k) ?? "absent"} -> {actual.GetValueOrDefault(k) ?? "absent"}"));
// After an apply: the launch contract holds, every installed file is what a fresh preview of the profile plans, nothing of an
// earlier profile is left in DCS's folders or the managed folder, and options.lua holds exactly the owned settings (the
// settings an earlier profile owned are back to the given originals).
void E2eCheckApplied(E2eFixture f, VrProfile profile, string step, SortedDictionary<string, string> baseTree, HashSet<string> ownedEver, LuaOptions? originals = null)
{
    Require(f.Service.Originals.Status() is { State: "applied" }, step + ": not applied");
    f.Service.PrepareLaunchApplied();
    var journal = f.Service.Originals.ReadCurrent()!; var installed = journal.Entries.Select(e => e.Path).ToHashSet(StringComparer.OrdinalIgnoreCase);
    var plan = f.Service.Preview(profile, E2eInventory(f));
    Require(plan.Files.Select(p => Path.GetFullPath(p.Path)).ToHashSet(StringComparer.OrdinalIgnoreCase).SetEquals(installed), step + ": the applied files are not the plan's");
    foreach (var file in plan.Files.Where(p => p.LuaChanges is null))
        Require(File.ReadAllBytes(file.Path).AsSpan().SequenceEqual(file.Content), step + ": installed file differs from the plan: " + file.Path);
    var managed = f.Service.ManagedRoot;
    var strayManaged = Directory.Exists(managed) ? Directory.GetFiles(managed, "*", SearchOption.AllDirectories).Where(p => !installed.Contains(p)).ToArray() : [];
    Require(strayManaged.Length == 0, step + ": files of an earlier profile left in the managed folder: " + string.Join(", ", strayManaged));
    var strayGame = E2eTree(f, "game", "sg").Where(p => !p.Key.EndsWith('\\') && !installed.Contains(Path.Combine(f.Base, p.Key)) && baseTree.GetValueOrDefault(p.Key) != p.Value && !p.Key.EndsWith("options.lua")).Select(p => p.Key).ToArray();
    Require(strayGame.Length == 0, step + ": files of an earlier profile left in DCS's folders: " + string.Join(", ", strayGame));
    var lua = new LuaOptions(File.ReadAllText(f.Options)); originals ??= new LuaOptions(E2eLua);
    var owned = journal.Entries.Where(e => e.LuaChanges is not null).SelectMany(e => e.LuaChanges!).ToArray();
    foreach (var change in owned)
        Require(LuaOptions.NormalizeLiteral(lua.Get(change.Path.Split('.'))) == LuaOptions.NormalizeLiteral(change.InstalledRaw), $"{step}: {change.Path} is {lua.Get(change.Path.Split('.'))}, not {change.InstalledRaw}");
    foreach (var key in ownedEver.Except(owned.Select(c => c.Path)))
        Require(LuaOptions.NormalizeLiteral(lua.Get(key.Split('.'))) == LuaOptions.NormalizeLiteral(originals.Get(key.Split('.'))), $"{step}: {key}, owned by an earlier profile only, is {lua.Get(key.Split('.'))}, not the original {originals.Get(key.Split('.'))}");
    ownedEver.UnionWith(owned.Select(c => c.Path));
}
// After Back to stock DCS: nothing recorded, no backup or kept copy left, and nothing (not even an empty folder) in the
// managed folder.
void E2eCheckClean(E2eFixture f, string step)
{
    Require(f.Service.Originals.Status() is { State: "clean", Count: 0, Current: null }, step + ": originals still recorded");
    var leftovers = Directory.GetFiles(f.Service.Originals.Directory).Where(p => Path.GetExtension(p) is ".original" or ".replaced").ToArray();
    Require(leftovers.Length == 0, step + ": backups left: " + string.Join(", ", leftovers));
    var managed = f.Service.ManagedRoot;
    var left = Directory.Exists(managed) ? Directory.GetFileSystemEntries(managed, "*", SearchOption.AllDirectories) : [];
    Require(left.Length == 0, step + ": left in the managed folder: " + string.Join(", ", left));
}
VrProfile E2eA() => ProfileValidation.ResolveFeatures(new VrProfile { Id = "e2e-a", Name = "A · stereo, Foveated SR", QuadViews = QuadProvider.None, FoveatedDlss = true, FoveaSource = FoveaSource.Profile, RefreshFromHeadset = false });
VrProfile E2eB(string? neural) => ProfileValidation.ResolveFeatures(new VrProfile
{
    Id = "e2e-b", Name = "B · Quad Views, DLSS 5, frame generation", QuadViews = QuadProvider.QuadViewsFoveated, NeuralRendering = neural is not null, NeuralRuntimePath = neural, FocusDlssPreset = neural is null ? 0 : 11,
    FrameGen = FrameGeneration.Nvidia, FrameGenFactor = 2, FpsLimit = FpsLimitMode.MatchRefresh, HeadsetRefreshHz = 90, RefreshFromHeadset = false, DisableDcsVSync = true, EngineOptimizations = true, FoveaSource = FoveaSource.Profile
});
VrProfile E2eC(string? neural) => ProfileValidation.ResolveFeatures(E2eB(neural) with { Id = "e2e-c", Name = "C · optimizations only", Desktop = true });
VrProfile E2eD() => ProfileValidation.ResolveFeatures(new VrProfile
{
    Id = "e2e-d", Name = "D · Sboys", Runtime = RuntimeKind.SboysSteamVr, QuadViews = QuadProvider.QuadViewsFoveated, Gaze = GazeMode.Fixed,
    FrameGen = FrameGeneration.FidelityFx, SmallDcsWindow = true, FpsLimit = FpsLimitMode.Custom, RenderedFpsCap = 40, FoveaSource = FoveaSource.Profile, RefreshFromHeadset = false
});
Test("E2E: switching A, B, C, D, B and Back to stock DCS installs each plan exactly and leaves no trace", () =>
{
    var neural = RealNeuralRuntime(); if (neural is null) Console.WriteLine("NOTE e2e switching: no nvngx_dlssnr.dll, B runs without DLSS 5");
    var f = E2e("switching"); var baseTree = E2eTree(f, "game", "sg"); var lua = File.ReadAllBytes(f.Options); var owned = new HashSet<string>();
    foreach (var (step, profile) in new[] { ("A", E2eA()), ("B", E2eB(neural)), ("C", E2eC(neural)), ("D", E2eD()), ("B again", E2eB(neural)) })
    {
        var sync = f.Service.SyncApplied(profile, E2eInventory(f));
        Require(sync.Kind == LaunchSyncKind.Applied && sync.Notes is not { Count: > 0 }, step + ": " + sync.Message);
        E2eCheckApplied(f, profile, step, baseTree, owned);
        Require(f.Service.SyncApplied(profile, E2eInventory(f)).Kind == LaunchSyncKind.Unchanged, step + ": a second launch rewrites the profile");
        // Optimizations only leaves options.lua as it was but for the DCS launcher, which a launch from the app always skips.
        if (step == "C") Require(File.ReadAllText(f.Options) == E2eLua.Replace("[\"launcher\"] = true", "[\"launcher\"] = false"), "Optimizations only changes nothing but the launcher: " + File.ReadAllText(f.Options));
        if (step == "D") Require(new LuaOptions(File.ReadAllText(f.Options)) is var d && d.Get("graphics", "width") == "1280" && d.Get("graphics", "fullScreen") == "false" && d.Get("graphics", "maxFPS") == "40", "D's window and cap");
    }
    Require(f.Service.RestoreOriginals().Complete);
    Require(File.ReadAllBytes(f.Options).AsSpan().SequenceEqual(lua), "options.lua is byte for byte the original");
    var after = E2eTree(f, "game", "sg"); Require(after.SequenceEqual(baseTree), "DCS's folders differ: " + E2eDiff(baseTree, after));
    E2eCheckClean(f, "Back to stock DCS");
});
Test("E2E: an apply or a Back to stock DCS cut short is finished by the next launch or restore", () =>
{
    var neural = RealNeuralRuntime();
    var f = E2e("interrupted"); var baseTree = E2eTree(f, "game", "sg"); var lua = File.ReadAllBytes(f.Options); var owned = new HashSet<string>();
    f.Service.SyncApplied(E2eA(), E2eInventory(f));
    E2eCheckApplied(f, E2eA(), "A", baseTree, owned);
    // Cut short half-way through writing B over A.
    var plan = f.Service.Preview(E2eB(neural), E2eInventory(f));
    try { f.Service.Originals.Apply(plan, i => { if (i == plan.Files.Count / 2) throw new IOException("Injected failure"); }); throw new Exception("No failure"); }
    catch (IOException e) when (e.Message.Contains("Injected failure")) { }
    Require(f.Service.Originals.Status() is { State: "applying", Current: null } && f.Service.ReadAppliedProfile() is null, "Nothing counts as applied");
    Throws<InvalidOperationException>(() => f.Service.PrepareLaunchApplied());
    var (sync, start) = f.Service.SyncAndPrepareLaunch(E2eB(neural), E2eInventory(f));
    Require(sync.Kind == LaunchSyncKind.Applied && start.FileName == f.Exe, sync.Message);
    E2eCheckApplied(f, E2eB(neural), "B after the interrupted apply", baseTree, owned);
    // Back to stock DCS cut short: a file held open by another program cannot be removed.
    RestoreResult HeldRestore(string held) { using (new FileStream(held, FileMode.Open, FileAccess.Read, FileShare.Read)) return f.Service.RestoreOriginals(); }
    var launch = f.Service.Originals.ReadCurrent()!.Entries.Single(e => Path.GetFileName(e.Path) == "launch.json").Path;
    var partial = HeldRestore(launch);
    Require(!partial.Complete && partial.Conflicts.Single().Split(Path.GetFullPath(launch)).Length == 2 && f.Service.Originals.Status() is { State: "restoring", Count: 1 }, "Only the held file is left: " + string.Join("; ", partial.Conflicts));
    Throws<InvalidOperationException>(() => f.Service.PrepareLaunchApplied());
    // Launch after the half restore: A is written over what is left.
    var again = f.Service.SyncAndPrepareLaunch(E2eA(), E2eInventory(f)).Sync;
    Require(again.Kind == LaunchSyncKind.Applied && !File.Exists(launch), again.Message);
    owned.Clear(); E2eCheckApplied(f, E2eA(), "A after the interrupted restore", baseTree, owned);
    // Cut short again, then Back to stock DCS once more finishes it.
    var aLaunch = f.Service.Originals.ReadCurrent()!.Entries.Single(e => Path.GetFileName(e.Path) == "launch.json").Path;
    Require(!HeldRestore(aLaunch).Complete);
    Require(f.Service.RestoreOriginals().Complete);
    Require(File.ReadAllBytes(f.Options).AsSpan().SequenceEqual(lua), "options.lua is byte for byte the original");
    var after = E2eTree(f, "game", "sg"); Require(after.SequenceEqual(baseTree), "DCS's folders differ: " + E2eDiff(baseTree, after));
    E2eCheckClean(f, "Back to stock DCS after an interrupted restore");
});
Test("E2E: the pilot's edits between launches (options.lua, another dxgi.dll, a deleted file, Pimax Play, DCS's custom IPD) are handled", () =>
{
    var neural = RealNeuralRuntime();
    var f = E2e("edits"); var baseTree = E2eTree(f, "game", "sg");
    var pimax = Make("e2e/edits/pimax-play/global.json", PimaxJson(1, .66, .20, .66, .66));
    var previous = PimaxFovea.SettingsPath; PimaxFovea.SettingsPath = pimax;
    try
    {
        var profile = E2eB(neural) with { FoveaSource = FoveaSource.PimaxPlay, PupilShift = true, Gaze = GazeMode.EyeTracked, EyeDistance = EyeDistanceSource.DcsCustom };
        Require(f.Service.SyncApplied(profile, E2eInventory(f)).Kind == LaunchSyncKind.Applied);
        var journal = f.Service.Originals.ReadCurrent()!;
        string Installed(string name) => f.Service.Originals.ReadCurrent()!.Entries.Single(e => Path.GetFileName(e.Path) == name).Path;
        Require(File.ReadAllText(Installed("PupilShift.ini")).Contains("Ipd=63.5") && new LuaOptions(File.ReadAllText(f.Options)).Get("VR", "custom_IPD_enable") == "false", "The layer takes over DCS's custom IPD");
        // DCS rewrote Max FPS (owned) and the pilot changed the resolution (not owned).
        AtomicFile.WriteText(f.Options, new LuaOptions(new LuaOptions(File.ReadAllText(f.Options)).SetLiteral(["graphics", "maxFPS"], "144")).SetLiteral(["graphics", "width"], "1920"));
        var realigned = f.Service.SyncApplied(profile, E2eInventory(f));
        Require(realigned.Kind == LaunchSyncKind.SettingsRealigned && new LuaOptions(File.ReadAllText(f.Options)) is var l1 && l1.Get("graphics", "maxFPS") == "45" && l1.Get("graphics", "width") == "1920", realigned.Message);
        // The pilot set another IPD in DCS (DCS turns its custom IPD on again).
        AtomicFile.WriteText(f.Options, new LuaOptions(new LuaOptions(File.ReadAllText(f.Options)).SetLiteral(["VR", "custom_IPD_enable"], "true")).SetLiteral(["VR", "custom_IPD"], "66"));
        var ipd = f.Service.SyncApplied(profile, E2eInventory(f));
        Require(ipd.Kind == LaunchSyncKind.Applied && ipd.Message.Contains("custom IPD") && File.ReadAllText(Installed("PupilShift.ini")).Contains("Ipd=66")
            && new LuaOptions(File.ReadAllText(f.Options)).Get("VR", "custom_IPD_enable") == "false", ipd.Message);
        E2eCheckApplied(f, profile, "after the IPD change", baseTree, [], new LuaOptions(E2eLua.Replace("63.5", "66")));
        // Another program's dxgi.dll (ReShade) installed over the DLSS 5 loader.
        var dxgi = Path.Combine(Path.GetDirectoryName(f.Exe)!, "dxgi.dll"); var dxgi2 = Path.Combine(Path.GetDirectoryName(f.Exe)!, "dxgi2.dll");
        if (neural is not null)
        {
            File.WriteAllText(dxgi, "MZ ReShade 6.0 (fixture)");
            var reshade = f.Service.SyncApplied(profile, E2eInventory(f));
            Require(reshade.Kind == LaunchSyncKind.Applied && reshade.Notes!.Any(n => n.Contains("dxgi.dll")) && File.ReadAllText(dxgi2) == "MZ ReShade 6.0 (fixture)" && File.ReadAllText(dxgi).Contains("focus loader"), reshade.Message);
        }
        // A managed file deleted (an antivirus): the next launch writes it again.
        var manifest = Installed("ofxr.json"); File.Delete(manifest);
        Require(f.Service.SyncApplied(profile, E2eInventory(f)).Kind == LaunchSyncKind.Applied && File.Exists(manifest));
        // Pimax Play's focus changed.
        File.WriteAllText(pimax, PimaxJson(0, .33, .33, .33, .33));
        var pimaxSync = f.Service.SyncApplied(profile, E2eInventory(f));
        Require(pimaxSync.Kind is LaunchSyncKind.FoveaUpdated or LaunchSyncKind.Applied && File.ReadAllText(Installed("settings.cfg")).Contains("horizontal_focus_section=0.33"), pimaxSync.Message);
        f.Service.PrepareLaunchApplied();
        // Another profile, then Back to stock DCS: the pilot's edits and ReShade stay, owned settings go back.
        Require(f.Service.SyncApplied(E2eA(), E2eInventory(f)).Kind == LaunchSyncKind.Applied);
        Require(f.Service.RestoreOriginals().Complete);
        var lua = new LuaOptions(File.ReadAllText(f.Options));
        Require(lua.Get("graphics", "maxFPS") == "120" && lua.Get("graphics", "width") == "1920" && lua.Get("VR", "custom_IPD_enable") == "true" && lua.Get("VR", "custom_IPD") == "66"
            && lua.Get("graphics", "Upscaling") == "\"TAA\"" && lua.Get("VR", "enable") == "false" && lua.Get("miscellaneous", "launcher") == "true", File.ReadAllText(f.Options));
        Require(neural is null ? !File.Exists(dxgi) : File.ReadAllText(dxgi) == "MZ ReShade 6.0 (fixture)", "ReShade is the pilot's dxgi.dll now");
        var expected = new SortedDictionary<string, string>(baseTree, StringComparer.OrdinalIgnoreCase);
        if (neural is not null) expected[Path.GetRelativePath(f.Base, dxgi)] = Hashing.FileSha256(dxgi);
        var after = E2eTree(f, "game", "sg"); after.Remove(Path.GetRelativePath(f.Base, f.Options)); expected.Remove(Path.GetRelativePath(f.Base, f.Options));
        Require(after.SequenceEqual(expected), "DCS's folders differ: " + E2eDiff(expected, after));
        E2eCheckClean(f, "Back to stock DCS after edits");
    }
    finally { PimaxFovea.SettingsPath = previous; }
});
Test("E2E: state written by 0.5.10 (no lastInstalled, an older profile.json) keeps launching, takes a new profile and restores", () =>
{
    var neural = RealNeuralRuntime();
    var f = E2e("upgrade"); var baseTree = E2eTree(f, "game", "sg"); var lua = File.ReadAllBytes(f.Options);
    var old = E2eA() with { Id = "pimax-old", Name = "0.5.10 profile" };
    f.Service.SyncApplied(old, E2eInventory(f));
    // Shape the state as 0.5.10 left it: profile.json without the fields added since, baseline.json without lastInstalled.
    void MakeOld()
    {
        var baselinePath = Path.Combine(f.Service.Originals.Directory, "baseline.json");
        var baseline = System.Text.Json.Nodes.JsonNode.Parse(File.ReadAllText(baselinePath))!.AsObject(); baseline.Remove("lastInstalled");
        if (baseline["current"] is System.Text.Json.Nodes.JsonObject current)
            foreach (var entry in current["entries"]!.AsArray().Select(e => e!.AsObject()).Where(e => Path.GetFileName((string)e["path"]!) == "profile.json"))
            {
                var path = (string)entry["path"]!; var saved = System.Text.Json.Nodes.JsonNode.Parse(File.ReadAllText(path))!.AsObject();
                foreach (var key in new[] { "focusDlssPreset", "engineShadowCache" }) Require(saved.Remove(key), "profile.json has " + key);
                AtomicFile.WriteText(path, saved.ToJsonString(JsonData.Options)); entry["installedSha256"] = Hashing.FileSha256(path);
            }
        AtomicFile.WriteText(baselinePath, baseline.ToJsonString(JsonData.Options));
    }
    MakeOld();
    Require(f.Service.ReadAppliedProfile() is { Profile.FocusDlssPreset: 0 } applied && applied.Profile.Id == "pimax-old", "The older profile.json reads");
    f.Service.PrepareLaunchApplied();
    Require(f.Service.SyncApplied(null, E2eInventory(f)).Kind == LaunchSyncKind.Unchanged, "The CLI launch of the applied profile writes nothing");
    Require(f.Service.SyncApplied(f.Service.ReadAppliedProfile()!.Profile, E2eInventory(f)).Kind == LaunchSyncKind.Unchanged, "The app's draft loaded from it writes nothing");
    var owned = new HashSet<string>();
    var b = f.Service.SyncApplied(E2eB(neural), E2eInventory(f));
    Require(b.Kind == LaunchSyncKind.Applied && b.ReplacedProfileId == "pimax-old", b.Message);
    E2eCheckApplied(f, E2eB(neural), "B over the 0.5.10 profile", baseTree, owned);
    // 0.5.10 interrupted an apply: "applying", no applied profile, no lastInstalled.
    var plan = f.Service.Preview(E2eA(), E2eInventory(f));
    try { f.Service.Originals.Apply(plan, i => { if (i == 2) throw new IOException("Injected failure"); }); } catch (IOException) { }
    MakeOld();
    Require(f.Service.Originals.Status() is { State: "applying" });
    Require(f.Service.RestoreOriginals().Complete);
    Require(File.ReadAllBytes(f.Options).AsSpan().SequenceEqual(lua), "options.lua is byte for byte the original");
    var after = E2eTree(f, "game", "sg"); Require(after.SequenceEqual(baseTree), "DCS's folders differ: " + E2eDiff(baseTree, after));
    E2eCheckClean(f, "Back to stock DCS from 0.5.10 state");
});
Test("E2E: component settings this version writes differently are applied once at launch; a refresh change keeps its own reason", () =>
{
    var f = E2e("writers");
    // One log folder per rate: the folder is part of HeadsetRefresh's 3 s answer cache.
    void Refresh(int hz)
    {
        var logs = Path.Combine(f.Base, "pimax-logs-" + hz); Directory.CreateDirectory(logs);
        File.WriteAllText(Path.Combine(logs, "PiService__2026-10-20-20.log"), "x Performance body to send: {\"fps_analysis\":{\"fps_target\":" + hz + "},\"refresh_rate\":120}\n");
        HeadsetRefresh.PimaxLogFolder = logs;
    }
    var previous = HeadsetRefresh.PimaxLogFolder; Refresh(90);
    try
    {
        var profile = E2eB(null) with { RefreshFromHeadset = true };
        Require(f.Service.SyncApplied(profile, E2eInventory(f)).Kind == LaunchSyncKind.Applied);
        Require(f.Service.SyncApplied(profile, E2eInventory(f)).Kind == LaunchSyncKind.Unchanged, "Unchanged right after the apply");
        // As 0.5.10 left it: its OFXR ini had no adaptive_cadence, and its journal recorded the hash of that file.
        var baselinePath = Path.Combine(f.Service.Originals.Directory, "baseline.json");
        var baseline = System.Text.Json.Nodes.JsonNode.Parse(File.ReadAllText(baselinePath))!.AsObject();
        var entry = baseline["current"]!["entries"]!.AsArray().Select(e => e!.AsObject()).Single(e => Path.GetFileName((string)e["path"]!) == "ofxr_bridge.ini");
        var ini = (string)entry["path"]!;
        var older = string.Join("\n", File.ReadAllText(ini).Split('\n').Where(l => !l.Contains("adaptive_cadence") && !l.Contains("only when needed")));
        File.WriteAllBytes(ini, [.. Encoding.Unicode.GetPreamble(), .. Encoding.Unicode.GetBytes(older)]); entry["installedSha256"] = Hashing.FileSha256(ini);
        AtomicFile.WriteText(baselinePath, baseline.ToJsonString(JsonData.Options));
        f.Service.PrepareLaunchApplied(); // intact as recorded: only the writers differ
        var updated = f.Service.SyncApplied(null, E2eInventory(f));
        Require(updated.Kind == LaunchSyncKind.Applied && updated.Message.Contains("(this version of DCS Control writes updated settings)") && File.ReadAllText(ini).Contains("adaptive_cadence="), updated.Message);
        Require(f.Service.SyncApplied(null, E2eInventory(f)).Kind == LaunchSyncKind.Unchanged, "A second launch writes nothing");
        Require(f.Service.SyncApplied(profile, E2eInventory(f)).Kind == LaunchSyncKind.Unchanged, "Nor does the app's draft");
        // The headset now runs at 120 Hz: the frame limit follows, with the refresh rate as the reason.
        Refresh(120);
        var refresh = f.Service.SyncApplied(profile, E2eInventory(f));
        Require(refresh.Kind == LaunchSyncKind.Applied && refresh.Message.Contains("(the headset's refresh rate changed)") && new LuaOptions(File.ReadAllText(f.Options)).Get("graphics", "maxFPS") == "60", refresh.Message);
        Require(f.Service.SyncApplied(profile, E2eInventory(f)).Kind == LaunchSyncKind.Unchanged, "Up to date at 120 Hz");
        Require(f.Service.RestoreOriginals().Complete);
    }
    finally { HeadsetRefresh.PimaxLogFolder = previous; }
});
Test("E2E: after an app update that changed only component files, Launch DCS installs this version's components once", () =>
{
    var f = E2e("components");
    // The update: the same settings, new builds of the engine module and of Quad Views in the distribution.
    void Update(string relative, byte[] bytes) { var path = Path.Combine(f.Service.DistributionRoot, "components", relative); File.WriteAllBytes(path, bytes); AtomicFile.WriteText(path + ".sha256", Hashing.FileSha256(path)); }
    foreach (var (profile, component) in new[] { (E2eB(null), "dcsqvcull/DcsQvCullPayload.dll"),
        (ProfileValidation.ResolveFeatures(new VrProfile { Id = "e2e-qv", Name = "Quad Views only", QuadViews = QuadProvider.QuadViewsFoveated, FoveaSource = FoveaSource.Profile, RefreshFromHeadset = false }), "quadviews/XR_APILAYER_MBUCCHIA_quad_views_foveated.dll") })
    {
        Require(f.Service.SyncApplied(profile, E2eInventory(f)).Kind == LaunchSyncKind.Applied);
        Require(f.Service.SyncApplied(null, E2eInventory(f)).Kind == LaunchSyncKind.Unchanged, component + ": unchanged right after the apply");
        var source = Path.Combine(f.Service.DistributionRoot, "components", component);
        var newer = File.ReadAllBytes(source).Concat(Encoding.ASCII.GetBytes(" (next build)")).ToArray();
        Update(component, newer);
        var installed = f.Service.Originals.ReadCurrent()!.Entries.Single(e => Path.GetFileName(e.Path).Equals(Path.GetFileName(component), StringComparison.OrdinalIgnoreCase)).Path;
        f.Service.PrepareLaunchApplied(); // intact as recorded: only the distribution has a newer build
        var updated = f.Service.SyncApplied(null, E2eInventory(f));
        Require(updated.Kind == LaunchSyncKind.Applied && updated.Message.Contains("(this version of DCS Control installs updated components)"), component + ": " + updated.Message);
        Require(File.ReadAllBytes(installed).AsSpan().SequenceEqual(newer), component + ": the installed file is still the earlier build");
        Require(f.Service.SyncApplied(null, E2eInventory(f)).Kind == LaunchSyncKind.Unchanged, component + ": a second launch writes nothing");
        Require(f.Service.SyncApplied(profile, E2eInventory(f)).Kind == LaunchSyncKind.Unchanged, component + ": nor does the app's draft");
    }
    Require(f.Service.RestoreOriginals().Complete);
});
Test("E2E: Ultraleap turned on or off in Windows after a launch is a change Launch DCS applies; the Checks and Live mode say it waits for the next launch (GitHub #35)", () =>
{
    var f = E2e("hands-state");
    var dll = Make("e2e/hands-state/ultraleap/UltraleapHandTracking.dll", "fixture");
    var manifest = Make("e2e/hands-state/ultraleap/UltraleapHandTracking.json", "{\"file_format_version\":\"1.0.0\",\"api_layer\":{\"name\":\"XR_APILAYER_ULTRALEAP_hand_tracking\",\"library_path\":\"UltraleapHandTracking.dll\",\"api_version\":\"1.0\",\"implementation_version\":\"1\",\"description\":\"fixture\",\"disable_environment\":\"DISABLE_XR_APILAYER_ULTRALEAP_hand_tracking\"}}");
    InventorySnapshot With(bool on, bool running = false) => E2eInventory(f) with { Layers = [new("LocalMachine", manifest, on, "XR_APILAYER_ULTRALEAP_hand_tracking", dll, true)], DcsRunning = running };
    string Layers() => JsonData.Deserialize<LaunchConfiguration>(File.ReadAllText(f.Service.Originals.ReadCurrent()!.Entries.Single(e => Path.GetFileName(e.Path) == "launch.json").Path)).Environment["XR_ENABLE_API_LAYERS"];
    // r2dseu's order: launched with Ultraleap off in Windows, Quad Views and frame generation on, then Ultraleap turned on.
    var profile = E2eB(null);
    Require(f.Service.SyncApplied(profile, With(false)).Kind == LaunchSyncKind.Applied && !Layers().Contains("ULTRALEAP"));
    Require(f.Service.SyncApplied(profile, With(false)).Kind == LaunchSyncKind.Unchanged, "nothing changed yet");
    Require(f.Service.RegisteredLayerChange(With(false)) is null, "the Checks see nothing yet");
    var running = f.Service.RegisteredLayerChange(With(true, running: true));
    Require(running is not null && running.StartsWith("Ultraleap hand tracking was turned on in Windows") && running.Contains("next Launch DCS"), "while DCS runs: at the next launch: " + running);
    Require(f.Service.RegisteredLayerChange(With(true))!.Contains("Launch DCS applies the profile again"), "DCS closed");
    // The Checks list it (and no longer call Ultraleap an add-on that loads first).
    var report = Readiness.Check(profile, With(true, running: true), f.Service);
    Require(report.Checks.Single(c => c.Id == "layers-changed").State == CheckState.Warning, "the Checks: " + string.Join(" | ", report.Checks.Select(c => c.Id)));
    Require(report.Checks.Any(c => c.Id == "hand-tracking" && c.State == CheckState.Pass) && !report.Checks.Any(c => c.Id == "implicit-layers" && c.Detail.Contains("ULTRALEAP")), "Ultraleap is moved, not foreign");
    var on = f.Service.SyncApplied(null, With(true));
    Require(on.Kind == LaunchSyncKind.Applied && on.Message.Contains("(Ultraleap hand tracking was turned on in Windows)"), on.Message);
    Require(Layers().Contains("XR_APILAYER_MBUCCHIA_quad_views_foveated;XR_APILAYER_ULTRALEAP_hand_tracking;XR_APILAYER_XRFrameBridge_diagnostic"), "below Quad Views, above OFXR: " + Layers());
    f.Service.PrepareLaunchApplied();
    Require(f.Service.SyncApplied(profile, With(true)).Kind == LaunchSyncKind.Unchanged && f.Service.RegisteredLayerChange(With(true)) is null, "applied once");
    // Turned off again: the copy below Quad Views goes too (it would load although the pilot turned it off).
    var off = f.Service.SyncApplied(profile, With(false));
    Require(off.Kind == LaunchSyncKind.Applied && off.Message.Contains("(Ultraleap hand tracking was turned off in Windows)") && !Layers().Contains("ULTRALEAP"), off.Message);
    Require(f.Service.SyncApplied(profile, With(false)).Kind == LaunchSyncKind.Unchanged);
    Require(f.Service.RestoreOriginals().Complete);
});
Test("Launch DCS's layer comparison: same layers unchanged, a moved order or another disabled registration is a change", () =>
{
    Dictionary<string, string> Env(string layers, params string[] disabled) { var e = new Dictionary<string, string> { ["XR_ENABLE_API_LAYERS"] = layers, ["XR_API_LAYER_PATH"] = "x", ["DCSVR_QUAD_FOCUS"] = "0" }; foreach (var d in disabled) e[d] = "1"; return e; }
    Require(ControlService.LayerChange(Env("a;b", "DISABLE_A"), Env("a;b", "DISABLE_A")) is null);
    var focus = Env("a;b"); focus["DCSVR_QUAD_FOCUS"] = "1";
    Require(ControlService.LayerChange(Env("a;b"), focus) is null, "other variables are not layers");
    Require(ControlService.LayerChange(Env("q;o;XR_APILAYER_ULTRALEAP_hand_tracking"), Env("q;XR_APILAYER_ULTRALEAP_hand_tracking;o")) == "the OpenXR layers registered in Windows changed", "0.7.0's order");
    Require(ControlService.LayerChange(Env("q"), Env("q", "DISABLE_XR_APILAYER_ULTRALEAP_hand_tracking")) is not null, "a registration now turned off for DCS");
    Require(ControlService.LayerChange(null, Env("q")) is not null, "no record");
});
Test("E2E: the CLI's apply, launch-check and restore write exactly what the app writes", () =>
{
    // The CLI built with this test run (DcsVr.Tests.csproj references it), never an older build lying around.
    var cli = System.Reflection.Assembly.GetExecutingAssembly().GetCustomAttributes(typeof(System.Reflection.AssemblyMetadataAttribute), false)
        .Cast<System.Reflection.AssemblyMetadataAttribute>().FirstOrDefault(a => a.Key == "DcsVrCliPath")?.Value;
    if (cli is null || !File.Exists(cli)) { Skip("the CLI built with the tests was not found (" + (cli ?? "no DcsVrCliPath") + ")"); return; }
    var neural = RealNeuralRuntime();
    var f = E2e("cli"); var baseTree = E2eTree(f, "game", "sg"); var lua = File.ReadAllBytes(f.Options);
    (int Code, string Output) Cli(params string[] arguments)
    {
        var start = new ProcessStartInfo(cli) { UseShellExecute = false, RedirectStandardOutput = true, RedirectStandardError = true, CreateNoWindow = true };
        foreach (var argument in arguments.Concat(["--state", f.Service.StateRoot, "--distribution", f.Service.DistributionRoot])) start.ArgumentList.Add(argument);
        // The child sees what this runner sees (no DCS running, the fixture RTX 4090), even with DCS open on this PC.
        start.Environment["DCSVR_TEST_NO_DCS"] = "1";
        using var process = Process.Start(start)!;
        var output = process.StandardOutput.ReadToEndAsync(); var error = process.StandardError.ReadToEndAsync();
        if (!process.WaitForExit(120000)) { process.Kill(true); throw new Exception("CLI timed out"); }
        return (process.ExitCode, output.Result + error.Result);
    }
    foreach (var (step, draft) in new[] { ("A", E2eA() with { RuntimeManifestPath = f.Pimax }), ("B", E2eB(neural) with { RuntimeManifestPath = f.Pimax }), ("D", E2eD() with { RuntimeManifestPath = f.SteamVr }) })
    {
        // The app: Apply without launching.
        Require(f.Service.SyncApplied(draft, E2eInventory(f)).Kind == LaunchSyncKind.Applied);
        var app = E2eTree(f, "game", "sg", "state/managed"); var appStatus = f.Service.Originals.Status();
        Require(f.Service.RestoreOriginals().Complete);
        // The CLI, with the same profile file.
        var file = Path.Combine(f.Base, step + ".json"); f.Service.SaveProfile(draft, file);
        var applied = Cli("apply", "--profile", file, "--dcs", f.Exe, "--options", f.Options);
        Require(applied.Code == 0, step + ": " + applied.Output);
        var cliTree = E2eTree(f, "game", "sg", "state/managed");
        Require(cliTree.SequenceEqual(app), step + ": the CLI wrote other files than the app: " + E2eDiff(app, cliTree));
        var cliStatus = f.Service.Originals.Status();
        Require(cliStatus.Count == appStatus.Count && cliStatus.Files.Select(i => i.Path + i.Action + i.Foreign).SequenceEqual(appStatus.Files.Select(i => i.Path + i.Action + i.Foreign)), step + ": other originals");
        var check = Cli("launch-check"); Require(check.Code == 0 && check.Output.Contains(f.Exe), step + ": " + check.Output);
        f.Service.PrepareLaunchApplied();
        Require(f.Service.SyncApplied(draft, E2eInventory(f)).Kind == LaunchSyncKind.Unchanged, step + ": the app sees the CLI's apply as its own");
        var restored = Cli("restore"); Require(restored.Code == 0, step + ": " + restored.Output);
        Require(File.ReadAllBytes(f.Options).AsSpan().SequenceEqual(lua) && E2eTree(f, "game", "sg").SequenceEqual(baseTree), step + ": the CLI's restore");
        E2eCheckClean(f, step + " CLI restore");
    }
});
Test("UI rules match C#: app.js's <uses-rules> give VrProfile.Uses* and ResolveFeatures over a table of profiles (Node)", () =>
{
    // Until the bridge sends the computed flags, the UI repeats these rules; this keeps the two in step.
    var eye = new VrProfile { QuadViews = QuadProvider.QuadViewsFoveated, Gaze = GazeMode.EyeTracked };
    var fg = eye with { FrameGen = FrameGeneration.Nvidia, Runtime = RuntimeKind.Pimax };
    VrProfile[] table =
    [
        new(), new() { QuadViews = QuadProvider.None, FoveatedDlss = true }, new() { QuadViews = QuadProvider.QuadViewsFoveated, FoveatedDlss = true },
        new() { QuadViews = QuadProvider.QuadViewsFoveated, FoveatedDlss = true, NeuralRendering = true }, new() { QuadViews = QuadProvider.PimaxNative, NeuralRendering = true },
        new() { QuadViews = QuadProvider.PimaxNative, Runtime = RuntimeKind.SboysSteamVr }, new() { QuadViews = QuadProvider.PimaxNative, FoveatedDlss = true },
        new() { QuadViews = QuadProvider.None, NeuralRendering = true, Runtime = RuntimeKind.SboysSteamVr },
        eye with { PupilShift = true }, eye with { PupilShift = true, Desktop = true }, eye with { QuadViews = QuadProvider.PimaxNative, DepthBoost = true, DepthBoostMode = DepthBoostMode.Enhanced },
        eye with { Gaze = GazeMode.Fixed, DepthBoost = true, PupilShift = true }, eye with { QuadViews = QuadProvider.None, DepthBoost = true, DepthBoostRealisticMax = 1.1 },
        new() { ColorMode = ColorMode.Fix }, new() { ColorModeKey = "120:6" }, new() { ColorModeKey = "ctrl+shift+f12" }, new() { ColorModeKey = "0:3" }, new() { ColorModeKey = " junk " },
        new() { Desktop = true, ColorMode = ColorMode.Enhanced, GVision = true, ColorModeKey = "120:6" }, eye with { GVision = true, GVisionUseGaze = true },
        eye with { GVision = true, GVisionUseGaze = false }, eye with { GazeDof = true }, new() { GazeDof = true }, eye with { QuadViewsLayerDirectory = "   " },
        eye with { QuadViewsLayerDirectory = @"C:\qv" }, eye with { Desktop = true, DepthBoost = true, GazeDof = true },
        new() { FrameGen = FrameGeneration.Nvidia }, new() { FrameGen = FrameGeneration.FidelityFx, FrameGenFactor = 3 }, new() { FrameGen = FrameGeneration.Nvidia, FrameGenFactor = 2 },
        new() { FrameGen = FrameGeneration.Nvidia, FrameGenAdaptiveCadence = false }, new() { FrameGen = FrameGeneration.Nvidia, Desktop = true }, new() { FrameGenAdaptiveCadence = true },
        eye with { PeripheryDlssPreset = PeripheryDlssPreset.E, EngineOptimizations = true }, new() { QuadViews = QuadProvider.QuadViewsFoveated, PeripheryDlssPreset = PeripheryDlssPreset.K, EngineOptimizations = true },
        new() { QuadViews = QuadProvider.PimaxNative, PeripheryDlssPreset = PeripheryDlssPreset.M, EngineOptimizations = true }, new() { QuadViews = QuadProvider.QuadViewsFoveated, PeripheryDlssPreset = PeripheryDlssPreset.E },
        new() { Desktop = true, QuadViews = QuadProvider.QuadViewsFoveated, PeripheryDlssPreset = PeripheryDlssPreset.F, EngineOptimizations = true }, eye with { QuadViewsLayerDirectory = @"C:\qv", PeripheryDlssPreset = PeripheryDlssPreset.E, EngineOptimizations = true },
        // Foveated frame generation: on and off, each thing it needs missing in turn (NVIDIA, the Pimax route, the bundled Quad Views, VR).
        fg with { FrameGenFoveated = true }, fg, fg with { FrameGenFoveated = true, FrameGen = FrameGeneration.FidelityFx }, fg with { FrameGenFoveated = true, FrameGen = FrameGeneration.Off },
        fg with { FrameGenFoveated = true, Runtime = RuntimeKind.SboysSteamVr }, HeadsetRoute.WithQuest3Focus(fg with { FrameGenFoveated = true, Runtime = RuntimeKind.VirtualDesktop }), fg with { FrameGenFoveated = true, QuadViewsLayerDirectory = @"C:\qv" }, fg with { FrameGenFoveated = true, QuadViews = QuadProvider.PimaxNative },
        fg with { FrameGenFoveated = true, QuadViews = QuadProvider.None }, fg with { FrameGenFoveated = true, Desktop = true },
        // Sharp HUD: frame generation with Depth boost.
        fg with { FrameGenHudSymbology = true, DepthBoost = true }, fg with { FrameGenHudSymbology = true }, fg with { FrameGenHudSymbology = true, DepthBoost = true, FrameGen = FrameGeneration.Off },
        fg with { FrameGenHudSymbology = true, DepthBoost = true, Gaze = GazeMode.Fixed }, fg with { DepthBoost = true }, fg with { FrameGenHudSymbology = true, DepthBoost = true, Desktop = true },
        // The headset panel: always with frame generation; without it by its switch, and then only with a key or visible at start.
        new() { HeadsetPanel = true }, new() { HeadsetPanel = true, DiagnosticOverlayKey = "Off" }, new() { HeadsetPanel = true, DiagnosticOverlayKey = "0:0" }, new() { HeadsetPanel = true, DiagnosticOverlayKey = "0:0", DiagnosticOverlayAtStart = true },
        new() { HeadsetPanel = true, DiagnosticOverlayKey = "junk" }, new() { HeadsetPanel = true, DiagnosticOverlayKey = "120:6" }, new() { DiagnosticOverlayAtStart = true }, new() { HeadsetPanel = true, Desktop = true },
        new() { FrameGen = FrameGeneration.FidelityFx, DiagnosticOverlayKey = "Off" }, new() { FrameGen = FrameGeneration.Nvidia, Desktop = true, HeadsetPanel = true },
        // Periphery stability and Far depth: the bundled Quad Views in VR, with or without Engine Optimizations.
        eye with { PeripheryStability = true, FarDepth = true, EngineOptimizations = true }, eye with { PeripheryStability = true, FarDepth = true }, eye with { PeripheryStability = false, FarDepth = false, EngineOptimizations = true },
        eye with { PeripheryStability = true, FarDepth = true, EngineOptimizations = true, QuadViewsLayerDirectory = @"C:\qv" }, eye with { PeripheryStability = true, FarDepth = true, EngineOptimizations = true, Desktop = true },
        new() { QuadViews = QuadProvider.PimaxNative, PeripheryStability = true, FarDepth = true, EngineOptimizations = true },
        // Recorders on emulated command lists: Engine Optimizations and a recorder on.
        new() { EngineRecordersEmulatedLists = true, EngineOptimizations = true, EngineShadowRecorder = true, EngineGBufferRecorder = false }, new() { EngineRecordersEmulatedLists = true, EngineOptimizations = true, EngineShadowRecorder = false, EngineGBufferRecorder = true },
        new() { EngineRecordersEmulatedLists = true, EngineOptimizations = true, EngineShadowRecorder = false, EngineGBufferRecorder = false }, new() { EngineRecordersEmulatedLists = true, EngineOptimizations = false, EngineShadowRecorder = true },
        new() { EngineRecordersEmulatedLists = false, EngineOptimizations = true, EngineShadowRecorder = true },
        // The layer's own gaze (OpenXR eye gaze): stereo or a fixed Quad Views focus on the Pimax runtime, not on Sboys.
        new() { QuadViews = QuadProvider.None, PupilShift = true, GazeDof = true }, new() { QuadViews = QuadProvider.None, PupilShift = true, Runtime = RuntimeKind.SboysSteamVr },
        new() { Gaze = GazeMode.Fixed, GVision = true, GVisionUseGaze = true }, new() { Gaze = GazeMode.Fixed, GazeDof = true, Runtime = RuntimeKind.SboysSteamVr },
        new() { QuadViews = QuadProvider.PimaxNative, Gaze = GazeMode.Fixed, PupilShift = true }, new() { QuadViews = QuadProvider.None, PupilShift = true, Desktop = true },
        // 3D headphone audio: the layer for the head pose in VR only, with Follow the head on; on a monitor too.
        new() { BinauralAudio = true }, new() { BinauralAudio = true, Desktop = true }, new() { BinauralAudio = true, BinauralLateHeadTracking = false }, new() { BinauralLateHeadTracking = true },
        eye with { BinauralAudio = true, PupilShift = true }, new() { BinauralAudio = true, Runtime = RuntimeKind.VirtualDesktop, QuadViews = QuadProvider.None },
    ];
    var dir = PathPolicy.UnderRoot(root, "uses-rules"); Directory.CreateDirectory(dir);
    var profiles = Path.Combine(dir, "profiles.json"); File.WriteAllText(profiles, "[" + string.Join(",", table.Select(p => JsonData.ProfileNode(p).ToJsonString())) + "]"); // as the bridge sends them (every key)
    var harness = Path.Combine(dir, "harness.js");
    File.WriteAllText(harness, """
        const fs = require('fs'), vm = require('vm');
        const [, , appPath, profilesPath] = process.argv;
        const regions = [...fs.readFileSync(appPath, 'utf8').matchAll(/\/\/ <uses-rules>\r?\n([\s\S]*?)\/\/ <\/uses-rules>/g)].map(m => m[1]);
        if (regions.length === 0) throw new Error('No <uses-rules> region in app.js');
        const profiles = JSON.parse(fs.readFileSync(profilesPath, 'utf8'));
        const result = vm.runInNewContext(regions.join('\n') + `
        ;profiles.map(p0 => {
          const p = JSON.parse(JSON.stringify(p0)), r = resolveFeatures(JSON.parse(JSON.stringify(p0)));
          return {eyeTrackedVr:eyeTrackedVr(p), layerOwnGaze:layerOwnGaze(p), layerGaze:layerGaze(p), usesPupilShift:usesPupilShift(p), usesDepthBoost:usesDepthBoost(p), usesPerceptionLayer:Boolean(usesPerceptionLayer(p)),
            usesColorKey:usesColorKey(p), colorOn:Boolean(colorOn(p)), usesGazeDof:usesGazeDof(p), gVisionOn:gVisionOn(p), usesVisualRealism:Boolean(usesVisualRealism(p)),
            usesGazePublish:Boolean(usesGazePublish(p)), usesPeripheryDlssPreset:usesPeripheryDlssPreset(p), foveatedSr:foveatedSr(p), dlss:featureState(p).dlss, stereoCheeky:stereoCheeky(p), quad:Boolean(quad(p)),
            nativeAllowed:Boolean(nativeAllowed(p)), depthMax:depthMax(p), usesAdaptiveCadence:usesAdaptiveCadence(p), capDivider:capDivider(p), resolvedFoveatedDlss:Boolean(r.foveatedDlss), resolvedQuadViews:r.quadViews, resolvedQuadFocusAdapter:r.quadFocusAdapter,
            usesFoveatedFg:usesFoveatedFg(p), usesHudSymbology:usesHudSymbology(p), usesHeadsetPanel:usesHeadsetPanel(p), usesPeripheryStability:usesPeripheryStability(p), usesFarDepth:usesFarDepth(p), usesRecordersEmulatedLists:usesRecordersEmulatedLists(p),
            usesBinauralAudio:usesBinauralAudio(p), usesHeadPosePublish:usesHeadPosePublish(p)};
        })`, {profiles});
        // The slider values of Pimax Play, 1 to 100, through each conversion.
        const pimax = vm.runInNewContext(regions.join('\n') + `
        ;Array.from({length:100}, (_, i) => i + 1).map(v => ({quickFromShare:PIMAX.quickFromShare(v / 100), shareFromQuick:PIMAX.shareFromQuick(v), centerFromDensity:PIMAX.centerFromDensity(v / 50),
          densityFromCenter:PIMAX.densityFromCenter(v * 2), peripheralPercent:PIMAX.peripheralPercent(PIMAX.peripheryFromPercent(v)), peripheryFromPercent:PIMAX.peripheryFromPercent(v),
          offsetFromStored:PIMAX.offsetFromStored((v * 2 - 101) / 200), storedFromOffset:PIMAX.storedFromOffset(v * 2 - 101)}))`, {});
        process.stdout.write(JSON.stringify({result, pimax}));
        """);
    ProcessStartInfo start = new("node") { UseShellExecute = false, RedirectStandardOutput = true, RedirectStandardError = true, CreateNoWindow = true };
    foreach (var argument in new[] { harness, Path.Combine(workspace, "src/DcsVr.App/ui/app.js"), profiles }) start.ArgumentList.Add(argument);
    Process node;
    try { node = Process.Start(start)!; }
    catch (System.ComponentModel.Win32Exception) { Skip("node is not on PATH"); return; }
    string output, error;
    using (node)
    {
        var read = node.StandardOutput.ReadToEndAsync(); var readError = node.StandardError.ReadToEndAsync();
        if (!node.WaitForExit(60000)) { node.Kill(true); throw new Exception("node timed out"); }
        output = read.Result; error = readError.Result;
        Require(node.ExitCode == 0, "node: " + error);
    }
    using var json = System.Text.Json.JsonDocument.Parse(output);
    var rows = json.RootElement.GetProperty("result").EnumerateArray().ToArray(); Require(rows.Length == table.Length, "one result per profile");
    var mismatches = new List<string>();
    var sliders = json.RootElement.GetProperty("pimax").EnumerateArray().ToArray(); Require(sliders.Length == 100, "one result per slider value");
    for (var v = 1; v <= 100; v++)
    {
        var conversions = new Dictionary<string, double>
        {
            ["quickFromShare"] = PimaxPlayUnits.QuickFovFromShare(v / 100.0), ["shareFromQuick"] = PimaxPlayUnits.ShareFromQuickFov(v), ["centerFromDensity"] = PimaxPlayUnits.CenterFromDensity(v / 50.0),
            ["densityFromCenter"] = PimaxPlayUnits.DensityFromCenter(v * 2), ["peripheralPercent"] = PimaxPlayUnits.PeripheralPercent(PimaxPlayUnits.PeripheryFromPercent(v)), ["peripheryFromPercent"] = PimaxPlayUnits.PeripheryFromPercent(v),
            // Vertical Offset -99 to 99 in steps of 2 (the 100 values of this table).
            ["offsetFromStored"] = PimaxPlayUnits.OffsetFromStored((v * 2 - 101) / 200.0), ["storedFromOffset"] = PimaxPlayUnits.StoredFromOffset(v * 2 - 101),
        };
        foreach (var (key, value) in conversions)
            if (!sliders[v - 1].TryGetProperty(key, out var actual) || Math.Abs(actual.GetDouble() - value) > 1e-12) mismatches.Add($"Pimax slider {v}: {key} UI={(actual.ValueKind == System.Text.Json.JsonValueKind.Number ? actual.GetRawText() : "missing")} C#={value:R}");
    }
    for (var i = 0; i < table.Length; i++)
    {
        var p = table[i]; var resolved = ProfileValidation.ResolveFeatures(p);
        var expected = new Dictionary<string, object>
        {
            ["eyeTrackedVr"] = p.UsesEyeTrackedVr, ["layerOwnGaze"] = p.UsesLayerOwnGaze, ["layerGaze"] = p.UsesLayerGaze, ["usesPupilShift"] = p.UsesPupilShift, ["usesDepthBoost"] = p.UsesDepthBoost, ["usesPerceptionLayer"] = p.UsesPerceptionLayer,
            ["usesColorKey"] = p.UsesColorModeKey, ["colorOn"] = p.UsesColorMode, ["usesGazeDof"] = p.UsesGazeDof, ["gVisionOn"] = p.UsesGVision, ["usesVisualRealism"] = p.UsesVisualRealism,
            ["usesGazePublish"] = p.UsesGazePublish, ["usesPeripheryDlssPreset"] = p.UsesPeripheryDlssPreset, ["foveatedSr"] = p.UsesFoveatedDlss, ["dlss"] = p.UsesCheeky, ["stereoCheeky"] = p.UsesCheeky && p.QuadViews == QuadProvider.None,
            ["quad"] = p.UsesBundledQuadViews, ["nativeAllowed"] = ProfileValidation.ResolveFeatures(p with { QuadViews = QuadProvider.PimaxNative }).QuadViews == QuadProvider.PimaxNative,
            ["depthMax"] = p.DepthBoostActiveMax, ["usesAdaptiveCadence"] = p.UsesAdaptiveCadence, ["capDivider"] = (double)FramePacing.CapDivider(p), ["resolvedFoveatedDlss"] = resolved.FoveatedDlss, ["resolvedQuadViews"] = resolved.QuadViews.ToString(), ["resolvedQuadFocusAdapter"] = resolved.QuadFocusAdapter,
            ["usesFoveatedFg"] = p.UsesFoveatedFrameGen, ["usesHudSymbology"] = p.UsesHudSymbology, ["usesHeadsetPanel"] = p.UsesHeadsetPanel, ["usesPeripheryStability"] = p.UsesPeripheryStability, ["usesFarDepth"] = p.UsesFarDepth,
            ["usesRecordersEmulatedLists"] = p.UsesRecordersEmulatedLists, ["usesBinauralAudio"] = p.UsesBinauralAudio, ["usesHeadPosePublish"] = p.UsesHeadPosePublish,
        };
        foreach (var (key, value) in expected)
        {
            if (!rows[i].TryGetProperty(key, out var actual)) { mismatches.Add($"profile {i}: {key} missing"); continue; }
            var same = value switch
            {
                bool b => actual.ValueKind == (b ? System.Text.Json.JsonValueKind.True : System.Text.Json.JsonValueKind.False),
                double d => actual.ValueKind == System.Text.Json.JsonValueKind.Number && Math.Abs(actual.GetDouble() - d) < 1e-9,
                _ => actual.ValueKind == System.Text.Json.JsonValueKind.String && actual.GetString() == (string)value,
            };
            if (!same) mismatches.Add($"profile {i}: {key} UI={actual.GetRawText()} C#={value}");
        }
    }
    Require(mismatches.Count == 0, "app.js differs from C#:\n  " + string.Join("\n  ", mismatches));
});
// ---- 3D headphone audio (docs/BINAURAL_AUDIO.md) ------------------------------------------------------------------
VrProfile AudioOn(VrProfile? p = null) => (p ?? new VrProfile()) with { BinauralAudio = true };
T Throws2<T>(Action action) where T : Exception { try { action(); } catch (T e) { return e; } throw new Exception("Expected " + typeof(T).Name); }
Test("3D audio: off by default with the generic ears; the profile round-trips every audio setting through JSON", () =>
{
    var p = new VrProfile();
    Require(!p.BinauralAudio && p.BinauralHrtf == "default" && p.HeadCircumferenceCm == 57 && p.BinauralLateHeadTracking && p.BinauralNearField && p.BinauralMaxObjects == 48
        && p.BinauralLevelTrimDb == 0 && p.BinauralCpuBudgetPercent == 25 && p.BinauralExcludeContexts is null && !p.BinauralLogVoices && p.AudioToggleKey == "117:6", "defaults");
    Require(!p.UsesBinauralAudio && !p.UsesHeadPosePublish && !p.UsesEngineModule && !p.UsesPerceptionLayer, "off: no module, no layer");
    var all = p with { BinauralAudio = true, BinauralHrtf = "My ears", HeadCircumferenceCm = 59.5, BinauralLateHeadTracking = false, BinauralNearField = false, BinauralMaxObjects = 32,
        BinauralLevelTrimDb = -3.5, BinauralCpuBudgetPercent = 40, BinauralExcludeContexts = "3, 1", BinauralLogVoices = true, AudioToggleKey = "119:5" };
    var json = JsonData.Serialize(all);
    Require(JsonData.Deserialize<VrProfile>(json) == all && JsonData.ProfileNode(p)["headCircumferenceCm"]?.GetValue<double>() == 57, "round trip; the profile node has them at their defaults");
    foreach (var derived in new[] { "usesBinauralAudio", "usesHeadPosePublish", "usesAudioToggleKey", "perceptionLayerRequired" })
        Require(!json.Contains("\"" + derived + "\"", StringComparison.Ordinal), "a derived value is not saved (0.6.6 refuses keys it does not know): " + derived);
    // A profile saved before 3D audio existed loads with it off and the defaults.
    // (At their defaults they are not written at all: the 0.7.0 profile test above.)
    var node = System.Text.Json.Nodes.JsonNode.Parse(JsonData.Serialize(new VrProfile { Id = "old", Name = "Old" }))!.AsObject();
    foreach (var key in new[] { "binauralAudio", "binauralHrtf", "headCircumferenceCm", "binauralLateHeadTracking", "binauralNearField", "binauralMaxObjects", "binauralLevelTrimDb", "binauralCpuBudgetPercent", "binauralExcludeContexts", "binauralLogVoices", "audioToggleKey" })
        Require(!node.ContainsKey(key), "not saved at its default: " + key);
    Require(JsonData.Deserialize<VrProfile>(node.ToJsonString()) == new VrProfile { Id = "old", Name = "Old" }, "an older profile loads with 3D audio off");
});
Test("3D audio: the engine module is installed for it alone (also on a monitor), and the layer only for the head pose in VR", () =>
{
    var vr = AudioOn();
    Require(vr.UsesEngineModule && vr.EngineModuleRequired && vr.UsesHeadPosePublish && vr.UsesPerceptionLayer && !vr.PerceptionLayerRequired, "VR: module and layer (optional)");
    var monitor = AudioOn() with { Desktop = true };
    Require(monitor.ForLaunch().UsesBinauralAudio && monitor.ForLaunch().UsesEngineModule && !monitor.ForLaunch().UsesHeadPosePublish && !monitor.ForLaunch().UsesPerceptionLayer, "monitor: module, no layer");
    Require(!(vr with { BinauralLateHeadTracking = false }).UsesPerceptionLayer, "no head tracking: no layer");
    Require((vr with { PupilShift = true, Gaze = GazeMode.EyeTracked, QuadViews = QuadProvider.QuadViewsFoveated }).PerceptionLayerRequired, "with Pupil shift the layer is required as before");
    var ini = ConfigurationWriters.DcsQvCull(vr);
    Require(ini.Contains("PerceptionOnly=1\n") && ini.Contains("\n[Audio]\nBinaural=1\n"), "Perception-only mode with [Audio]");
});
Test("3D audio: DcsQvCull.ini [Audio] and [Hotkeys] AudioToggle carry every setting, clamped, and nothing while it is off", () =>
{
    Dictionary<string, string> Sections(string text) => IniFile.Parse(text.ReplaceLineEndings("\n"));
    var off = ConfigurationWriters.DcsQvCull(new VrProfile { EngineOptimizations = true });
    Require(!off.Contains("[Audio]") && !off.Contains("AudioToggle"), "off: the file is as before");
    var on = AudioOn(new VrProfile { EngineOptimizations = true });
    var text = ConfigurationWriters.DcsQvCull(on).ReplaceLineEndings("\n");
    Require(text.Contains("\n[Audio]\nBinaural=1\nHrtf=default\nHeadCircumferenceCm=57\nLateHeadTracking=1\nNearField=1\nMaxObjects=48\nLevelTrimDb=0\nCpuBudgetPercent=25\nLogVoices=0\n"), "defaults:\n" + text);
    Require(text.Contains("\nToggle=122:6\n; 3D headphone audio off and on in flight (DCS's own panning while off).\nAudioToggle=117:6\n"), "the key in the one [Hotkeys] section");
    Require(text.IndexOf("[Hotkeys]", StringComparison.Ordinal) == text.LastIndexOf("[Hotkeys]", StringComparison.Ordinal), "one [Hotkeys] section");
    // Every setting reaches the file and reads back as the profile's value (model → writer → reader).
    var all = on with { BinauralHrtf = "My ears", HeadCircumferenceCm = 59.5, BinauralLateHeadTracking = false, BinauralNearField = false, BinauralMaxObjects = 32, BinauralLevelTrimDb = -3.5,
        BinauralCpuBudgetPercent = 40, BinauralExcludeContexts = " 5, 1,3 ", BinauralLogVoices = true, AudioToggleKey = "119:5" };
    var read = Sections(ConfigurationWriters.DcsQvCull(all));
    Require(read["Audio.Binaural"] == "1" && read["Audio.Hrtf"] == "My ears" && read["Audio.HeadCircumferenceCm"] == "59.5" && read["Audio.LateHeadTracking"] == "0" && read["Audio.NearField"] == "0"
        && read["Audio.MaxObjects"] == "32" && read["Audio.LevelTrimDb"] == "-3.5" && read["Audio.CpuBudgetPercent"] == "40" && read["Audio.ExcludeContexts"] == "1,3,5" && read["Audio.LogVoices"] == "1"
        && read["Hotkeys.AudioToggle"] == "119:5", "read back: " + string.Join(", ", read.Where(k => k.Key.StartsWith("Audio.")).Select(k => k.Key + "=" + k.Value)));
    // Out of range or not usable: clamped to the module's range, a bad name and bad contexts left to the defaults.
    var wild = Sections(ConfigurationWriters.DcsQvCull(on with { HeadCircumferenceCm = 100, BinauralMaxObjects = 1, BinauralLevelTrimDb = double.NaN, BinauralCpuBudgetPercent = 99, BinauralHrtf = "..\\evil", BinauralExcludeContexts = "9" }));
    Require(wild["Audio.HeadCircumferenceCm"] == "66" && wild["Audio.MaxObjects"] == "8" && wild["Audio.LevelTrimDb"] == "0" && wild["Audio.CpuBudgetPercent"] == "50" && wild["Audio.Hrtf"] == "default" && !wild.ContainsKey("Audio.ExcludeContexts"), "clamped");
    // The plan replaces a set missing from the library with the generic one.
    Require(Sections(ConfigurationWriters.DcsQvCull(all, null, hrtf: "default"))["Audio.Hrtf"] == "default", "the plan's replacement");
    Require(ConfigurationWriters.DcsQvCull(on with { EngineOptimizations = true, EngineDevMode = true }).Split('\n').Count(l => l.Trim() == "[Audio]") == 1, "developer mode keeps one [Audio]");
});
Test("3D audio: PupilShift.ini [HeadPose] Publish=1 only for the head pose in VR; the layer alone for it needs no eye gaze", () =>
{
    string Layer(VrProfile p) => ConfigurationWriters.PupilShift(p).ReplaceLineEndings("\n");
    var vr = AudioOn();
    Require(Layer(vr).TrimEnd().EndsWith("\n\n; 3D headphone audio: the head pose for the engine module, so sounds follow the head between DCS frames.\n[HeadPose]\nPublish=1", StringComparison.Ordinal)
        && IniFile.Parse(Layer(vr))["HeadPose.Publish"] == "1", Layer(vr));
    Require(Layer(vr).Contains("\n\n; The layer runs only for 3D audio's head pose: no eye gaze.\nOpenXrEyeGaze=0"), "no gaze for the head pose alone");
    foreach (var none in new[] { new VrProfile(), vr with { BinauralLateHeadTracking = false }, vr with { Desktop = true } })
        Require(!Layer(none).Contains("HeadPose") && !Layer(none).Contains("OpenXrEyeGaze"), "nothing without the head pose");
    var pupil = vr with { PupilShift = true, QuadViews = QuadProvider.QuadViewsFoveated, Gaze = GazeMode.EyeTracked };
    Require(Layer(pupil).Contains("[HeadPose]\nPublish=1") && !Layer(pupil).Contains("OpenXrEyeGaze"), "with Pupil shift the gaze stays");
    var both = vr with { QuadViews = QuadProvider.QuadViewsFoveated, PeripheryDlssPreset = PeripheryDlssPreset.E, EngineOptimizations = true };
    Require(Layer(both).Contains("; The layer runs only for the Periphery DLSS preset and 3D audio's head pose: no eye gaze.\nOpenXrEyeGaze=0"), "both");
    Require(Layer(both with { BinauralAudio = false }).Contains("; The layer runs only for the Periphery DLSS preset: no eye gaze.\nOpenXrEyeGaze=0"), "the preset alone as before");
});
Test("3D audio: the app's keys, defaults and ranges are binaural_config.h's (the module reads that table)", () =>
{
    var header = Path.Combine(workspace, "native/binaural/include/binaural_config.h");
    if (!File.Exists(header)) { Skip("native/binaural/include/binaural_config.h is not here"); return; }
    var text = File.ReadAllText(header);
    var keys = System.Text.RegularExpressions.Regex.Matches(text, @"\{L""(\w+)"", KeyType::(\w+), ([-\d.]+), ([-\d.]+), ([-\d.]+), ""(\w+)""\}")
        .ToDictionary(m => m.Groups[1].Value, m => (Type: m.Groups[2].Value, Default: double.Parse(m.Groups[3].Value, System.Globalization.CultureInfo.InvariantCulture),
            Min: double.Parse(m.Groups[4].Value, System.Globalization.CultureInfo.InvariantCulture), Max: double.Parse(m.Groups[5].Value, System.Globalization.CultureInfo.InvariantCulture)));
    // Cockpit space's three keys (docs/COCKPIT_SPACE.md section 7) come into the table with the core's branch
    // (feat/cspace-core); until it is merged here the app writes them ahead of the table.
    string[] cockpitKeys = ["CockpitSpace", "CockpitSpaceFamily", "CockpitSpaceCanopy"];
    var tableHasSpace = keys.ContainsKey("CockpitSpace");
    Require(keys.Count == (tableHasSpace ? 13 : 10), "the table's keys: " + string.Join(", ", keys.Keys));
    string Const(string name) => System.Text.RegularExpressions.Regex.Match(text, name + @" = L""([^""]*)""").Groups[1].Value;
    Require(Const("kSection") == Binaural.Section && Const("kKillFlagFile") == Binaural.KillFlag && Const("kHotkeyKey") == "AudioToggle" && Const("kHotkeySection") == "Hotkeys"
        && Const("kHrtfFolder") == Binaural.HrtfFolder && Const("kDefaultHrtfName") == Binaural.DefaultHrtf && Const("kPosePublishSection") == Binaural.PoseSection && Const("kPosePublishKey") == Binaural.PoseKey, "names");
    var written = IniFile.Parse(ConfigurationWriters.DcsQvCull(AudioOn() with { BinauralExcludeContexts = "1" }).ReplaceLineEndings("\n")).Keys.Where(k => k.StartsWith("Audio.", StringComparison.Ordinal)).Select(k => k[6..]).ToHashSet();
    Require(written.SetEquals(tableHasSpace ? keys.Keys : keys.Keys.Concat(cockpitKeys)), "the app writes exactly the table's keys: " + string.Join(", ", written.Order()));
    if (tableHasSpace)
        Require(keys["CockpitSpace"] is { Type: "Int", Default: Binaural.CockpitSpaceDefault, Min: Binaural.CockpitSpaceMin, Max: Binaural.CockpitSpaceMax } && keys["CockpitSpaceCanopy"] is { Type: "Bool", Default: 1, Min: 0, Max: 1 }
            && keys["CockpitSpaceFamily"].Type == "Text" && new VrProfile().CockpitSpace == Binaural.CockpitSpaceDefault, "cockpit space keys as the table has them");
    var p = new VrProfile();
    var expected = new Dictionary<string, (double Default, double Min, double Max)>
    {
        ["HeadCircumferenceCm"] = (p.HeadCircumferenceCm, Binaural.HeadCircumferenceMin, Binaural.HeadCircumferenceMax), ["MaxObjects"] = (p.BinauralMaxObjects, Binaural.MaxObjectsMin, Binaural.MaxObjectsMax),
        ["LevelTrimDb"] = (p.BinauralLevelTrimDb, Binaural.LevelTrimMin, Binaural.LevelTrimMax), ["CpuBudgetPercent"] = (p.BinauralCpuBudgetPercent, Binaural.CpuBudgetMin, Binaural.CpuBudgetMax),
        ["LateHeadTracking"] = (p.BinauralLateHeadTracking ? 1 : 0, 0, 1), ["NearField"] = (p.BinauralNearField ? 1 : 0, 0, 1), ["LogVoices"] = (p.BinauralLogVoices ? 1 : 0, 0, 1), ["Binaural"] = (0, 0, 1),
    };
    foreach (var (key, (def, min, max)) in expected)
        Require(keys[key].Default == def && keys[key].Min == min && keys[key].Max == max, $"{key}: header {keys[key].Default} {keys[key].Min}..{keys[key].Max}, app {def} {min}..{max}");
    // The interface's slider ranges are the same (app.js field(...,'number',[min,max,step])).
    var app = File.ReadAllText(Path.Combine(workspace, "src/DcsVr.App/ui/app.js"));
    foreach (var (path, key) in new[] { ("headCircumferenceCm", "HeadCircumferenceCm"), ("binauralMaxObjects", "MaxObjects"), ("binauralLevelTrimDb", "LevelTrimDb"), ("binauralCpuBudgetPercent", "CpuBudgetPercent") })
    {
        var m = System.Text.RegularExpressions.Regex.Match(app, @"field\([^,()]+,'" + path + @"',.*?'number',\[([-\d.]+),([-\d.]+),");
        Require(m.Success && double.Parse(m.Groups[1].Value, System.Globalization.CultureInfo.InvariantCulture) == keys[key].Min && double.Parse(m.Groups[2].Value, System.Globalization.CultureInfo.InvariantCulture) == keys[key].Max, "slider range of " + path);
    }
    // The module and the app derive the same head radius (binaural_config.h HeadRadiusFromCircumferenceCm).
    Require(Math.Abs(Binaural.HeadRadiusMm(57) - 90.7183) < 1e-3 && Binaural.HeadRadiusMm(10) == Binaural.HeadRadiusMm(48) && Binaural.HeadRadiusMm(double.NaN) == Binaural.HeadRadiusMm(57), "head radius");
    // The converter's near-field floor (what its report says about a set measured closer) is the renderer's.
    var core = File.ReadAllText(Path.Combine(workspace, "native/binaural/include/binaural_core.h"));
    var floor = System.Text.RegularExpressions.Regex.Match(core, @"kNearFieldFloorM = ([\d.]+)f;");
    Require(floor.Success && double.Parse(floor.Groups[1].Value, System.Globalization.CultureInfo.InvariantCulture) == DcsVr.Core.Hrtf.HrtfConverter.NearFieldFloorM, "near-field floor: " + floor.Value);
});
// ---- Cockpit space (docs/COCKPIT_SPACE.md, APP tests P1-P10) ------------------------------------------------------------
Test("Cockpit space: Subtle, automatic and canopy by default, saved only when changed, written to [Audio] clamped, checked by Checks (P1, P9)", () =>
{
    var p = new VrProfile();
    Require(p.CockpitSpace == 1 && p.CockpitSpaceFamily == "auto" && p.CockpitSpaceCanopy, "defaults");
    var node = System.Text.Json.Nodes.JsonNode.Parse(JsonData.Serialize(new VrProfile { Id = "x", Name = "X" }))!.AsObject();
    Require(!node.ContainsKey("cockpitSpace") && !node.ContainsKey("cockpitSpaceFamily") && !node.ContainsKey("cockpitSpaceCanopy"), "not saved at their defaults (an earlier version opens the profile)");
    var all = AudioOn() with { CockpitSpace = 3, CockpitSpaceFamily = " Helicopter ", CockpitSpaceCanopy = false };
    var json = JsonData.Serialize(all);
    Require(all.CockpitSpaceFamily == "helicopter" && JsonData.Deserialize<VrProfile>(json) == all && json.Contains("\"cockpitSpace\": 3", StringComparison.Ordinal) && json.Contains("\"cockpitSpaceFamily\": \"helicopter\"", StringComparison.Ordinal)
        && json.Contains("\"cockpitSpaceCanopy\": false", StringComparison.Ordinal), "round trip: " + json.Length);
    Require(JsonData.Deserialize<VrProfile>("{\"cockpitSpaceFamily\": null}").CockpitSpaceFamily == "auto" && JsonData.Deserialize<VrProfile>("{\"cockpitSpaceFamily\": \"  \"}").CockpitSpaceFamily == "auto", "blank is automatic");
    string Ini(VrProfile v) => ConfigurationWriters.DcsQvCull(v).ReplaceLineEndings("\n");
    Require(Ini(AudioOn()).Contains("\nLogVoices=0\nCockpitSpace=1\nCockpitSpaceFamily=auto\nCockpitSpaceCanopy=1\n", StringComparison.Ordinal), "defaults written: " + Ini(AudioOn()));
    var read = IniFile.Parse(Ini(all));
    Require(read["Audio.CockpitSpace"] == "3" && read["Audio.CockpitSpaceFamily"] == "helicopter" && read["Audio.CockpitSpaceCanopy"] == "0", "every setting reaches the file");
    var wild = IniFile.Parse(Ini(AudioOn() with { CockpitSpace = 9, CockpitSpaceFamily = "zeppelin" }));
    Require(wild["Audio.CockpitSpace"] == "3" && wild["Audio.CockpitSpaceFamily"] == "auto" && IniFile.Parse(Ini(AudioOn() with { CockpitSpace = -2 }))["Audio.CockpitSpace"] == "0", "clamped; an unknown cockpit type is automatic");
    Require(!Ini(new VrProfile { EngineOptimizations = true, CockpitSpace = 3 }).Contains("CockpitSpace", StringComparison.Ordinal), "3D audio off: nothing written");
    string[] Errors(VrProfile v) => [.. ProfileValidation.Validate(v).Where(x => x.Severity == IssueSeverity.Error).Select(x => x.Code)];
    string[] Warnings(VrProfile v) => [.. ProfileValidation.Validate(v).Where(x => x.Severity == IssueSeverity.Warning).Select(x => x.Code)];
    Require(Errors(AudioOn() with { CockpitSpace = 4 }).Contains("audio-cockpit-space") && !Errors(AudioOn() with { CockpitSpaceFamily = "zeppelin" }).Contains("audio-cockpit-type")
        && Warnings(AudioOn() with { CockpitSpaceFamily = "zeppelin" }).Contains("audio-cockpit-type")
        && !Errors(AudioOn() with { CockpitSpace = 0, CockpitSpaceFamily = "warbird" }).Any(c => c.StartsWith("audio-cockpit", StringComparison.Ordinal))
        && !Errors(new VrProfile { CockpitSpace = 9, CockpitSpaceFamily = "zeppelin" }).Any(c => c.StartsWith("audio-cockpit", StringComparison.Ordinal)), "Checks");
    // The families are the design's (section 5.1), "auto" first, and the core's header names each once it is here.
    Require(Binaural.CockpitFamilies.Select(f => f.Id).SequenceEqual(["auto", "bubble", "framed", "helicopter", "warbird", "transport", "generic"]) && Binaural.CockpitFamilyTitle("bubble") == "Bubble canopy"
        && Binaural.CockpitFamilyTitle("HELICOPTER") == "Helicopter cabin" && Binaural.CockpitSpaceName(2) == "Normal" && Binaural.CockpitSpaceName(7) == "Strong" && Binaural.CockpitFamilyValue("Warbird") == "warbird", "families");
    if (File.Exists(Path.Combine(workspace, "native/binaural/include/cockpit_space.h")))
    {
        var header = File.ReadAllText(Path.Combine(workspace, "native/binaural/include/cockpit_space.h"));
        foreach (var (id, _) in Binaural.CockpitFamilies.Skip(1)) Require(header.Contains("\"" + id + "\"", StringComparison.Ordinal), "cockpit_space.h names the family " + id);
    }
    // The page's control, choices and rows (docs/COCKPIT_SPACE.md section 7).
    var app = File.ReadAllText(Path.Combine(workspace, "src/DcsVr.App/ui/app.js"));
    Require(app.Contains("field(c,'cockpitSpace','<span class=\"tag\">EXPERIMENTAL</span> Cockpit space',", StringComparison.Ordinal)
        && app.Contains("[['0','Off'],['1','Subtle · default'],['2','Normal'],['3','Strong']]", StringComparison.Ordinal)
        && app.Contains("field(more,'cockpitSpaceFamily',", StringComparison.Ordinal)
        && app.Contains("field(more,'cockpitSpaceCanopy',", StringComparison.Ordinal), "the Audio page's control (P6; the UI smoke test clicks it)");
});
Test("Cockpit space: the module's lines give the status line, the Audio page's row, Last flight and Checks (P7)", () =>
{
    const string on = "audio: on (48000 Hz stereo, HRTF default: 2562 directions, head radius 9.1 cm, near field on, at most 48 sounds)";
    static string Stats(string space) => "audio: running, 12 sounds, p99 0.31 ms per block (budget 25% of a block, about 2.50 ms at 10 ms), limit 48; fades in/out 3/1, fallbacks 0, refused 0, torn 0, pan solves 40 (median 40, mismatch 0), overruns 0; head pose on" + space;
    var s = Binaural.ParseStatus(["10:00 DcsQvCull loader started", "10:01 " + on, "10:01 audio: cockpit space: Subtle (bubble auto, aircraft F-16C_50)", "10:02 audio: cockpit space: inside 1, canopy 0.35 (mech)",
        "10:03 " + Stats("; space Subtle bubble inside 1 wet voices 11 early on room p99 0.08 ms, direct -0.1 dB")], true, true);
    Require(s is { State: "running", Sounds: 12, HeadTracking: true, CostMs: 0.31 } && s.CockpitSpace is { Level: "Subtle", Family: "bubble", FamilyFromSetting: false, Aircraft: "F-16C_50", Inside: true, WetVoices: 11, EarlyOffs: 0, EarlyOff: false }
        && s.CockpitSpace.Canopy == 0.35 && s.CockpitSpace.RoomCostMs == 0.08 && s.CockpitSpace.Summary == "In the cockpit: F-16C_50, bubble canopy.", "running with the space: " + s.CockpitSpace?.Summary);
    Require(Binaural.ParseStatus([on, "audio: cockpit space: Normal (generic auto, aircraft unknown)", "audio: cockpit space: inside 0, canopy unknown (none)"], true, true).CockpitSpace is { Level: "Normal", Aircraft: null, Summary: null, Inside: false, Canopy: null }, "unknown aircraft: no line");
    Require(Binaural.ParseStatus([on, "audio: cockpit space: Strong (helicopter setting, aircraft UH-1H)"], true, true).CockpitSpace?.Summary == "In the cockpit: UH-1H, helicopter cabin (your choice).", "the pilot's cockpit type");
    Require(Binaural.ParseStatus([on, "audio: cockpit space: Normal (bubble auto, aircraft F-86F Sabre)"], true, true).CockpitSpace?.Aircraft == "F-86F Sabre", "a type name with a space");
    Require(Binaural.ParseStatus([on, "audio: cockpit space: Off (bubble auto, aircraft F-16C_50)"], true, true).CockpitSpace is { Level: "Off", Summary: null }, "off: no line");
    // The listening test: the module names no level, and the running line's "space Test" leaves it so (blind).
    var blind = Binaural.ParseStatus([on, "audio: cockpit space: Subtle (bubble auto, aircraft F-16C_50)", "audio: cockpit space: Test (bubble auto, aircraft F-16C_50)",
        "audio: running, 12 sounds, p99 0.31 ms per block (budget 25% of a block, about 2.50 ms at 10 ms), limit 48; fades in/out 3/1, fallbacks 0, refused 0, torn 0, pan solves 40 (median 40, mismatch 0), overruns 0; space Test; head pose on"], true, true);
    Require(blind.CockpitSpace is { Level: "Test", Aircraft: "F-16C_50", RoomCostMs: null, WetVoices: null } && blind.HeadTracking == true, "listening test: the level is not named");
    var budget = Binaural.ParseStatus([on, "audio: cockpit space: Subtle (framed auto, aircraft F-14B)", "audio: cockpit space: early reflections off (CPU budget)", "audio: cockpit space: early reflections on again",
        "audio: cockpit space: early reflections off (CPU budget)"], true, true);
    Require(budget.CockpitSpace is { EarlyOffs: 2, EarlyOff: true }, "CPU steps");
    Require(Binaural.ParseStatus([on, Stats("")], true, true).CockpitSpace is null && Binaural.ParseStatus([on, Stats("")], true, true).HeadTracking == true, "a module without it: nothing, and the head pose still read");
    Require(LastFlight.ParseAudio([on, "audio: cockpit space: Subtle (bubble auto, aircraft F-16C_50)", "audio: cockpit space: early reflections off (CPU budget)"])?.CockpitSpace is { Level: "Subtle", EarlyOffs: 1 }, "Last flight");
    var json = JsonData.Serialize(s);
    Require(json.Contains("\"cockpitSpace\": {", StringComparison.Ordinal) && json.Contains("\"summary\": \"In the cockpit: F-16C_50, bubble canopy.\"", StringComparison.Ordinal), "the page gets it: " + json);
    // Checks: the close reflections left out for CPU, from the module's log of the applied profile.
    var f = E2e("cspace-checks");
    var profile = ProfileValidation.ResolveFeatures(new VrProfile { Id = "e2e-cspace-checks", Name = "Audio", QuadViews = QuadProvider.None, FoveaSource = FoveaSource.Profile, RefreshFromHeadset = false, BinauralAudio = true });
    Require(f.Service.SyncApplied(profile, E2eInventory(f)).Kind == LaunchSyncKind.Applied);
    var module = EngineOptimizations.ModuleDirectory(f.Options);
    if (!File.Exists(Path.Combine(module, "DcsQvCull.dll"))) File.WriteAllBytes(Path.Combine(module, "DcsQvCull.dll"), [0x4d, 0x5a]);
    File.WriteAllText(EngineOptimizations.ModuleLog(module), "10:00 DcsQvCull loader started\n10:01 " + on + "\n10:02 audio: cockpit space: Subtle (bubble auto, aircraft F-16C_50)\n10:03 audio: cockpit space: early reflections off (CPU budget)\n");
    Require(Readiness.Check(profile, E2eInventory(f), f.Service).Checks.Any(c => c.Id == "audio-space-early" && c.State == CheckState.Manual && c.Detail.Contains("once", StringComparison.Ordinal)), "Checks says the close reflections were left out");
});
Test("Cockpit space Live: all three settings are written at once to a module that has it; an earlier audio module makes them wait (P3)", () =>
{
    var f = E2e("cspace-live");
    var payload = Path.Combine(f.Service.DistributionRoot, "components/dcsqvcull/DcsQvCullPayload.dll");
    byte[] withSpace = [.. File.ReadAllBytes(payload), .. Encoding.Unicode.GetBytes("CockpitSpaceFamily")];
    File.WriteAllBytes(payload, withSpace); File.WriteAllText(payload + ".sha256", Hashing.FileSha256(payload));
    Require(Binaural.PayloadHasAudio(payload) && Binaural.PayloadHasCockpitSpace(payload), "the payload reads the keys");
    var monitor = ProfileValidation.ResolveFeatures(new VrProfile { Id = "e2e-cspace-live", Name = "Space live", Desktop = true, BinauralAudio = true, FoveaSource = FoveaSource.Profile, RefreshFromHeadset = false });
    var baseInventory = E2eInventory(f);
    var inventory = baseInventory with { DcsSettings = new Dictionary<string, string>(baseInventory.DcsSettings) { ["sound.main_layout"] = "\"stereo\"" } };
    Require(f.Service.SyncApplied(monitor, inventory).Kind == LaunchSyncKind.Applied);
    var journal = f.Service.Originals.ReadCurrent()!;
    Require(LiveSettings.CockpitSpaceInstalled(journal) && new[] { "cockpitSpace", "cockpitSpaceFamily", "cockpitSpaceCanopy" }.All(LiveSettings.AvailableFields(f.Service.ReadAppliedProfile()!.Profile, journal).Contains), "offered live");
    var result = WhileDcsRuns(f, () => f.Service.ApplyLive(monitor with { CockpitSpace = 2, CockpitSpaceFamily = "warbird", CockpitSpaceCanopy = false }, inventory));
    Require(result.Applied.Order().SequenceEqual(new[] { "cockpitSpace", "cockpitSpaceCanopy", "cockpitSpaceFamily" }) && result.Waiting.Count == 0, result.Message);
    var ini = IniFile.Parse(IniFile.Decode(File.ReadAllBytes(result.Written.Single())));
    Require(ini["Audio.CockpitSpace"] == "2" && ini["Audio.CockpitSpaceFamily"] == "warbird" && ini["Audio.CockpitSpaceCanopy"] == "0", "written");
    var offLive = WhileDcsRuns(f, () => f.Service.ApplyLive(monitor with { CockpitSpace = 0 }, inventory));
    Require(offLive.Applied.Contains("cockpitSpace") && offLive.Waiting.Count == 0, "Off is live too: " + offLive.Message);
    // An audio payload from before cockpit space: the other audio settings stay live, these three wait.
    var oldPayload = Path.Combine(root, "e2e-cspace-old", "DcsQvCullPayload.dll"); Directory.CreateDirectory(Path.GetDirectoryName(oldPayload)!); File.WriteAllBytes(oldPayload, PayloadFixture());
    var old = journal with { Entries = [.. journal.Entries.Select(e => Path.GetFileName(e.Path) == "DcsQvCullPayload.dll" ? e with { Path = oldPayload } : e)] };
    var oldFields = LiveSettings.AvailableFields(monitor, old);
    Require(LiveSettings.AudioInstalled(old) && !LiveSettings.CockpitSpaceInstalled(old) && oldFields.Contains("binauralMaxObjects") && !oldFields.Contains("cockpitSpace") && !oldFields.Contains("cockpitSpaceFamily"), "earlier module: " + string.Join(",", oldFields.Where(x => x.Contains("ockpit"))));
    Require(LiveSettings.IsLiveKey(LiveSettings.EngineFile, "Audio.CockpitSpace", "2", "1") && LiveSettings.IsLiveKey(LiveSettings.EngineFile, "AudioTest.Level", null, null) && !LiveSettings.IsLiveKey(LiveSettings.EngineFile, "AudioTest.Active", "1", null, audio: false), "key level");
});
Test("Cockpit space test: audio-test writes and removes exactly [AudioTest]; a Live write, Launch DCS and Back to stock DCS end it (P4, P5)", () =>
{
    // The section alone, in any ini text.
    const string sample = "[General]\nBeeps=0\n\n[Audio]\nBinaural=1\nCockpitSpace=1\n";
    var withTest = CockpitSpaceTest.WithSection(sample, new(42, 12, 2));
    Require(withTest.EndsWith("\n[AudioTest]\nActive=1\nSeed=42\nTrials=12\nLevel=2\n", StringComparison.Ordinal) && CockpitSpaceTest.Read(withTest) == new AudioTestSettings(42, 12, 2), withTest);
    var again = CockpitSpaceTest.WithSection(withTest, new(42, 12));
    Require(again.Split('\n').Count(l => l == "[AudioTest]") == 1 && !again.Contains("Level=", StringComparison.Ordinal) && CockpitSpaceTest.Read(again) == new AudioTestSettings(42, 12), "replaced, not added");
    Require(CockpitSpaceTest.WithSection(again, null) == sample && CockpitSpaceTest.WithSection(sample, null) == sample && CockpitSpaceTest.Read(sample) is null, "removed: the file as it was");
    Require(CockpitSpaceTest.WithSection(sample.Replace("\n", "\r\n", StringComparison.Ordinal), new(1, 1, 9)).Contains("\r\nLevel=3\r\n", StringComparison.Ordinal), "CRLF kept, level clamped");
    var f = E2e("cspace-test");
    var profile = ProfileValidation.ResolveFeatures(new VrProfile { Id = "e2e-cspace-test", Name = "Audio", Desktop = true, FoveaSource = FoveaSource.Profile, RefreshFromHeadset = false, BinauralAudio = true });
    var baseTree = E2eTree(f, "game", "sg");
    Throws<InvalidOperationException>(() => f.Service.SetAudioTest(new(1, 12)));
    Require(f.Service.SyncApplied(profile, E2eInventory(f)).Kind == LaunchSyncKind.Applied);
    var module = EngineOptimizations.ModuleDirectory(f.Options);
    var iniPath = Path.Combine(module, "DcsQvCull.ini");
    var before = IniFile.Parse(IniFile.Decode(File.ReadAllBytes(iniPath)));
    var output = new StringWriter(); var error = new StringWriter();
    int Cli(params string[] a) => CockpitSpaceTestCli.Run(a, () => f.Service, output, error);
    Require(Cli("start", "--seed", "7") == 0 && f.Service.ReadAudioTest() == new AudioTestSettings(7, 12), "start: " + error);
    Require(Cli("level", "2") == 0 && f.Service.ReadAudioTest() == new AudioTestSettings(7, 12, 2) && Cli("level", "5") == 1 && f.Service.ReadAudioTest()!.Level == 2, "level: " + error);
    var during = IniFile.Parse(IniFile.Decode(File.ReadAllBytes(iniPath)));
    Require(during.Where(k => !k.Key.StartsWith("AudioTest.", StringComparison.Ordinal)).OrderBy(k => k.Key).SequenceEqual(before.OrderBy(k => k.Key)) && during.Count(k => k.Key.StartsWith("AudioTest.", StringComparison.Ordinal)) == 4, "only [AudioTest] changes");
    Require(Cli("stop") == 0 && f.Service.ReadAudioTest() is null && IniFile.Parse(IniFile.Decode(File.ReadAllBytes(iniPath))).OrderBy(k => k.Key).SequenceEqual(before.OrderBy(k => k.Key)), "stop: as before");
    Require(Cli("level", "1") == 1 && error.ToString().Contains("No listening test is on", StringComparison.Ordinal), "level without a test");
    // The file stays DCS Control's: a Live write of another setting goes through and ends the test.
    Cli("start", "--seed", "8"); Cli("level", "3");
    var baseInventory = E2eInventory(f);
    var inventory = baseInventory with { DcsSettings = new Dictionary<string, string>(baseInventory.DcsSettings) { ["sound.main_layout"] = "\"stereo\"" } };
    var live = WhileDcsRuns(f, () => f.Service.ApplyLive(profile with { BinauralMaxObjects = 40 }, inventory));
    Require(live.Applied.Contains("binauralMaxObjects") && live.Waiting.Count == 0 && f.Service.ReadAudioTest() is null, "a Live write ends the test: " + live.Message);
    // Launch DCS writes the whole file again.
    Cli("start", "--seed", "9");
    Require(f.Service.SyncApplied(profile, inventory).Kind is LaunchSyncKind.Applied or LaunchSyncKind.Unchanged && f.Service.ReadAudioTest() is null, "Launch DCS ends the test");
    // Back to stock DCS: nothing of it is left.
    Cli("start", "--seed", "10"); Cli("level", "1");
    var kept = File.ReadAllBytes(iniPath);
    File.AppendAllText(iniPath, "; edited by hand\n");
    Require(Cli("level", "2") == 1 && error.ToString().Contains("changed outside DCS Control", StringComparison.Ordinal), "a file edited by hand is refused");
    File.WriteAllBytes(iniPath, kept);
    Require(f.Service.ReadAudioTest() == new AudioTestSettings(10, 12, 1), "the test is on before Back to stock DCS");
    Require(f.Service.RestoreOriginals().Complete);
    var after = E2eTree(f, "game", "sg"); Require(after.SequenceEqual(baseTree), "DCS's folders differ: " + E2eDiff(baseTree, after));
    E2eCheckClean(f, "Back to stock DCS after a listening test");
    Require(Cli("stop") == 1, "no applied profile: refused");
});
Test("Cockpit space test kit: blind orders, Part A's plan and sounds, the test mission, the watcher, the analysis and no personal data (P5, P8, P10)", () =>
{
    // Orders: blocks that hold every level once, the same for a seed, others for another seed.
    var orders = Enumerable.Range(1, 6).Select(s => CockpitSpaceTest.CockpitOrder((uint)s)).ToList();
    Require(orders.All(o => o.Length == 9 && o.Chunk(3).All(b => b.Order().SequenceEqual(new[] { 0, 1, 2 }))) && CockpitSpaceTest.CockpitOrder(1).SequenceEqual(orders[0])
        && orders.Select(o => string.Join("", o)).Distinct().Count() > 1, "cockpit order");
    Require(CockpitSpaceTest.OutsideOrder(5).Chunk(2).All(b => b.Order().SequenceEqual(new[] { 0, 1 })) && CockpitSpaceTest.OutsideOrder(5).Length == 16, "outside order");
    Require(CockpitSpaceTest.AbxXIsA(5, "a", 8).Count(x => x) == 4, "A/B/X balanced");
    // Part A: 24 stimuli with opaque ids, each played once in A1; A2 pairs Off and Subtle of one direction.
    var (trials, key) = CockpitSpaceTest.PartAPlan(77);
    var byId = key.Stimuli.ToDictionary(s => s.Id);
    Require(key.Stimuli.Count == 24 && byId.Keys.Order().SequenceEqual(Enumerable.Range(1, 24).Select(i => "s" + i.ToString("00", System.Globalization.CultureInfo.InvariantCulture)))
        && trials.A1.Select(t => t.Stimulus).Order().SequenceEqual(byId.Keys.Order()) && trials.A1.Select(t => t.Trial).SequenceEqual(Enumerable.Range(1, 24)), "A1");
    Require(trials.A2.Count == 8 && trials.A2.All(t => byId[t.A].Level == 0 && byId[t.B].Level == 1 && byId[t.A].AzimuthDeg == byId[t.B].AzimuthDeg && byId[t.A].ElevationDeg == byId[t.B].ElevationDeg
        && byId[t.A].Signal == byId[t.B].Signal && (t.X == t.A || t.X == t.B)), "A2");
    var trialsJson = JsonData.Serialize(trials);
    Require(!trialsJson.Contains("level", StringComparison.OrdinalIgnoreCase) && !trialsJson.Contains("azimuth", StringComparison.OrdinalIgnoreCase), "the runner's file names no level or direction");
    var side = new CockpitSpaceTest.Stimulus("x", "pink", 90, 0, 0.5, 1).Position; var back = new CockpitSpaceTest.Stimulus("x", "pink", 180, 0, 0.5, 1).Position; var up = new CockpitSpaceTest.Stimulus("x", "pink", 0, 45, 0.5, 1).Position;
    Require(Math.Abs(side.X) < 1e-9 && Math.Abs(side.Z - 0.5) < 1e-9 && Math.Abs(back.X + 0.5) < 1e-9 && up.Y > 0.35 && new CockpitSpaceTest.Stimulus("x", "pink", -90, 0, 0.5, 1).Front is null && new CockpitSpaceTest.Stimulus("x", "pink", 135, 0, 0.5, 1).Front == false, "x forward, y up, z right");
    var right = new CockpitSpaceTest.Stimulus("s03", "click", 90, 0, 0.5, 2);
    Require(CockpitSpaceTest.RenderArguments(right, "dry.wav", "out dir", "my set.dcshrtf").SequenceEqual(["--family", "generic", "--strength", "2", "--source", "0,0,0.5", "--yaw", "0", "--input", "dry.wav", "--out", "out dir", "--hrtf", "my set.dcshrtf"]), "the render tool's command line");
    // The dry run writes the plan and the dry signals and prints the tool's command lines.
    var folder = Path.Combine(root, "cspace-kit", "session");
    var output = new StringWriter(); var error = new StringWriter();
    Require(CockpitSpaceTestCli.Run(["stimuli", "--folder", folder, "--dry-run"], () => throw new InvalidOperationException("no service needed"), output, error) == 0, error.ToString());
    var printed = output.ToString().Split('\n', StringSplitOptions.RemoveEmptyEntries);
    Require(printed.Length == 24 && printed.All(l => l.StartsWith("binaural_room_render.exe --family generic --strength ", StringComparison.Ordinal) && l.Contains(" --input ", StringComparison.Ordinal)), output.ToString());
    var seed = CockpitSpaceTestCli.Seed(folder, create: false);
    Require(File.Exists(Path.Combine(folder, "trials.json")) && File.Exists(Path.Combine(folder, "key.json")) && JsonData.Deserialize<CockpitSpaceTest.PartAKey>(File.ReadAllText(Path.Combine(folder, "key.json"))).Seed == seed, "plan files");
    foreach (var signal in new[] { "pink", "click" })
    {
        var wav = File.ReadAllBytes(Path.Combine(folder, "dry", signal + ".wav"));
        Require(Encoding.ASCII.GetString(wav, 0, 4) == "RIFF" && BitConverter.ToInt32(wav, 24) == 48000 && BitConverter.ToInt32(wav, 40) == 48000 * 3 / 2 * 2, signal + " wav header");
        var x = CockpitSpaceTest.DrySignal(signal, seed);
        Require(x.All(float.IsFinite) && Math.Abs(x.Max(Math.Abs) - 0.5) < 1e-6, signal + " level");
    }
    Require(CockpitSpaceTestCli.Run(["stimuli", "--folder", folder], () => throw new InvalidOperationException(), output, error) == 1 && error.ToString().Contains("render tool was not found", StringComparison.Ordinal), "no tool: says so");
    // The test mission: one MISSION START trigger (DO SCRIPT FILE) and two resources added, the rest kept byte for byte.
    string T(int n) => new('\t', n);
    var mission = "mission = \n{\n" + T(1) + "[\"trig\"] = \n" + T(1) + "{\n"
        + T(2) + "[\"actions\"] = \n" + T(2) + "{\n" + T(3) + "[1] = \"a_out_text_delay(\\\"hi\\\", 10, false, 0); mission.trig.func[1]=nil;\",\n" + T(2) + "}, -- end of [\"actions\"]\n"
        + T(2) + "[\"events\"] = {},\n" + T(2) + "[\"custom\"] = {},\n"
        + T(2) + "[\"func\"] = \n" + T(2) + "{\n" + T(3) + "[1] = \"if mission.trig.conditions[1]() then mission.trig.actions[1]() end\",\n" + T(2) + "}, -- end of [\"func\"]\n"
        + T(2) + "[\"flag\"] = \n" + T(2) + "{\n" + T(3) + "[1] = true,\n" + T(2) + "}, -- end of [\"flag\"]\n"
        + T(2) + "[\"conditions\"] = \n" + T(2) + "{\n" + T(3) + "[1] = \"return(c_time_after(2) )\",\n" + T(2) + "}, -- end of [\"conditions\"]\n"
        + T(2) + "[\"customStartup\"] = {},\n" + T(2) + "[\"funcStartup\"] = {},\n" + T(1) + "}, -- end of [\"trig\"]\n"
        + T(1) + "[\"trigrules\"] = \n" + T(1) + "{\n" + T(2) + "[1] = \n" + T(2) + "{\n" + T(3) + "[\"rules\"] = \n" + T(3) + "{\n" + T(4) + "[1] = \n" + T(4) + "{\n" + T(5) + "[\"seconds\"] = 2,\n"
        + T(5) + "[\"predicate\"] = \"c_time_after\",\n" + T(4) + "}, -- end of [1]\n" + T(3) + "}, -- end of [\"rules\"]\n" + T(3) + "[\"predicate\"] = \"triggerOnce\",\n" + T(2) + "}, -- end of [1]\n"
        + T(1) + "}, -- end of [\"trigrules\"]\n" + T(1) + "[\"version\"] = 21,\n} -- end of mission\n";
    byte[] Miz(string missionText, string? map)
    {
        using var stream = new MemoryStream();
        using (var zip = new System.IO.Compression.ZipArchive(stream, System.IO.Compression.ZipArchiveMode.Create, true))
        {
            void Add(string name, byte[] bytes) { using var s = zip.CreateEntry(name).Open(); s.Write(bytes); }
            Add("mission", Encoding.UTF8.GetBytes(missionText)); Add("options", Encoding.UTF8.GetBytes("options = {}\n")); Add("l10n/DEFAULT/briefing.png", [1, 2, 3, 4]);
            if (map is not null) Add("l10n/DEFAULT/mapResource", Encoding.UTF8.GetBytes(map));
        }
        return stream.ToArray();
    }
    Dictionary<string, byte[]> Entries(byte[] miz)
    {
        using var zip = new System.IO.Compression.ZipArchive(new MemoryStream(miz));
        return zip.Entries.ToDictionary(e => e.FullName, e => { using var s = e.Open(); using var m = new MemoryStream(); s.CopyTo(m); return m.ToArray(); });
    }
    int Balance(string lua) { var code = System.Text.RegularExpressions.Regex.Replace(lua, "\"(?:\\\\.|[^\"\\\\])*\"", "\"\""); return code.Count(c => c == '{') - code.Count(c => c == '}'); }
    var source = Miz(mission, "mapResource = \n{\n\t[\"ResKey_Action_1\"] = \"hello.ogg\",\n} -- end of mapResource\n");
    var built = Entries(CockpitSpaceTest.BuildMission(source, 99));
    var text = Encoding.UTF8.GetString(built["mission"]);
    Require(Balance(text) == 0 && text.Contains("\t\t[2] = \n\t\t{\n\t\t\t[\"rules\"] = {},\n\t\t\t[\"eventlist\"] = \"\",\n\t\t\t[\"comment\"] = \"Cockpit space test\",\n\t\t\t[\"predicate\"] = \"triggerStart\",\n", StringComparison.Ordinal)
        && text.Contains("\t\t\t\t\t[\"file\"] = \"ResKey_CockpitSpaceTest\",\n\t\t\t\t\t[\"predicate\"] = \"a_do_script_file\",\n", StringComparison.Ordinal)
        && text.Contains("\t\t[\"conditions\"] = \n\t\t{\n\t\t\t[1] = \"return(c_time_after(2) )\",\n\t\t\t[2] = \"return(true)\",\n\t\t}, -- end of [\"conditions\"]\n", StringComparison.Ordinal)
        && text.Contains("\t\t\t[2] = \"a_do_script_file(getValueResourceByKey(\\\"ResKey_CockpitSpaceTest\\\"));\",\n\t\t}, -- end of [\"actions\"]\n", StringComparison.Ordinal)
        && text.Contains("\t\t[\"funcStartup\"] = \n\t\t{\n\t\t\t[2] = \"if mission.trig.conditions[2]() then mission.trig.actions[2]() end\",\n\t\t}, -- end of [\"funcStartup\"]\n", StringComparison.Ordinal)
        && text.Contains("\t\t\t[1] = true,\n\t\t}, -- end of [\"flag\"]", StringComparison.Ordinal), "the trigger, as DCS writes it:\n" + text);
    Require(text.Length > mission.Length && Encoding.UTF8.GetString(built["l10n/DEFAULT/mapResource"]).Contains("\t[\"ResKey_Action_1\"] = \"hello.ogg\",\n\t[\"ResKey_CockpitSpaceTest\"] = \"cockpit_space_test.lua\",\n\t[\"ResKey_CockpitSpaceTick\"] = \"cockpit_space_tick.wav\",\n} -- end of mapResource", StringComparison.Ordinal)
        && built["options"].SequenceEqual(Encoding.UTF8.GetBytes("options = {}\n")) && built["l10n/DEFAULT/briefing.png"].SequenceEqual(new byte[] { 1, 2, 3, 4 })
        && Encoding.ASCII.GetString(built["l10n/DEFAULT/cockpit_space_tick.wav"], 0, 4) == "RIFF", "resources added, the rest kept");
    var script = Encoding.UTF8.GetString(built["l10n/DEFAULT/cockpit_space_test.lua"]);
    Require(script == CockpitSpaceTest.MissionScript(99) && !script.Contains("__", StringComparison.Ordinal) && script.Contains("local SEED = 100\n", StringComparison.Ordinal) && script.Contains("missionCommands.addSubMenu(\"Cockpit space test\")", StringComparison.Ordinal)
        && script.Contains("trigger.action.explosion(", StringComparison.Ordinal) && script.Contains("env.info(\"CSPACE \" .. text)", StringComparison.Ordinal) && script.Contains("\"l10n/DEFAULT/cockpit_space_tick.wav\"", StringComparison.Ordinal)
        && !script.Contains("Subtle", StringComparison.Ordinal) && !script.Contains("Normal", StringComparison.Ordinal) && !script.Contains("Strong", StringComparison.Ordinal) && Balance(script) == 0, "the script names no level");
    Throws<InvalidDataException>(() => CockpitSpaceTest.BuildMission(CockpitSpaceTest.BuildMission(source, 1), 2));
    Throws<InvalidDataException>(() => CockpitSpaceTest.BuildMission(Miz("not a mission", null), 2));
    // A mission without triggers and without resources: the tables are made.
    var bare = "mission = \n{\n" + T(1) + "[\"trig\"] = \n" + T(1) + "{\n" + T(2) + "[\"actions\"] = {},\n" + T(2) + "[\"events\"] = {},\n" + T(2) + "[\"func\"] = {},\n" + T(2) + "[\"flag\"] = {},\n"
        + T(2) + "[\"conditions\"] = {},\n" + T(2) + "[\"funcStartup\"] = {},\n" + T(1) + "}, -- end of [\"trig\"]\n" + T(1) + "[\"trigrules\"] = {},\n} -- end of mission\n";
    var bareBuilt = Entries(CockpitSpaceTest.BuildMission(Miz(bare, null), 3));
    var bareText = Encoding.UTF8.GetString(bareBuilt["mission"]);
    Require(Balance(bareText) == 0 && bareText.Contains("\t[\"trigrules\"] = \n\t{\n\t\t[1] = \n", StringComparison.Ordinal) && bareText.Contains("\t\t[\"funcStartup\"] = \n\t\t{\n\t\t\t[1] = \"if mission.trig.conditions[1]() then mission.trig.actions[1]() end\",\n", StringComparison.Ordinal)
        && Encoding.UTF8.GetString(bareBuilt["l10n/DEFAULT/mapResource"]).Contains("[\"ResKey_CockpitSpaceTest\"] = \"cockpit_space_test.lua\"", StringComparison.Ordinal), "bare mission:\n" + bareText);
    // A mission DCS ships (read only; DCSVR_TEST_DCS_DIR names the DCS install, else the one this PC has): built the same
    // way, with exactly one more MISSION START. Without DCS or its F-16C missions: SKIP, never a silent pass.
    var dcsDir = Environment.GetEnvironmentVariable("DCSVR_TEST_DCS_DIR") is { Length: > 0 } named ? named
        : new WindowsInventory().Capture().DcsExecutable is { } dcsExe ? Path.GetDirectoryName(Path.GetDirectoryName(dcsExe)) : null;
    var quickStart = dcsDir is not null ? Path.Combine(dcsDir, "Mods", "aircraft", "F-16C", "Missions", "QuickStart") : null;
    var shipped = quickStart is not null && Directory.Exists(quickStart) ? Directory.GetFiles(quickStart, "*Cold and Dark.miz").FirstOrDefault() : null;
    if (shipped is null) Skip(dcsDir is null ? "the shipped-mission check: no DCS install (set DCSVR_TEST_DCS_DIR)" : "the shipped-mission check: no F-16C Cold and Dark quick start in " + dcsDir);
    if (shipped is not null)
    {
        var original = Entries(File.ReadAllBytes(shipped));
        var real = Entries(CockpitSpaceTest.BuildMission(File.ReadAllBytes(shipped), 5));
        var before = Encoding.UTF8.GetString(original["mission"]); var after = Encoding.UTF8.GetString(real["mission"]);
        int Count(string s, string what) => System.Text.RegularExpressions.Regex.Matches(s, System.Text.RegularExpressions.Regex.Escape(what)).Count;
        Require(Count(after, "\"triggerStart\"") == Count(before, "\"triggerStart\"") + 1 && Count(after, "a_do_script_file(getValueResourceByKey(\\\"ResKey_CockpitSpaceTest\\\"))") == 1 && Balance(after) == Balance(before)
            && original.Keys.All(real.ContainsKey) && original.Where(e => e.Key is not ("mission" or "l10n/DEFAULT/mapResource")).All(e => real[e.Key].AsSpan().SequenceEqual(e.Value)), "a shipped mission");
    }
    // The mission's dcs.log lines.
    Require(CockpitSpaceTest.ParseLine("2026-11-25 10:00:01.123 INFO    SCRIPTING (Main): CSPACE rate 3 4") == new CockpitSpaceTest.MissionEvent("rate", 3, 4)
        && CockpitSpaceTest.ParseLine("x CSPACE outside 2 az 135") == new CockpitSpaceTest.MissionEvent("outside", 2, 135) && CockpitSpaceTest.ParseLine("x CSPACE abx 1 X") == new CockpitSpaceTest.MissionEvent("abx", 1, null, "X")
        && CockpitSpaceTest.ParseLine("x CSPACE rate 3 7") is null && CockpitSpaceTest.ParseLine("INFO EDCORE: nothing") is null && CockpitSpaceTest.ParseLine("x CSPACE start 9 16 3") == new CockpitSpaceTest.MissionEvent("start", 0), "log lines");
    // The watcher: from the log's end, a new log (DCS started again) from its start; each trial's level set, none printed.
    var log = Path.Combine(root, "cspace-kit", "dcs.log"); File.WriteAllText(log, new string('x', 400) + "\nCSPACE trial 1\n");
    var copy = Path.Combine(root, "cspace-kit", "part-b.log"); var levels = new List<int?>(); var watchOut = new StringWriter();
    using (var cancel = new CancellationTokenSource(TimeSpan.FromSeconds(20)))
    {
        var watch = Task.Run(() => CockpitSpaceTestCli.Watch(log, 11, l => { lock (levels) levels.Add(l); }, copy, watchOut, cancel.Token, TimeSpan.FromMilliseconds(20)));
        Thread.Sleep(150);
        File.WriteAllText(log, "new\n");
        Thread.Sleep(100);
        foreach (var line in new[] { "a CSPACE start 9 16 3", "b CSPACE trial 1", "c CSPACE rate 1 3", "d CSPACE outside 1 az 90", "e CSPACE abxtrial 1", "f CSPACE abx 1 A", "g CSPACE abx 1 X", "h CSPACE end" })
        { File.AppendAllText(log, line + "\n"); Thread.Sleep(30); }
        Require(watch.Wait(TimeSpan.FromSeconds(10)), "the watcher ends at the mission's end line");
    }
    var expected = new int?[] { CockpitSpaceTest.CockpitOrder(11)[0], CockpitSpaceTest.OutsideOrder(11)[0], 0, CockpitSpaceTest.AbxXIsA(11, "b", 3)[0] ? 0 : 1 };
    Require(levels.SequenceEqual(expected) && File.ReadAllLines(copy).Length == 8 && !File.ReadAllText(copy).Contains("xxx", StringComparison.Ordinal), "levels " + string.Join(",", levels) + "; copy " + File.ReadAllText(copy));
    Require(!watchOut.ToString().Contains("Off", StringComparison.Ordinal) && !watchOut.ToString().Contains("Subtle", StringComparison.Ordinal) && !watchOut.ToString().Contains("Normal", StringComparison.Ordinal)
        && watchOut.ToString().Contains("Cockpit trial 1: set.", StringComparison.Ordinal), "blind: " + watchOut);
    // The statistics.
    Require(Math.Abs(CockpitSpaceTest.BinomialP(7, 8) - 9 / 256.0) < 1e-12 && Math.Abs(CockpitSpaceTest.BinomialP(8, 8) - 1 / 256.0) < 1e-12 && CockpitSpaceTest.BinomialP(0, 8) == 1, "binomial");
    Require(Math.Abs(CockpitSpaceTest.WilcoxonSignedRankP([0, 0, 0, 0, 0, 0, 0, 0], [1, 2, 3, 4, 5, 6, 7, 8]) - 2 / 256.0) < 1e-12
        && Math.Abs(CockpitSpaceTest.WilcoxonSignedRankP([0, 0, 0, 0], [1, -2, 3, 4]) - 0.375) < 1e-12 && CockpitSpaceTest.WilcoxonSignedRankP([1, 2], [1, 2]) == 1, "Wilcoxon");
    // The analysis on a fixture session: Part A rates each level one step higher, one reversal at Off, 7 of 8 A/B/X;
    // Part B likewise, one outside reversal at Off, 3 of 3 A/B/X.
    var answers = new List<string> { "part,trial,stimulus,answer1,answer2" };
    var reversalAt = key.Stimuli.First(s => s.Level == 0 && s.Front == false).Id;
    foreach (var t in trials.A1)
    {
        var s = byId[t.Stimulus];
        var fb = (s.Front == true) == (t.Stimulus != reversalAt) ? "front" : "back";
        answers.Add($"a1,{t.Trial},{t.Stimulus},{s.Level + 1},{fb}");
    }
    foreach (var t in trials.A2) answers.Add($"a2,{t.Trial},,{((t.X == t.A) == (t.Trial != 1) ? "A" : "B")},");
    var partB = new List<string> { "x CSPACE start 9 16 3" };
    for (var n = 1; n <= 9; n++) partB.Add($"x CSPACE rate {n} {CockpitSpaceTest.CockpitOrder(77)[n - 1] + 2}");
    var outsideFirstOff = Array.IndexOf(CockpitSpaceTest.OutsideOrder(77), 0) + 1;
    for (var n = 1; n <= 16; n++) { partB.Add($"x CSPACE outside {n} az 45"); partB.Add($"x CSPACE heard {n} {(n == outsideFirstOff ? 135 : 45)}"); }
    var xb = CockpitSpaceTest.AbxXIsA(77, "b", 3);
    for (var n = 1; n <= 3; n++) partB.Add($"x CSPACE abxanswer {n} {(xb[n - 1] ? "A" : "B")}");
    var analysis = CockpitSpaceTest.Analyze(77, CockpitSpaceTest.ReadAnswers(answers), partB);
    Require(analysis.Levels.Select(l => l.Median).SequenceEqual(new double?[] { 1, 2, 3 }) && analysis.Levels.All(l => l.Count == 11), "medians: " + string.Join(",", analysis.Levels.Select(l => l.Median)));
    Require(analysis.Levels[0].Reversals == 1 / 8.0 && analysis.Levels[1].Reversals == 0 && analysis.Outside[0].Reversals == 1 / 8.0 && analysis.Outside[1].Reversals == 0 && analysis.Outside[0].Median == 0, "reversals");
    Require(analysis.Comparisons[0] is { Pairs: 11, MedianDifference: 1 } && Math.Abs(analysis.Comparisons[0].P - 2 / 2048.0) < 1e-12 && analysis.Comparisons[1].Pairs == 11, "Wilcoxon over A1 and B: " + analysis.Comparisons[0].P);
    Require(analysis.Abx.Single(a => a.Part == "A2") is { Correct: 7, Trials: 8 } a2 && Math.Abs(a2.P - 9 / 256.0) < 1e-12 && analysis.Abx.Single(a => a.Part == "B") is { Correct: 3, Trials: 3 }, "A/B/X");
    Require(analysis.Verdict.StartsWith("Subtle beats Off, and Normal beats Subtle", StringComparison.Ordinal), analysis.Verdict);
    var report = CockpitSpaceTest.Report(analysis);
    Require(report.Contains("| Subtle | 11 | 2 | 27 % | 0 % |", StringComparison.Ordinal) && report.Contains("| A2 | 7 of 8 | 0.035 |", StringComparison.Ordinal), report);
    // Subtle with more reversals than Off is not accepted, whatever its ratings.
    var worse = answers.Select(l => l.StartsWith("a1,", StringComparison.Ordinal) && byId[l.Split(',')[2]].Level == 1 ? string.Join(",", l.Split(',')[..4]) + "," + (byId[l.Split(',')[2]].Front == true ? "back" : "front") : l).ToList();
    Require(CockpitSpaceTest.Analyze(77, CockpitSpaceTest.ReadAnswers(worse), null).Verdict.StartsWith("Subtle has more front/back reversals", StringComparison.Ordinal), "reversals veto");
    Require(CockpitSpaceTest.Analyze(77, null, null).Verdict == "Not enough answers for a verdict.", "empty");
    // analyze through the command line writes the report next to the answers.
    File.WriteAllLines(Path.Combine(folder, "answers.csv"), answers); File.WriteAllLines(Path.Combine(folder, "part-b.log"), partB); File.WriteAllText(Path.Combine(folder, "seed.txt"), "77\n");
    Require(CockpitSpaceTestCli.Run(["analyze", "--folder", folder], () => throw new InvalidOperationException(), new StringWriter(), error) == 0 && File.ReadAllText(Path.Combine(folder, "summary.md")).StartsWith("# Cockpit space listening test", StringComparison.Ordinal)
        && File.Exists(Path.Combine(folder, "summary.json")), "analyze: " + error);
    // No personal data in what the kit makes or ships: no user folder, no user name (P10).
    var made = string.Join("\n", Directory.GetFiles(folder, "*.json").Select(File.ReadAllText)) + script + report;
    var kit = Directory.Exists(Path.Combine(workspace, "tools/listening-test")) ? string.Join("\n", Directory.GetFiles(Path.Combine(workspace, "tools/listening-test")).Select(File.ReadAllText)) : "";
    foreach (var text2 in new[] { made, kit })
        Require(!text2.Contains(@"\Users\", StringComparison.OrdinalIgnoreCase) && !text2.Contains("/Users/", StringComparison.OrdinalIgnoreCase) && (Environment.UserName.Length < 4 || !text2.Contains(Environment.UserName, StringComparison.OrdinalIgnoreCase)), "no personal data");
    Require(kit.Length > 0 || !Directory.Exists(Path.Combine(workspace, "tools")), "the kit is in tools/listening-test");
});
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
    Require(missing.Message.Contains("not found"), missing.Message);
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
    Require(Readiness.Check(profile, E2eInventory(f), f.Service).Checks.Any(c => c.Id == "audio-head-pose" && c.State == CheckState.Manual), "Checks says Follow the head needs the layer");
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
Test("E2E: CPU Boost and Free VRAM records left by an ended helper survive a moment when the file cannot be read", () =>
{
    // Another program (an antivirus) holds the record open for reading but allows deletion: the record must not be lost.
    var state = PathPolicy.UnderRoot(root, "e2e/boost-left/state"); Directory.CreateDirectory(Path.Combine(state, "boost"));
    using var self = Process.GetCurrentProcess();
    var affinity = (ulong)(long)self.ProcessorAffinity; var priority = self.PriorityClass.ToString();
    // This process, recorded with the values it has now: restoring it changes nothing.
    AtomicFile.WriteText(BoostRuntime.LedgerPath(state), JsonData.Serialize(new[] { new BoostChange(self.Id, self.ProcessName, self.StartTime.Ticks, affinity, priority, affinity, priority) }));
    using (new FileStream(BoostRuntime.LedgerPath(state), FileMode.Open, FileAccess.Read, FileShare.Delete)) BoostRuntime.RestoreLedgerFile(BoostRuntime.LedgerPath(state));
    Require(File.Exists(BoostRuntime.LedgerPath(state)), "The ledger is kept for the next start");
    Require(BoostRuntime.RestoreLedgerFile(BoostRuntime.LedgerPath(state)) == 1 && !File.Exists(BoostRuntime.LedgerPath(state)), "and restored then");
    var app = Make("e2e/boost-left/Fixture Reopen App.exe", "");
    AtomicFile.WriteText(BoostRuntime.ClosedPath(state), JsonData.Serialize(new[] { new ClosedProcess(500, 1, "Fixture Reopen App", app, "\"" + app + "\"", true) }));
    var started = new List<ReopenTarget>();
    using (new FileStream(BoostRuntime.ClosedPath(state), FileMode.Open, FileAccess.Read, FileShare.Delete)) BoostRuntime.ReopenClosedFile(BoostRuntime.ClosedPath(state), t => { started.Add(t); return null; });
    Require(started.Count == 0 && File.Exists(BoostRuntime.ClosedPath(state)), "The closed programs are kept for the next start");
    Require(BoostRuntime.ReopenClosedFile(BoostRuntime.ClosedPath(state), t => { started.Add(t); return null; }) is { Count: 1 } && started.Count == 1 && !File.Exists(BoostRuntime.ClosedPath(state)));
    // A damaged record cannot be used: it goes, nothing is touched.
    File.WriteAllText(BoostRuntime.LedgerPath(state), "{ damaged");
    Require(BoostRuntime.RestoreLedgerFile(BoostRuntime.LedgerPath(state)) == 0 && !File.Exists(BoostRuntime.LedgerPath(state)));
});

Test("E2E: a DCS install removed from its folder drops its entries at Back to stock DCS; a root missing down to the drive is kept and reported", () =>
{
    // (a) The install's bin folder deleted while its parent still exists (DCS uninstalled or moved).
    var game = Path.GetFullPath(Path.Combine(root, "e2e/root-gone/game")); var bin = Path.Combine(game, "bin"); Directory.CreateDirectory(bin);
    var config = Path.GetFullPath(Path.Combine(root, "e2e/root-gone/sg/Config")); var kept = Make("e2e/root-gone/sg/Config/settings.cfg", "original");
    var store = new OriginalsStore(Path.Combine(root, "e2e/root-gone/state"));
    store.Apply(Plan("p", Write(Path.Combine(bin, "dxgi.dll"), "loader", bin), Write(Path.Combine(bin, "Sub/host.dll"), "host", bin), Write(kept, "changed", config)));
    Directory.Delete(bin, true);
    Require(store.RestoreOriginals().Complete && store.Status() is { Count: 0, State: "clean" } && !Directory.Exists(bin) && File.ReadAllText(kept) == "original", "Dropped, nothing rebuilt; the rest restored");
    // (b) A root whose whole path is missing down to the drive (a volume mounted elsewhere, a removed top folder): kept and
    // reported, never dropped. Recorded by hand in the baseline: nothing is ever written outside the fixture.
    var drive = Path.GetPathRoot(Path.GetFullPath(root))!; var top = Path.Combine(drive, "NoSuchTop-" + Guid.NewGuid().ToString("N")); var missingBin = Path.Combine(top, "bin");
    Require(!Directory.Exists(top));
    var other = new OriginalsStore(Path.Combine(root, "e2e/root-missing/state")); var local = Make("e2e/root-missing/bin/a.cfg", "A");
    other.Apply(Plan("p", Write(local, "a1", Path.GetDirectoryName(local))));
    var baselinePath = Path.Combine(other.Directory, "baseline.json");
    var baseline = System.Text.Json.Nodes.JsonNode.Parse(File.ReadAllText(baselinePath))!.AsObject();
    var files = baseline["files"]!.AsArray();
    files.Add(System.Text.Json.Nodes.JsonNode.Parse(JsonData.Serialize(new OriginalFile { Path = Path.Combine(missingBin, "dxgi.dll"), Root = missingBin })));
    AtomicFile.WriteText(baselinePath, baseline.ToJsonString(JsonData.Options));
    var result = other.RestoreOriginals();
    Require(!Directory.Exists(top), "Nothing created at the drive's root");
    Require(!result.Complete && result.Conflicts.Single().StartsWith(Path.Combine(missingBin, "dxgi.dll")) && other.Status() is { Count: 1, State: "restoring" } && File.ReadAllText(local) == "A", "Kept and reported: " + string.Join("; ", result.Conflicts));
});
// ---- Live mode: settings the engine module and the pupil shift layer re-read in flight, written while DCS runs ----------
VrProfile LiveDraft() => ProfileValidation.ResolveFeatures(new VrProfile
{
    // Developer options: these tests switch Diagnostic hooks and Turbo, which load at their safe values without it.
    DeveloperOptions = true, Id = "e2e-live", Name = "Live", QuadViews = QuadProvider.QuadViewsFoveated, Gaze = GazeMode.EyeTracked, EngineOptimizations = true, DepthBoost = true,
    ColorMode = ColorMode.Fix, FoveaSource = FoveaSource.Profile, RefreshFromHeadset = false, FpsLimit = FpsLimitMode.Custom, RenderedFpsCap = 45
});
// Runs with a DCS "running" from the fixture's install: Live mode never needs DCS closed.
T WhileDcsRuns<T>(E2eFixture f, Func<T> step)
{
    var previous = DcsProcess.Provider; DcsProcess.Provider = () => [new(4242, f.Exe)];
    try { return step(); } finally { DcsProcess.Provider = previous; }
}
JournalEntry LiveEntry(E2eFixture f, string name) => f.Service.Originals.ReadCurrent()!.Entries.Single(e => Path.GetFileName(e.Path).Equals(name, StringComparison.OrdinalIgnoreCase));
Test("Live: the live table names real profile settings, each a field of the interface", () =>
{
    var json = JsonData.ProfileNode(new VrProfile());
    var app = File.ReadAllText(Path.Combine(workspace, "src/DcsVr.App/ui/app.js"));
    foreach (var field in LiveSettings.Fields)
    {
        Require(json.ContainsKey(field.Name), "not a profile setting: " + field.Name);
        Require(System.Text.RegularExpressions.Regex.IsMatch(app, @"field\([^,()]+,'" + field.Name + "'"), "no interface field: " + field.Name);
        Require(field.In.Length > 0 && field.In.All(LiveSettings.Files.Contains), field.Name);
    }
    Require(LiveSettings.Fields.Select(f => f.Name).Distinct().Count() == LiveSettings.Fields.Count, "listed twice");
    // Read only at start, or carried by Quad Views, OFXR, Cheeky or options.lua: never live.
    foreach (var name in new[] { "engineOptimizations", "engineDevMode", "foveaWidth", "frameGenFactor", "frameGen", "farDepth", "frameGenHudSymbology", "fpsLimit", "eyeDistance",
        "quadRoundFocus", "quadTurbo", "quadFocusScale", "peripheralScale", "neuralFocusArea", "neuralWorkingScale", "neuralBeforeUpscaling", "quadNeuralEdgeFade", "flowPreset",
        "smoothCursor", "diagnosticOverlayKey", "gaze", "headsetPanel" })
        Require(LiveSettings.Find(name) is null, "must wait for the next launch: " + name);
    // R142: CostWeights and StreamDedupe turn on live. R144 (a current install): AllocSlabs too; before, off only.
    Require(LiveSettings.IsLiveKey(LiveSettings.EngineFile, "Scene.CostWeights", "1", "0") && LiveSettings.IsLiveKey(LiveSettings.EngineFile, "Texture.StreamDedupe", "1", "0")
        && LiveSettings.IsLiveKey(LiveSettings.EngineFile, "Model.AllocSlabs", "0", "1") && LiveSettings.IsLiveKey(LiveSettings.EngineFile, "Model.AllocSlabs", "1", "1")
        && LiveSettings.IsLiveKey(LiveSettings.EngineFile, "Model.AllocSlabs", "1", "0") && LiveSettings.IsLiveKey(LiveSettings.EngineFile, "Model.AllocSlabs", "1", null)
        && LiveSettings.IsLiveKey(LiveSettings.EngineFile, "Model.AllocSlabs", "0", "1", current: false) && !LiveSettings.IsLiveKey(LiveSettings.EngineFile, "Model.AllocSlabs", "1", "0", current: false));
    // R144: Diagnostics one way: on live, off waits for the next start; never on an older install.
    Require(LiveSettings.IsLiveKey(LiveSettings.EngineFile, "General.Diagnostics", "1", "0") && !LiveSettings.IsLiveKey(LiveSettings.EngineFile, "General.Diagnostics", "0", "1")
        && !LiveSettings.IsLiveKey(LiveSettings.EngineFile, "General.Diagnostics", "1", "0", current: false));
    Require(LiveSettings.IsLiveKey(LiveSettings.EngineFile, "ColorFix.Saturation", "1.2", null) && LiveSettings.IsLiveKey(LiveSettings.EngineFile, "VrFx.GazeDof", "1", null)
        && !LiveSettings.IsLiveKey(LiveSettings.EngineFile, "General.PerceptionOnly", "0", "1")
        && !LiveSettings.IsLiveKey(LiveSettings.EngineFile, "Perception.FarDepthExport", "1", "0") && LiveSettings.IsLiveKey(LiveSettings.EngineFile, "DLSS.PeripheryPreset", "K", "E") && LiveSettings.IsLiveKey(LiveSettings.EngineFile, "DLSS.FocusPreset", "K", "M")
        && !LiveSettings.IsLiveKey(LiveSettings.EngineFile, "DLSS.IgnoreDriverPreset", null, "1"));
    Require(LiveSettings.IsLiveKey(LiveSettings.PupilFile, "DepthBoost.NearM", "1.2", null) && !LiveSettings.IsLiveKey(LiveSettings.PupilFile, "PupilShift.OpenXrEyeGaze", "0", null)
        && !LiveSettings.IsLiveKey(LiveSettings.PupilFile, "DlssPreset.IgnoreDriverPreset", "1", null) && !LiveSettings.IsLiveKey("ofxr_bridge.ini", "overlay.position", "off", null, current07: false)
        && LiveSettings.IsLiveKey("ofxr_bridge.ini", "overlay.position", "off", null));
    // The applied profile's live settings: engine parts only with Engine Optimizations, and only the installed components.
    var journal = new TransactionJournal { Id = "j", ProfileId = "p", Entries = [new() { Path = Path.Combine(root, "x", "DcsQvCull.ini"), InstalledSha256 = "0" }] };
    var visualOnly = LiveSettings.AvailableFields(new VrProfile { ColorMode = ColorMode.Fix }, journal);
    Require(visualOnly.Contains("colorFixSaturation") && !visualOnly.Contains("engineBeeps") && !visualOnly.Contains("depthBoostNearM") && !visualOnly.Contains("gazeDof"));
    Require(LiveSettings.AvailableFields(new VrProfile { EngineOptimizations = true }, journal).Contains("engineBeeps") && LiveSettings.AvailableFields(null, null).Count == 0);
});
Test("Live: a live change is written at once while DCS runs, only to its files, and Launch DCS applies the rest later", () =>
{
    var f = E2e("live-write"); var draft = LiveDraft();
    Require(f.Service.SyncApplied(draft, E2eInventory(f)).Kind == LaunchSyncKind.Applied);
    var before = E2eTree(f, "game", "sg", "state/managed");
    var engine = LiveEntry(f, LiveSettings.EngineFile).Path; var pupil = LiveEntry(f, LiveSettings.PupilFile).Path;
    var edited = draft with { ColorFixSaturation = 1.2, DepthBoostNearM = 1.2, EngineShadowCache = !draft.EngineShadowCache };
    // Launch, Apply and Back to stock DCS are refused while DCS runs; Live mode is not.
    WhileDcsRuns(f, () => { Throws<InvalidOperationException>(() => f.Service.SyncApplied(edited, E2eInventory(f))); return 0; });
    var result = WhileDcsRuns(f, () => f.Service.ApplyLive(edited, E2eInventory(f)));
    Require(result.Written.Order().SequenceEqual(new[] { engine, pupil }.Order(), StringComparer.OrdinalIgnoreCase), "written: " + string.Join(", ", result.Written));
    Require(result.Applied.Order().SequenceEqual(new[] { "colorFixSaturation", "depthBoostNearM", "engineShadowCache" }.Order()) && result.Waiting.Count == 0, result.Message);
    var after = E2eTree(f, "game", "sg", "state/managed");
    var changed = before.Keys.Union(after.Keys).Where(k => before.GetValueOrDefault(k) != after.GetValueOrDefault(k)).Select(k => Path.GetFileName(k)).Order().ToArray();
    Require(changed.SequenceEqual(new[] { LiveSettings.EngineFile, LiveSettings.PupilFile }.Order()), "Only the two live files change: " + E2eDiff(before, after));
    var engineBytes = File.ReadAllBytes(engine);
    Require(engineBytes is [0xFF, 0xFE, ..] && IniFile.Parse(IniFile.Decode(engineBytes))["ColorFix.Saturation"] == "1.2" && IniFile.Parse(File.ReadAllText(pupil))["DepthBoost.NearM"] == "1.2", "New values, the UTF-16 BOM kept");
    Require(LiveEntry(f, LiveSettings.EngineFile).InstalledSha256 == Hashing.FileSha256(engine) && LiveEntry(f, LiveSettings.PupilFile).InstalledSha256 == Hashing.FileSha256(pupil)
        && LiveEntry(f, LiveSettings.PupilFile).IniValues!["DepthBoost.NearM"] == "1.2", "The record holds the new bytes and values");
    Require(ControlService.SameDraft(f.Service.ReadAppliedProfile()!.Profile, draft), "profile.json stays the launched profile");
    f.Service.PrepareLaunchApplied(); // the launch contract still holds
    // The same draft again: already in effect, nothing written.
    var again = WhileDcsRuns(f, () => f.Service.ApplyLive(edited, E2eInventory(f)));
    Require(again.Written.Count == 0 && again.Applied.Count == 3 && again.Waiting.Count == 0, again.Message);
    // DCS closed: Launch DCS applies the draft (profile.json, and anything that waited); a second launch writes nothing.
    var sync = f.Service.SyncApplied(edited, E2eInventory(f));
    Require(sync.Kind == LaunchSyncKind.Applied && ControlService.SameDraft(f.Service.ReadAppliedProfile()!.Profile, edited), sync.Message);
    Require(f.Service.SyncApplied(edited, E2eInventory(f)).Kind == LaunchSyncKind.Unchanged, "Up to date afterwards");
});
Test("Live: another Periphery or Focus DLSS preset is written live; turning the preset on or off waits", () =>
{
    var f = E2e("live-dlss"); var draft = LiveDraft() with { PeripheryDlssPreset = PeripheryDlssPreset.E }; var inventory = E2eInventory(f);
    Require(draft.UsesPeripheryDlssPreset && f.Service.SyncApplied(draft, inventory).Kind == LaunchSyncKind.Applied);
    var journal = f.Service.Originals.ReadCurrent()!;
    var engine = LiveEntry(f, LiveSettings.EngineFile).Path; var pupil = LiveEntry(f, LiveSettings.PupilFile);
    Require(LiveSettings.AvailableFields(f.Service.ReadAppliedProfile()!.Profile, journal).Contains("peripheryDlssPreset"), "offered live");
    // Another letter, and a focus preset: only DcsQvCull.ini changes (the module takes them at its next tick).
    var letter = WhileDcsRuns(f, () => f.Service.ApplyLive(draft with { PeripheryDlssPreset = PeripheryDlssPreset.F, FocusDlssPreset = 11 }, inventory));
    Require(letter.Applied.Order().SequenceEqual(new[] { "focusDlssPreset", "peripheryDlssPreset" }) && letter.Waiting.Count == 0 && letter.Written.Single() == engine, letter.Message);
    var ini = IniFile.Parse(IniFile.Decode(File.ReadAllBytes(engine)));
    Require(ini["DLSS.PeripheryPreset"] == "F" && ini["DLSS.FocusPreset"] == "K" && Hashing.FileSha256(pupil.Path) == pupil.InstalledSha256, "new letters; PupilShift.ini untouched");
    // Off: the pupil shift layer's [DlssPreset] (instance creation) and the engine's IgnoreDriverPreset change too: waits.
    var off = WhileDcsRuns(f, () => f.Service.ApplyLive(draft with { PeripheryDlssPreset = PeripheryDlssPreset.Off }, inventory));
    Require(off.Written.Count == 0 && off.Waiting.Contains("peripheryDlssPreset") && !off.Applied.Contains("peripheryDlssPreset"), off.Message);
});
Test("Live: a setting read at launch writes nothing and waits; a live one in the same edit still applies", () =>
{
    var f = E2e("live-wait"); var draft = LiveDraft() with { EngineDiagnosticHooks = true }; var inventory = E2eInventory(f);
    f.Service.SyncApplied(draft, inventory);
    var before = E2eTree(f, "game", "sg", "state/managed"); var journal = f.Service.Originals.ReadCurrent()!;
    // Diagnostic hooks stay installed until DCS restarts: turning them off waits, and the engine file waits whole, with
    // the live edit in it.
    var start = WhileDcsRuns(f, () => f.Service.ApplyLive(draft with { EngineDiagnosticHooks = false, ColorFixSaturation = 1.3 }, inventory));
    Require(start.Written.Count == 0 && start.Applied.Count == 0 && start.Waiting.Order().SequenceEqual(new[] { "colorFixSaturation", "engineDiagnosticHooks" }), start.Message);
    Require(E2eDiff(before, E2eTree(f, "game", "sg", "state/managed")) == "" && f.Service.Originals.ReadCurrent()!.Entries.Select(e => e.InstalledSha256).SequenceEqual(journal.Entries.Select(e => e.InstalledSha256)), "Nothing written");
    // Quad Views' turbo is read at start: settings.cfg waits whole (its live sharpening with it); the engine's change applies.
    var quad = WhileDcsRuns(f, () => f.Service.ApplyLive(draft with { QuadTurbo = !draft.QuadTurbo, QuadSharpening = 0.6, ColorFixSaturation = 1.3 }, inventory));
    Require(quad.Applied.SequenceEqual(["colorFixSaturation"]) && quad.Waiting.Order().SequenceEqual(new[] { "quadSharpening", "quadTurbo" }) && quad.Written.Single().EndsWith(LiveSettings.EngineFile), quad.Message);
    var settings = journal.Entries.Single(e => Path.GetFileName(e.Path) == "settings.cfg");
    Require(Hashing.FileSha256(settings.Path) == settings.InstalledSha256, "settings.cfg untouched");
    // A live setting whose change also reaches a file read at launch waits: the eye distance set here also turns DCS's
    // custom IPD off in options.lua. The eye distance source itself is never live.
    var source = WhileDcsRuns(f, () => f.Service.ApplyLive(draft with { EyeDistance = EyeDistanceSource.Manual, EyeDistanceMm = 66 }, inventory));
    Require(source.Waiting.Contains("eyeDistance") && !source.Applied.Contains("eyeDistance"), source.Message);
    // A live file changed outside DCS Control is not written over: Launch DCS writes it again.
    var engine = LiveEntry(f, LiveSettings.EngineFile).Path; File.AppendAllText(engine, "\n; edited\n", Encoding.Unicode);
    var edited = WhileDcsRuns(f, () => f.Service.ApplyLive(draft with { ColorFixSaturation = 1.4 }, inventory));
    Require(!edited.Written.Any(w => w.EndsWith(LiveSettings.EngineFile)) && edited.Waiting.Contains("colorFixSaturation") && File.ReadAllText(engine).EndsWith("; edited\n"), edited.Message);
    // The record refuses a stale caller: another apply in between, or a file that changed since it was read.
    Throws<InvalidOperationException>(() => f.Service.Originals.UpdateInstalledLive("another-apply", [(engine, [1], LiveEntry(f, LiveSettings.EngineFile).InstalledSha256)]));
    Throws<IOException>(() => f.Service.Originals.UpdateInstalledLive(f.Service.Originals.ReadCurrent()!.Id, [(engine, [1], LiveEntry(f, LiveSettings.EngineFile).InstalledSha256)]));
});
Test("Live: refused without the applied profile; a draft set back is applied again at launch; Back to stock DCS restores everything", () =>
{
    var f = E2e("live-restore"); var draft = LiveDraft(); var inventory = E2eInventory(f);
    var pristine = E2eTree(f, "game", "sg");
    Throws<InvalidOperationException>(() => f.Service.ApplyLive(draft, inventory)); // nothing applied yet
    f.Service.SyncApplied(draft, inventory);
    // Another profile (its features, so its id), or other DCS files: Launch DCS applies it first.
    Throws<InvalidOperationException>(() => WhileDcsRuns(f, () => f.Service.ApplyLive(draft with { Id = "e2e-other" }, inventory)));
    Throws<InvalidOperationException>(() => WhileDcsRuns(f, () => f.Service.ApplyLive(draft, inventory with { OptionsPath = Make("e2e/live-restore/other/options.lua", E2eLua) })));
    var engine = LiveEntry(f, LiveSettings.EngineFile).Path; var launched = File.ReadAllBytes(engine);
    WhileDcsRuns(f, () => f.Service.ApplyLive(draft with { ColorFixSaturation = 0.8 }, inventory));
    Require(!File.ReadAllBytes(engine).AsSpan().SequenceEqual(launched), "written live");
    // Set back to the applied values: the draft is the applied profile again, but its file is not; Launch DCS sees it.
    var back = f.Service.SyncApplied(draft, inventory);
    Require(back.Kind == LaunchSyncKind.Applied && File.ReadAllBytes(engine).AsSpan().SequenceEqual(launched), back.Message);
    Require(back.Message.Contains("(settings changed live are set back)"), "the reason names the live change, not an app update: " + back.Message);
    Require(f.Service.SyncApplied(draft, inventory).Kind == LaunchSyncKind.Unchanged);
    // Back to stock DCS after a live apply: complete, nothing left.
    WhileDcsRuns(f, () => f.Service.ApplyLive(draft with { ColorFixSaturation = 0.9, DepthBoostNearM = 1.3 }, inventory));
    var restored = f.Service.RestoreOriginals();
    Require(restored.Complete && f.Service.Originals.Status() is { Count: 0, State: "clean" }, string.Join("; ", restored.Conflicts));
    Require(E2eDiff(pristine, E2eTree(f, "game", "sg")) == "" && !Directory.Exists(Path.Combine(f.Base, "state/managed/profiles", draft.Id)), "Stock DCS again: " + E2eDiff(pristine, E2eTree(f, "game", "sg")));
});
// ---- Live mode phase 2: Quad Views' settings.cfg, OFXR's flow keys, Cheeky's DLSS 5 tuning; engine R144 ----------------
// The applied profile as if an app before 0.6.2 (no app version in its record) had installed it.
void LiveAsOldInstall(E2eFixture f)
{
    var path = Path.Combine(f.Service.Originals.Directory, "baseline.json");
    var node = System.Text.Json.Nodes.JsonNode.Parse(File.ReadAllText(path))!;
    Require(node["current"]?["appVersion"]?.GetValue<string>() == ProductInfo.Version, "the record names the app version that applied it");
    node["current"]!.AsObject().Remove("appVersion");
    AtomicFile.WriteText(path, node.ToJsonString(JsonData.Options));
}
VrProfile LiveCheekyDraft() => ProfileValidation.ResolveFeatures(new VrProfile
{
    Id = "e2e-live-cheeky", Name = "Live Cheeky", QuadViews = QuadProvider.None, FoveatedDlss = true, FrameGen = FrameGeneration.Nvidia,
    FoveaSource = FoveaSource.Profile, RefreshFromHeadset = false, FpsLimit = FpsLimitMode.Custom, RenderedFpsCap = 45
});
Test("Live phase 2: the key lists match the components, and the tags follow the install", () =>
{
    // Quad Views: exactly the eight keys of dcsvr_live.h, in any section; never its sizes, shape, turbo, gaze or debug keys.
    foreach (var key in new[] { "sharpen_focus_view", "smoothen_focus_view_edges", "dcsvr_sharpen_taper", "dcsvr_periphery_sharpen", "dcsvr_temporal", "dcsvr_temporal_tau_ms", "dcsvr_temporal_ramp_deg", "dcsvr_temporal_clip" })
        Require(LiveSettings.IsLiveKey(LiveSettings.QuadFile, "exe:DCS." + key, "1", null) && LiveSettings.IsLiveKey(LiveSettings.QuadFile, "." + key, "1", null) && !LiveSettings.IsLiveKey(LiveSettings.QuadFile, "exe:DCS." + key, "1", null, current: false), key);
    foreach (var key in new[] { "focus_view_shape", "turbo_mode", "focus_multiplier", "peripheral_multiplier", "horizontal_focus_section", "force_no_eye_tracking", "dcsvr_far_depth", "dcsvr_temporal_debug", "dcsvr_two_layers", "dcsvr_edge_match" })
        Require(!LiveSettings.IsLiveKey(LiveSettings.QuadFile, "exe:DCS." + key, "1", null), key);
    // 0.7 (Quad Views 0026): the eye-tracking filter, Far depth's curve and key; only with a 0.7 install.
    var hpp07 = File.ReadAllText(Path.Combine(workspace, "native/quadviews/dcsvr_live.h"));
    foreach (var key in new[] { "dcsvr_saccade_widening", "dcsvr_saccade_speed", "dcsvr_saccade_lead_ms", "dcsvr_saccade_max_extend", "dcsvr_saccade_hold_ms", "dcsvr_saccade_end_speed", "dcsvr_saccade_tail", "dcsvr_gaze_deadzone", "dcsvr_lost_ease_ms", "dcsvr_far_depth_preset", "dcsvr_far_depth_world_ipd", "dcsvr_far_depth_z0_m", "dcsvr_far_depth_gamma", "dcsvr_far_depth_toggle",
        "dcsvr_temporal_saccade_reset", "dcsvr_gaze_glide_ms", "dcsvr_focus_fade_in", "dcsvr_band_match", "dcsvr_band_match_color" })
        Require(LiveSettings.IsLiveKey(LiveSettings.QuadFile, "exe:DCS." + key, "1", null) && !LiveSettings.IsLiveKey(LiveSettings.QuadFile, "exe:DCS." + key, "1", null, current07: false) && hpp07.Contains('"' + key + '"'), key);
    // The text Quad Views gets has every live key the profile writes.
    var quadKeys = IniFile.Parse(ConfigurationWriters.QuadViews(new VrProfile())).Keys.Where(k => LiveSettings.IsLiveKey(LiveSettings.QuadFile, k, "1", null)).Count();
    var quadKeys06 = IniFile.Parse(ConfigurationWriters.QuadViews(new VrProfile())).Keys.Where(k => LiveSettings.IsLiveKey(LiveSettings.QuadFile, k, "1", null, current07: false)).Count();
    Require(quadKeys == 24 && quadKeys06 == 8, "Quad Views writes " + quadKeys + " live keys, " + quadKeys06 + " for an older install");
    // OFXR: the NVIDIA flow keys, not the preset (R148: OFXR re-initialises the flow for it, DCS froze for 6.8 s); from 0.7
    // the headset panel's keys; the flow keys only when DCS started with NVIDIA frame generation.
    var ofxr = IniFile.Parse(ConfigurationWriters.Ofxr(new VrProfile { FrameGen = FrameGeneration.Nvidia }));
    // OFXR 0104/0123: the generated-frame quality keys, with NVIDIA frame generation and an OFXR that reads them.
    string[] fgQualityKeys = ["ofxr.dcs_motion_hud_guard", "ofxr.dcs_motion_mask_band", "ofxr.dcs_motion_sky_occlusion", "ofxr.nvidia_edge_choice"];
    Require(ofxr.Keys.Where(k => LiveSettings.IsLiveKey(LiveSettings.FlowFile, k, "1", null)).Order().SequenceEqual(new[] { "ofxr.dcs_motion_hud_guard", "ofxr.dcs_motion_mask_band", "ofxr.dcs_motion_sky_occlusion",
        "ofxr.diag_vram", "ofxr.nvidia_bidirectional", "ofxr.nvidia_edge_choice", "ofxr.nvidia_input_scale", "ofxr.nvidia_occlusion_aware", "overlay.panel_position", "overlay.position" }));
    Require(ofxr.Keys.Where(k => LiveSettings.IsLiveKey(LiveSettings.FlowFile, k, "1", null, current07: false, fgQuality: false)).Order().SequenceEqual(new[] { "ofxr.nvidia_bidirectional", "ofxr.nvidia_input_scale", "ofxr.nvidia_occlusion_aware" }));
    Require(fgQualityKeys.All(ofxr.ContainsKey) && fgQualityKeys.All(k => !LiveSettings.IsLiveKey(LiveSettings.FlowFile, k, "1", null, fgQuality: false) && !LiveSettings.IsLiveKey(LiveSettings.FlowFile, k, "1", null, nvidiaFlow: false)), "an older OFXR or no NVIDIA flow: they wait");
    Require(ofxr.Keys.Where(k => LiveSettings.IsLiveKey(LiveSettings.FlowFile, k, "1", null, nvidiaFlow: false)).Order().SequenceEqual(new[] { "ofxr.diag_vram", "overlay.panel_position", "overlay.position" }));
    Require(!LiveSettings.IsLiveKey(LiveSettings.FlowFile, "ofxr.smooth_cursor", "1", null) && !LiveSettings.IsLiveKey(LiveSettings.FlowFile, "ofxr.cursor_follow_mouse", "1", null), "the smooth cursor waits");
    Require(!LiveSettings.IsLiveKey(LiveSettings.FlowFile, "ofxr.nvidia_preset", "fast", null), "the preset waits");
    Require(!LiveSettings.IsLiveKey(LiveSettings.FlowFile, "ofxr.backend", "nvidia", null) && !LiveSettings.IsLiveKey(LiveSettings.FlowFile, "ofxr.triple_frame_gen", "1", null) && !LiveSettings.IsLiveKey(LiveSettings.FlowFile, "ofxr.nvidia_preset", "fast", null, current: false));
    // Cheeky: the sixteen keys of dcs_live_keys, each one Cheeky's writer emits; its start-only keys never.
    var cheeky = IniFile.Parse(ConfigurationWriters.Cheeky(new VrProfile { FoveatedDlss = true }));
    var hpp = File.ReadAllText(Path.Combine(workspace, "patches/cheeky/dcs_live_reload.hpp"));
    var liveKeys = cheeky.Keys.Where(k => LiveSettings.IsLiveKey(LiveSettings.NeuralFile, k, "1", null)).ToArray();
    Require(liveKeys.Length == 16 && liveKeys.All(k => hpp.Contains('"' + k[(k.IndexOf('.') + 1)..] + '"')), "Cheeky live keys: " + string.Join(", ", liveKeys));
    foreach (var key in new[] { "Enabled", "D3D11D3D12Transport", "NrEnabled", "NrFoveated", "NrUseSrFoveation", "NrProcessingOrder", "PeripheralDlaa", "CenterPreset", "D3D12LowerHook", "NrWidth", "NrHeight", "NrWorkingScale", "Width", "Height", "PeripheralDlaaScale", "CenterMode", "AutoStereoAlignment", "EyeCalibrationContinuous" })
        Require(!LiveSettings.IsLiveKey(LiveSettings.NeuralFile, "CheekyFoveatedDLSS." + key, "1", null), key);
    // Tags: Quad Views, OFXR and Cheeky only for a profile a current app applied; OFXR only with NVIDIA frame generation;
    // Diagnostic hooks only while off; an older install keeps phase 1.
    TransactionJournal Journal(string? version, params string[] files) => new() { Id = "j", ProfileId = "p", AppVersion = version, Entries = [.. files.Select(n => new JournalEntry { Path = Path.Combine(root, "x", n), InstalledSha256 = "0" })] };
    string[] all = [LiveSettings.EngineFile, LiveSettings.QuadFile, LiveSettings.FlowFile, LiveSettings.NeuralFile];
    var nvidia = new VrProfile { EngineOptimizations = true, FrameGen = FrameGeneration.Nvidia, QuadViews = QuadProvider.QuadViewsFoveated };
    var tags = LiveSettings.AvailableFields(nvidia, Journal(ProductInfo.Version, all));
    Require(new[] { "quadSharpening", "quadEdgeBlend", "peripheryStabilityStrength", "nvidiaFlowScale", "bidirectionalFlow", "neuralIntensity", "neuralStyle", "neuralMotionScaleX", "engineDiagnosticHooks", "engineModelAllocator" }.All(tags.Contains) && !tags.Contains("flowPreset"), string.Join(", ", tags));
    var old = LiveSettings.AvailableFields(nvidia, Journal(null, all));
    Require(old.Contains("engineBeeps") && old.Contains("engineModelAllocator") && !old.Contains("quadSharpening") && !old.Contains("flowPreset") && !old.Contains("neuralIntensity") && !old.Contains("engineDiagnosticHooks"), string.Join(", ", old));
    Require(!LiveSettings.AvailableFields(nvidia with { FrameGen = FrameGeneration.FidelityFx }, Journal(ProductInfo.Version, all)).Contains("nvidiaFlowScale"), "FidelityFX: the flow keys mean nothing");
    // The quality options: only with an OFXR whose DLL has their live contract (0123's marker, DCSC-OFXR-LIVE-FG/2 or a
    // later number). 0.7.0's has not; nor has an OFXR with only 0104's key names (each change armed unused swapchains).
    Require(LiveSettings.FgQualityFields.All(n => LiveSettings.Find(n) is { Kind: LiveSettings.Kind.Flow }) && !LiveSettings.FgQualityFields.Any(tags.Contains), "no OFXR layer in the journal: " + string.Join(", ", tags));
    var newLayer = Path.Combine(root, "fgq-new", LiveSettings.OfxrLayerFile); var oldLayer = Path.Combine(root, "fgq-old", LiveSettings.OfxrLayerFile);
    Directory.CreateDirectory(Path.GetDirectoryName(newLayer)!); Directory.CreateDirectory(Path.GetDirectoryName(oldLayer)!);
    File.WriteAllBytes(newLayer, [.. "MZ"u8, .. "x DCSC-OFXR-LIVE-FG/2\0 y"u8]);
    File.WriteAllBytes(oldLayer, [.. "MZ"u8, .. System.Text.Encoding.Unicode.GetBytes("x nvidia_occlusion_aware y dcs_motion_hud_guard z dcs_motion_sky_occlusion")]);
    Require(LiveSettings.HasLiveContract("DCSC-OFXR-LIVE-FG/2"u8) && LiveSettings.HasLiveContract("a DCSC-OFXR-LIVE-FG/1 b DCSC-OFXR-LIVE-FG/12\0"u8)
        && !LiveSettings.HasLiveContract("DCSC-OFXR-LIVE-FG/1\0"u8) && !LiveSettings.HasLiveContract("DCSC-OFXR-LIVE-FG/"u8) && !LiveSettings.HasLiveContract("DCSC-OFXR-LIVE-FG/x2"u8),
        "the live contract marker: its number from 2 up, every occurrence looked at");
    TransactionJournal WithLayer(string layer) => Journal(ProductInfo.Version, all) with { Entries = [.. Journal(ProductInfo.Version, all).Entries, new JournalEntry { Path = layer, InstalledSha256 = "0" }] };
    var withNew = LiveSettings.AvailableFields(nvidia, WithLayer(newLayer));
    Require(LiveSettings.FgQualityInstalled(WithLayer(newLayer)) && !LiveSettings.FgQualityInstalled(WithLayer(oldLayer)) && LiveSettings.FgQualityFields.All(withNew.Contains)
        && !LiveSettings.FgQualityFields.Any(LiveSettings.AvailableFields(nvidia, WithLayer(oldLayer)).Contains) && !LiveSettings.FgQualityFields.Any(LiveSettings.AvailableFields(nvidia with { FrameGen = FrameGeneration.FidelityFx }, WithLayer(newLayer)).Contains),
        "tagged live with this OFXR and NVIDIA frame generation only");
    // 0.7: the eye-tracking refinements, Far depth's strength and key, the headset panel (whenever OFXR runs, FidelityFX
    // too); none of them for an install by an older app, whose Quad Views and OFXR read them at start.
    string[] live07 = ["quadSaccadeLead", "quadSaccadeTail", "quadGazeStabilize", "quadLostGazeEase", "farDepthPreset", "farDepthToggleKey", "showOverlay", "headsetPanelPosition", "diagnosticVram",
        "quadHideFocusEdge", "quadGazeGlideMs", "quadFocusFadeIn", "quadKeepHistoryOnSaccade", "quadBandMatch", "quadBandMatchColor"];
    Require(LiveSettings.Live07.SetEquals(live07) && live07.All(tags.Contains), string.Join(", ", tags));
    var ffxTags = LiveSettings.AvailableFields(nvidia with { FrameGen = FrameGeneration.FidelityFx }, Journal(ProductInfo.Version, all));
    Require(ffxTags.Contains("showOverlay") && ffxTags.Contains("diagnosticVram") && ffxTags.Contains("headsetPanelPosition"), "FidelityFX: the panel is live");
    var old067 = LiveSettings.AvailableFields(nvidia, Journal("0.6.7", all));
    Require(old067.Contains("quadSharpening") && old067.Contains("nvidiaFlowScale") && !live07.Any(old067.Contains), string.Join(", ", old067));
    var noOfxr = LiveSettings.AvailableFields(nvidia with { FrameGen = FrameGeneration.Off }, Journal(ProductInfo.Version, all));
    Require(!noOfxr.Contains("showOverlay") && !noOfxr.Contains("diagnosticVram") && noOfxr.Contains("quadSaccadeLead"), "without OFXR no panel tags");
    Require(!LiveSettings.Current07(Journal("0.6.7")) && LiveSettings.Current07(Journal("0.7.0-preview")) && LiveSettings.Current07(Journal("0.7.0")) && LiveSettings.Current07(Journal(ProductInfo.Version)));
    Require(!LiveSettings.AvailableFields(nvidia with { EngineDiagnosticHooks = true }, Journal(ProductInfo.Version, all)).Contains("engineDiagnosticHooks"), "on at start: off waits");
    Require(!LiveSettings.Current(Journal("0.6.1")) && LiveSettings.Current(Journal("0.6.2-preview")) && LiveSettings.Current(Journal("0.6.2")) && !LiveSettings.Current(Journal("garbage")));
    // Setting values in an INI keeps everything else (Cheeky's own keys, comments, line endings) and adds a missing key.
    var text = "; c\r\n[CheekyFoveatedDLSS]\r\nNrIntensity=0.5 ; x\r\nEyeCalibrationLearnedYaw=0.1\r\n";
    var set = IniFile.SetValues(text, new Dictionary<string, string> { ["CheekyFoveatedDLSS.NrIntensity"] = "0.42", ["CheekyFoveatedDLSS.NrStyle"] = "2" });
    Require(set == "; c\r\n[CheekyFoveatedDLSS]\r\nNrIntensity=0.42\r\nEyeCalibrationLearnedYaw=0.1\r\nNrStyle=2\r\n", set);
    Require(IniFile.Encode("a", [0xFF, 0xFE]) is [0xFF, 0xFE, (byte)'a', 0] && IniFile.Encode("a", [(byte)'x']) is [(byte)'a']);
});
Test("Live phase 2: Quad Views' sharpening and periphery stability are written live; its sizes and shape wait", () =>
{
    var f = E2e("live-quad"); var draft = LiveDraft(); var inventory = E2eInventory(f);
    f.Service.SyncApplied(draft, inventory);
    var settings = LiveEntry(f, LiveSettings.QuadFile).Path; var before = E2eTree(f, "game", "sg", "state/managed");
    var edited = draft with { QuadSharpening = 0.45, QuadPeripheryContrast = 0.1, QuadSharpenTaper = !draft.QuadSharpenTaper, PeripheryStability = true, PeripheryStabilityStrength = 0.75, QuadEdgeBlend = 0.15 };
    var result = WhileDcsRuns(f, () => f.Service.ApplyLive(edited, inventory));
    Require(result.Written.SequenceEqual([settings]) && result.Waiting.Count == 0
        && result.Applied.Order(StringComparer.Ordinal).SequenceEqual(new[] { "peripheryStability", "peripheryStabilityStrength", "quadEdgeBlend", "quadPeripheryContrast", "quadSharpenTaper", "quadSharpening" }), result.Message);
    var after = E2eTree(f, "game", "sg", "state/managed");
    Require(before.Keys.Union(after.Keys).Where(k => before.GetValueOrDefault(k) != after.GetValueOrDefault(k)).Select(Path.GetFileName).SequenceEqual([LiveSettings.QuadFile]), E2eDiff(before, after));
    var values = IniFile.Parse(File.ReadAllText(settings));
    Require(values["exe:DCS.sharpen_focus_view"] == "0.45" && values["exe:DCS.dcsvr_temporal"] == "1" && values["exe:DCS.dcsvr_temporal_tau_ms"] == "60" && values["exe:DCS.smoothen_focus_view_edges"] == "0.15", "new values");
    Require(LiveEntry(f, LiveSettings.QuadFile).InstalledSha256 == Hashing.FileSha256(settings), "recorded");
    // Sizes, the round shape and turbo are read at start: the whole file waits.
    foreach (var wait in new[] { edited with { FoveaWidth = draft.FoveaWidth - 0.05 }, edited with { QuadRoundFocus = !draft.QuadRoundFocus }, edited with { QuadTurbo = !draft.QuadTurbo } })
    {
        var r = WhileDcsRuns(f, () => f.Service.ApplyLive(wait with { QuadSharpening = 0.4 }, inventory));
        Require(r.Written.Count == 0 && r.Waiting.Contains("quadSharpening") && IniFile.Parse(File.ReadAllText(settings))["exe:DCS.sharpen_focus_view"] == "0.45", r.Message);
    }
    // Launch DCS afterwards applies the draft; then nothing is left to do.
    Require(f.Service.SyncApplied(edited, inventory).Kind == LaunchSyncKind.Applied && f.Service.SyncApplied(edited, inventory).Kind == LaunchSyncKind.Unchanged);
});
Test("Live phase 2: an install by an app before 0.6.2 keeps Quad Views, OFXR and Cheeky for the next launch", () =>
{
    var f = E2e("live-old"); var draft = LiveDraft() with { EngineModelAllocator = false }; var inventory = E2eInventory(f);
    f.Service.SyncApplied(draft, inventory);
    LiveAsOldInstall(f);
    var settings = LiveEntry(f, LiveSettings.QuadFile); var engine = LiveEntry(f, LiveSettings.EngineFile);
    var quad = WhileDcsRuns(f, () => f.Service.ApplyLive(draft with { QuadSharpening = 0.45, ColorFixSaturation = 1.3 }, inventory));
    Require(quad.Applied.SequenceEqual(["colorFixSaturation"]) && quad.Waiting.SequenceEqual(["quadSharpening"]) && quad.Written.SequenceEqual([engine.Path]) && Hashing.FileSha256(settings.Path) == settings.InstalledSha256, quad.Message);
    // The older engine module: the allocator does not switch on live, Diagnostics waits.
    var model = WhileDcsRuns(f, () => f.Service.ApplyLive(draft with { EngineModelAllocator = true, ColorFixSaturation = 1.3 }, inventory));
    Require(model.Waiting.Contains("engineModelAllocator") && model.Written.Count == 0, model.Message);
    var hooks = WhileDcsRuns(f, () => f.Service.ApplyLive(draft with { EngineDiagnosticHooks = true, ColorFixSaturation = 1.3 }, inventory));
    Require(hooks.Waiting.Contains("engineDiagnosticHooks") && hooks.Written.Count == 0, hooks.Message);
    Require(!LiveSettings.AvailableFields(f.Service.ReadAppliedProfile()!.Profile, f.Service.ReadAppliedProfile()!.Journal).Contains("quadSharpening"), "no tag");
});
Test("Live phase 2: engine R144 switches the Model allocator on live and Diagnostic hooks on (not off)", () =>
{
    var f = E2e("live-r144"); var draft = LiveDraft() with { EngineModelAllocator = false }; var inventory = E2eInventory(f);
    f.Service.SyncApplied(draft, inventory);
    var engine = LiveEntry(f, LiveSettings.EngineFile).Path;
    var on = WhileDcsRuns(f, () => f.Service.ApplyLive(draft with { EngineModelAllocator = true, EngineDiagnosticHooks = true }, inventory));
    Require(on.Written.SequenceEqual([engine]) && on.Applied.Order().SequenceEqual(new[] { "engineDiagnosticHooks", "engineModelAllocator" }), on.Message);
    var ini = IniFile.Parse(IniFile.Decode(File.ReadAllBytes(engine)));
    Require(ini["Model.AllocSlabs"] == "1" && ini["General.Diagnostics"] == "1", "written");
    // Hooks once in stay until DCS restarts: back off, the engine file waits whole (the allocator with it).
    var off = WhileDcsRuns(f, () => f.Service.ApplyLive(draft, inventory));
    Require(off.Written.Count == 0 && IniFile.Parse(IniFile.Decode(File.ReadAllBytes(engine))) is { } kept && kept["General.Diagnostics"] == "1" && kept["Model.AllocSlabs"] == "1", off.Message);
    // The draft is profile.json again, but neither is in effect: both wait (R148 step 16 listed none).
    Require(off.Applied.Count == 0 && off.Waiting.Order().SequenceEqual(new[] { "engineDiagnosticHooks", "engineModelAllocator" }), off.Message);
    var allocatorOff = WhileDcsRuns(f, () => f.Service.ApplyLive(draft with { EngineDiagnosticHooks = true }, inventory));
    Require(allocatorOff.Written.SequenceEqual([engine]) && allocatorOff.Applied.Order().SequenceEqual(new[] { "engineDiagnosticHooks", "engineModelAllocator" }) && allocatorOff.Waiting.Count == 0
        && IniFile.Parse(IniFile.Decode(File.ReadAllBytes(engine)))["Model.AllocSlabs"] == "0", allocatorOff.Message);
});
Test("Live: applied and waiting are counted against what is installed now, not profile.json (R148 steps 15 and 16)", () =>
{
    var f = E2e("live-installed"); var draft = LiveDraft(); var inventory = E2eInventory(f);
    Require(f.Service.SyncApplied(draft, inventory).Kind == LaunchSyncKind.Applied && !draft.EngineDiagnosticHooks);
    var engine = LiveEntry(f, LiveSettings.EngineFile).Path; var settings = LiveEntry(f, LiveSettings.QuadFile).Path;
    // Steps 1-2 and 14: Quad Views' sharpening and periphery contrast live, then Diagnostic hooks on.
    var sharp = draft with { QuadSharpening = 0.3, QuadPeripheryContrast = 0.6 };
    var first = WhileDcsRuns(f, () => f.Service.ApplyLive(sharp, inventory));
    Require(first.Written.SequenceEqual([settings]) && first.Applied.Order().SequenceEqual(new[] { "quadPeripheryContrast", "quadSharpening" }) && first.Waiting.Count == 0, first.Message);
    var hooks = sharp with { EngineDiagnosticHooks = true };
    var on = WhileDcsRuns(f, () => f.Service.ApplyLive(hooks, inventory));
    Require(on.Written.SequenceEqual([engine]) && on.Applied.Order().SequenceEqual(new[] { "engineDiagnosticHooks", "quadPeripheryContrast", "quadSharpening" }) && on.Waiting.Count == 0, on.Message);
    // Step 15: Quad Views turbo waits, and settings.cfg with it; the sharpening and contrast written before are in effect
    // (R148 listed them as waiting too).
    var turbo = WhileDcsRuns(f, () => f.Service.ApplyLive(hooks with { QuadTurbo = !draft.QuadTurbo }, inventory));
    Require(turbo.Written.Count == 0 && turbo.Waiting.SequenceEqual(["quadTurbo"]) && turbo.Applied.Order().SequenceEqual(new[] { "engineDiagnosticHooks", "quadPeripheryContrast", "quadSharpening" }), turbo.Message);
    Require(turbo.Message == "Already in effect. 1 setting waits for the next launch.", turbo.Message);
    // Step 16, back to the launched profile: Quad Views goes back live; Diagnostic hooks stay in until DCS restarts, so
    // the engine file waits and the hooks are listed as waiting (R148: waiting []).
    var back = WhileDcsRuns(f, () => f.Service.ApplyLive(draft, inventory));
    Require(back.Written.SequenceEqual([settings]) && back.Applied.Order().SequenceEqual(new[] { "quadPeripheryContrast", "quadSharpening" }) && back.Waiting.SequenceEqual(["engineDiagnosticHooks"]), back.Message);
    Require(IniFile.Parse(IniFile.Decode(File.ReadAllBytes(engine)))["General.Diagnostics"] == "1" && IniFile.Parse(File.ReadAllText(settings))["exe:DCS.sharpen_focus_view"] == IniFile.Parse(ConfigurationWriters.QuadViews(draft))["exe:DCS.sharpen_focus_view"], "hooks kept, sharpening back");
    var still = WhileDcsRuns(f, () => f.Service.ApplyLive(draft, inventory));
    Require(still.Written.Count == 0 && still.Applied.Count == 0 && still.Waiting.SequenceEqual(["engineDiagnosticHooks"]), still.Message);
    var record = Path.Combine(f.Service.StateRoot, "live.json");
    Require(File.Exists(record) && File.ReadAllText(record).Contains("engineDiagnosticHooks"), "recorded");
    // Launch DCS (a new apply) makes profile.json what is in effect again.
    Require(f.Service.SyncApplied(draft, inventory).Kind == LaunchSyncKind.Applied, "the engine file differs from the launched one");
    var fresh = WhileDcsRuns(f, () => f.Service.ApplyLive(draft, inventory));
    Require(fresh.Written.Count == 0 && fresh.Applied.Count == 0 && fresh.Waiting.Count == 0, fresh.Message);
    // A record that cannot be read counts for nothing.
    File.WriteAllText(record, "{ not json");
    Require(WhileDcsRuns(f, () => f.Service.ApplyLive(draft with { QuadSharpening = 0.4 }, inventory)).Applied.SequenceEqual(["quadSharpening"]), "unreadable record");
});
Test("Live phase 2: OFXR's NVIDIA flow is written live only when DCS started with NVIDIA frame generation", () =>
{
    var f = E2e("live-ofxr"); var draft = LiveCheekyDraft(); var inventory = E2eInventory(f);
    Require(f.Service.SyncApplied(draft, inventory).Kind == LaunchSyncKind.Applied);
    var ofxr = LiveEntry(f, LiveSettings.FlowFile).Path;
    var preset = draft.FlowPreset.ToString().ToLowerInvariant();
    Require(draft.FlowPreset == NvidiaFlowPreset.Medium && !draft.BidirectionalFlow && IniFile.Parse(IniFile.Decode(File.ReadAllBytes(ofxr)))["ofxr.nvidia_occlusion_aware"] == "1", "the default flow: occlusion on");
    // R148: a preset change re-initialised OFXR's flow (5.5 s) and froze DCS for 6.8 s: it waits for the next launch,
    // and the whole file with it.
    var fast = WhileDcsRuns(f, () => f.Service.ApplyLive(draft with { FlowPreset = NvidiaFlowPreset.Fast, NvidiaFlowScale = 75, BidirectionalFlow = true }, inventory));
    Require(fast.Written.Count == 0 && fast.Applied.Count == 0 && fast.Waiting.Order().SequenceEqual(new[] { "bidirectionalFlow", "flowPreset", "nvidiaFlowScale" })
        && IniFile.Parse(IniFile.Decode(File.ReadAllBytes(ofxr)))["ofxr.nvidia_preset"] == preset, fast.Message);
    // Resolution and bidirectional flow apply live (one short hitch); the occlusion choice follows bidirectional flow.
    var flow = WhileDcsRuns(f, () => f.Service.ApplyLive(draft with { NvidiaFlowScale = 75, BidirectionalFlow = true }, inventory));
    Require(flow.Written.SequenceEqual([ofxr]) && flow.Applied.Order().SequenceEqual(new[] { "bidirectionalFlow", "nvidiaFlowScale" }) && flow.Waiting.Count == 0, flow.Message);
    var ini = IniFile.Parse(IniFile.Decode(File.ReadAllBytes(ofxr)));
    Require(File.ReadAllBytes(ofxr) is [0xFF, 0xFE, ..] && ini["ofxr.nvidia_preset"] == preset && ini["ofxr.nvidia_input_scale"] == "75" && ini["ofxr.nvidia_bidirectional"] == "1" && ini["ofxr.nvidia_occlusion_aware"] == "0", "new flow, UTF-16 kept");
    // The preset on top of the live flow: only the preset waits; the live ones stay in effect.
    var slow = WhileDcsRuns(f, () => f.Service.ApplyLive(draft with { FlowPreset = NvidiaFlowPreset.Slow, NvidiaFlowScale = 75, BidirectionalFlow = true }, inventory));
    Require(slow.Written.Count == 0 && slow.Waiting.SequenceEqual(["flowPreset"]) && slow.Applied.Order().SequenceEqual(new[] { "bidirectionalFlow", "nvidiaFlowScale" }), slow.Message);
    // Anything else in OFXR's file is read at start.
    var factor = WhileDcsRuns(f, () => f.Service.ApplyLive(draft with { NvidiaFlowScale = 75, BidirectionalFlow = true, FrameGenFactor = draft.FrameGenFactor == 3 ? 2 : 3 }, inventory));
    Require(factor.Written.Count == 0 && factor.Waiting.SequenceEqual(["frameGenFactor"]) && IniFile.Parse(IniFile.Decode(File.ReadAllBytes(ofxr)))["ofxr.nvidia_preset"] == preset, factor.Message);
    // DCS started with FidelityFX: the flow keys wait (OFXR has no NVIDIA flow to rebuild).
    var g = E2e("live-ofxr-ffx"); var ffx = draft with { FrameGen = FrameGeneration.FidelityFx }; g.Service.SyncApplied(ffx, E2eInventory(g));
    var none = WhileDcsRuns(g, () => g.Service.ApplyLive(ffx with { FlowPreset = NvidiaFlowPreset.Fast }, E2eInventory(g)));
    Require(none.Written.Count == 0 && none.Waiting.SequenceEqual(["flowPreset"]), none.Message);
    // DCS started with foveated frame generation: bidirectional flow also changes a key OFXR reads at start, so it
    // waits and carries no Live tag; the flow resolution alone is still live.
    var h = E2e("live-ofxr-foveated"); var foveated = LiveDraft() with { FrameGen = FrameGeneration.Nvidia, FrameGenFoveated = true }; h.Service.SyncApplied(foveated, E2eInventory(h));
    var applied = h.Service.ReadAppliedProfile()!; var fovTags = LiveSettings.AvailableFields(applied.Profile, applied.Journal);
    Require(foveated.UsesFoveatedFrameGen && fovTags.Contains("nvidiaFlowScale") && !fovTags.Contains("bidirectionalFlow"), string.Join(", ", fovTags));
    var both = WhileDcsRuns(h, () => h.Service.ApplyLive(foveated with { BidirectionalFlow = true }, E2eInventory(h)));
    Require(both.Written.Count == 0 && both.Applied.Count == 0 && both.Waiting.SequenceEqual(["bidirectionalFlow"]), both.Message);
    var scale = WhileDcsRuns(h, () => h.Service.ApplyLive(foveated with { NvidiaFlowScale = 75 }, E2eInventory(h)));
    Require(scale.Written.Count == 1 && scale.Applied.SequenceEqual(["nvidiaFlowScale"]) && scale.Waiting.Count == 0, scale.Message);
});
Test("Live: the generated-frame quality options are written live with this OFXR, on and back off", () =>
{
    var f = E2e("live-ofxr-quality"); var draft = LiveCheekyDraft(); var inventory = E2eInventory(f);
    Require(draft.FrameGen == FrameGeneration.Nvidia && f.Service.SyncApplied(draft, inventory).Kind == LaunchSyncKind.Applied);
    var applied = f.Service.ReadAppliedProfile()!;
    // The fixture's OFXR layer is a stand-in without the live contract: as installed by 0.7.0, every one waits.
    var layer = applied.Journal.Entries.Single(e => Path.GetFileName(e.Path).Equals(LiveSettings.OfxrLayerFile, StringComparison.OrdinalIgnoreCase)).Path;
    Require(!LiveSettings.FgQualityInstalled(applied.Journal) && !LiveSettings.FgQualityFields.Any(LiveSettings.AvailableFields(applied.Profile, applied.Journal).Contains), "a layer without them");
    var waits = WhileDcsRuns(f, () => f.Service.ApplyLive(draft with { FrameGenHudGuard = true }, inventory));
    Require(waits.Written.Count == 0 && waits.Waiting.SequenceEqual(["frameGenHudGuard"]), waits.Message);
    // This version's OFXR has them (0123's live contract marker in the DLL).
    File.WriteAllBytes(layer, [.. "MZ"u8, .. "DCSC-OFXR-LIVE-FG/2\0"u8]);
    Require(LiveSettings.FgQualityInstalled(applied.Journal) && LiveSettings.FgQualityFields.All(LiveSettings.AvailableFields(applied.Profile, applied.Journal).Contains), "this build's OFXR reads them");
    Require(LiveSettings.OfxrReadsFgQuality(DeferredOfxr) || !File.Exists(DeferredOfxr), "the built OFXR layer has the live contract marker");
    var ofxr = LiveEntry(f, LiveSettings.FlowFile).Path;
    var on = WhileDcsRuns(f, () => f.Service.ApplyLive(draft with { FrameGenHudGuard = true, FrameGenSkyOcclusion = true }, inventory));
    Require(on.Written.SequenceEqual([ofxr]) && on.Applied.Order().SequenceEqual(new[] { "frameGenHudGuard", "frameGenSkyOcclusion" }) && on.Waiting.Count == 0, on.Message);
    var ini = IniFile.Parse(IniFile.Decode(File.ReadAllBytes(ofxr)));
    Require(ini["ofxr.dcs_motion_hud_guard"] == "1" && ini["ofxr.dcs_motion_sky_occlusion"] == "1" && ini["ofxr.nvidia_edge_choice"] == "0" && !ini.ContainsKey("ofxr.dcs_motion_occlusion_fill"), "written");
    var more = WhileDcsRuns(f, () => f.Service.ApplyLive(draft with { FrameGenEdgeChoice = true, FrameGenHudGuard = true, FrameGenSkyOcclusion = true }, inventory));
    Require(more.Written.SequenceEqual([ofxr]) && more.Waiting.Count == 0 && IniFile.Parse(IniFile.Decode(File.ReadAllBytes(ofxr)))["ofxr.nvidia_edge_choice"] == "1", more.Message);
    // Back to the launched profile (the settings off, so missing from profile.json): written live again, nothing waits.
    var off = WhileDcsRuns(f, () => f.Service.ApplyLive(draft, inventory));
    Require(off.Written.SequenceEqual([ofxr]) && off.Applied.Order().SequenceEqual(new[] { "frameGenEdgeChoice", "frameGenHudGuard", "frameGenSkyOcclusion" }) && off.Waiting.Count == 0, off.Message);
    var still = WhileDcsRuns(f, () => f.Service.ApplyLive(draft, inventory));
    Require(still.Written.Count == 0 && still.Applied.Count == 0 && still.Waiting.Count == 0, still.Message);
});
Test("Live 0.7: Quad Views' eye-tracking refinements and Far depth's strength are written live, Far depth on/off waits; OFXR's panel live with FidelityFX too", () =>
{
    var f = E2e("live-07-quad"); var draft = LiveDraft() with { FarDepth = true }; var inventory = E2eInventory(f);
    Require(f.Service.SyncApplied(draft, inventory).Kind == LaunchSyncKind.Applied && draft.UsesFarDepth, "applied with Far depth");
    var settings = LiveEntry(f, LiveSettings.QuadFile).Path;
    var edited = draft with { QuadSaccadeTail = !draft.QuadSaccadeTail, QuadGazeStabilize = !draft.QuadGazeStabilize, QuadLostGazeEase = !draft.QuadLostGazeEase, FarDepthPreset = FarDepthPreset.Strong };
    var result = WhileDcsRuns(f, () => f.Service.ApplyLive(edited, inventory));
    Require(result.Written.SequenceEqual([settings]) && result.Waiting.Count == 0
        && result.Applied.Order(StringComparer.Ordinal).SequenceEqual(new[] { "farDepthPreset", "quadGazeStabilize", "quadLostGazeEase", "quadSaccadeTail" }), result.Message);
    var values = IniFile.Parse(File.ReadAllText(settings));
    Require(values["exe:DCS.dcsvr_far_depth_preset"] == "strong" && values["exe:DCS.dcsvr_far_depth"] == "1", "new values");
    var off = WhileDcsRuns(f, () => f.Service.ApplyLive(edited with { FarDepth = false }, inventory));
    Require(off.Written.Count == 0 && off.Waiting.Contains("farDepth"), off.Message);

    var g = E2e("live-07-panel"); var ffx = LiveCheekyDraft() with { FrameGen = FrameGeneration.FidelityFx }; g.Service.SyncApplied(ffx, E2eInventory(g));
    var ofxr = LiveEntry(g, LiveSettings.FlowFile).Path;
    var panel = WhileDcsRuns(g, () => g.Service.ApplyLive(ffx with { ShowOverlay = !ffx.ShowOverlay, DiagnosticVram = !ffx.DiagnosticVram, HeadsetPanelPosition = PanelPosition.LowerLeft }, E2eInventory(g)));
    Require(panel.Written.SequenceEqual([ofxr]) && panel.Waiting.Count == 0 && panel.Applied.Order(StringComparer.Ordinal).SequenceEqual(new[] { "diagnosticVram", "headsetPanelPosition", "showOverlay" }), panel.Message);
    var ini = IniFile.Parse(IniFile.Decode(File.ReadAllBytes(ofxr)));
    Require(ini["overlay.panel_position"] == "lower_left" && ini["ofxr.diag_vram"] == (ffx.DiagnosticVram ? "0" : "1"), "panel values");
    // The flow keys still wait with FidelityFX, and so does the smooth cursor.
    var flow = WhileDcsRuns(g, () => g.Service.ApplyLive(ffx with { NvidiaFlowScale = 75 }, E2eInventory(g)));
    Require(flow.Written.Count == 0, flow.Message);
    var cursor = WhileDcsRuns(g, () => g.Service.ApplyLive(ffx with { SmoothCursor = !ffx.SmoothCursor }, E2eInventory(g)));
    Require(cursor.Written.Count == 0 && cursor.Waiting.Contains("smoothCursor"), cursor.Message);
});
Test("Live 0.7: Hide the focus edge and its parts switch live with a 0.7 install; an install by 0.6.6 keeps them for the next launch", () =>
{
    var f = E2e("live-07-edge"); var draft = LiveDraft(); var inventory = E2eInventory(f);
    Require(draft.QuadHideFocusEdge && f.Service.SyncApplied(draft, inventory).Kind == LaunchSyncKind.Applied, "applied with Hide the focus edge on (default)");
    var settings = LiveEntry(f, LiveSettings.QuadFile).Path;
    Require(LiveSettings.AvailableFields(f.Service.ReadAppliedProfile()!.Profile, f.Service.ReadAppliedProfile()!.Journal).Contains("quadHideFocusEdge"), "tagged live");
    var off = WhileDcsRuns(f, () => f.Service.ApplyLive(draft with { QuadHideFocusEdge = false }, inventory));
    Require(off.Written.SequenceEqual([settings]) && off.Applied.SequenceEqual(["quadHideFocusEdge"]) && off.Waiting.Count == 0, off.Message);
    var values = IniFile.Parse(File.ReadAllText(settings));
    Require(values["exe:DCS.dcsvr_gaze_glide_ms"] == "0" && values["exe:DCS.dcsvr_focus_fade_in"] == "0" && values["exe:DCS.dcsvr_band_match"] == "0" && values["exe:DCS.dcsvr_temporal_saccade_reset"] == "1", "off: Quad Views as before");
    // Back on with another glide: both are in effect now (the switch was off in flight, not in profile.json).
    var on = WhileDcsRuns(f, () => f.Service.ApplyLive(draft with { QuadGazeGlideMs = 60 }, inventory));
    Require(on.Written.SequenceEqual([settings]) && on.Applied.Order(StringComparer.Ordinal).SequenceEqual(new[] { "quadGazeGlideMs", "quadHideFocusEdge" }) && on.Waiting.Count == 0, on.Message);
    Require(IniFile.Parse(File.ReadAllText(settings))["exe:DCS.dcsvr_gaze_glide_ms"] == "60", "the new glide");

    // The same switch with Quad Views installed by 0.6.6 (it reads none of these keys while it runs): waits, file untouched.
    var g = E2e("live-07-edge-066"); g.Service.SyncApplied(draft, E2eInventory(g));
    var baseline = Path.Combine(g.Service.Originals.Directory, "baseline.json");
    var record = System.Text.Json.Nodes.JsonNode.Parse(File.ReadAllText(baseline))!;
    record["current"]!["appVersion"] = "0.6.6-preview";
    AtomicFile.WriteText(baseline, record.ToJsonString(JsonData.Options));
    var old = LiveEntry(g, LiveSettings.QuadFile);
    var waits = WhileDcsRuns(g, () => g.Service.ApplyLive(draft with { QuadHideFocusEdge = false, QuadSharpening = 0.45 }, E2eInventory(g)));
    Require(waits.Waiting.Contains("quadHideFocusEdge") && !waits.Applied.Contains("quadHideFocusEdge") && Hashing.FileSha256(old.Path) == old.InstalledSha256, waits.Message);
    Require(!LiveSettings.AvailableFields(g.Service.ReadAppliedProfile()!.Profile, g.Service.ReadAppliedProfile()!.Journal).Contains("quadHideFocusEdge"), "no Live tag");

    // With Soft focus edge on, Hide the focus edge also switches dcsvr_edge_match, which Quad Views reads only at start:
    // the switch then waits for the next launch and the Quad Views file is left as it is (default profiles have it off).
    var h = E2e("live-07-edge-match"); var soft = draft with { QuadEdgeMatch = true }; h.Service.SyncApplied(soft, E2eInventory(h));
    var softEntry = LiveEntry(h, LiveSettings.QuadFile);
    var softApplied = h.Service.ReadAppliedProfile()!;
    Require(!LiveSettings.AvailableFields(softApplied.Profile, softApplied.Journal).Contains("quadHideFocusEdge")
        && LiveSettings.AvailableFields(softApplied.Profile with { QuadEdgeMatch = false }, softApplied.Journal).Contains("quadHideFocusEdge"), "no Live tag with Soft focus edge on, Live without it");
    var softOff = WhileDcsRuns(h, () => h.Service.ApplyLive(soft with { QuadHideFocusEdge = false }, E2eInventory(h)));
    Require(softOff.Written.Count == 0 && softOff.Applied.Count == 0 && softOff.Waiting.SequenceEqual(["quadHideFocusEdge"]) && Hashing.FileSha256(softEntry.Path) == softEntry.InstalledSha256, softOff.Message);
    Require(QuadEdgeLine(ConfigurationWriters.QuadViews(soft)) == "0.6" && QuadEdgeLine(ConfigurationWriters.QuadViews(soft with { QuadHideFocusEdge = false })) == "0", "the launch then writes edge match off");
    static string? QuadEdgeLine(string text) => text.Split('\n').Select(l => l.Trim()).FirstOrDefault(l => l.StartsWith("dcsvr_edge_match=", StringComparison.Ordinal))?.Split('=')[1];
});
Test("Live phase 2: Cheeky's DLSS 5 tuning is written live into its own INI, its saves tolerated, a dropped value written once more", () =>
{
    var f = E2e("live-cheeky"); var draft = LiveCheekyDraft(); var inventory = E2eInventory(f);
    f.Service.SyncApplied(draft, inventory);
    var ini = LiveEntry(f, LiveSettings.NeuralFile).Path;
    // Cheeky saves its INI itself: its own learned calibration, float formatting. The file is still the profile's.
    void CheekySaves(Func<string, string> change) => File.WriteAllText(ini, change(File.ReadAllText(ini)), new UTF8Encoding(false));
    CheekySaves(t => t.Replace("NrColorStrength=" + IniFile.Parse(t)["CheekyFoveatedDLSS.NrColorStrength"], "NrColorStrength=" + (draft.NeuralColorStrength + 1e-9).ToString("R", System.Globalization.CultureInfo.InvariantCulture)) + "EyeCalibrationLearnedYaw=0.0123\n");
    Require(Hashing.FileSha256(ini) != LiveEntry(f, LiveSettings.NeuralFile).InstalledSha256, "Cheeky's save changed the bytes");
    var first = WhileDcsRuns(f, () => f.Service.ApplyLive(draft with { NeuralIntensity = 0.42, NeuralStyle = NeuralStyle.Cinematic, NeuralPaperWhiteScale = 1.1 }, inventory));
    Require(first.Written.SequenceEqual([ini]) && first.Applied.Order().SequenceEqual(new[] { "neuralIntensity", "neuralPaperWhiteScale", "neuralStyle" }) && first.Rechecks is { Count: 1 }, first.Message);
    var check = first.Rechecks![0];
    var values = IniFile.Parse(File.ReadAllText(ini));
    Require(values["CheekyFoveatedDLSS.NrIntensity"] == "0.42" && values["CheekyFoveatedDLSS.NrStyle"] == "2" && values["CheekyFoveatedDLSS.EyeCalibrationLearnedYaw"] == "0.0123", "only the changed keys, Cheeky's own kept");
    Require(check.Values.Keys.Order(StringComparer.OrdinalIgnoreCase).SequenceEqual(new[] { "CheekyFoveatedDLSS.NrIntensity", "CheekyFoveatedDLSS.NrPaperWhiteScale", "CheekyFoveatedDLSS.NrStyle" }), string.Join(",", check.Values.Keys));
    Require(LiveEntry(f, LiveSettings.NeuralFile).IniValues!["CheekyFoveatedDLSS.NrIntensity"] == "0.42" && !LiveEntry(f, LiveSettings.NeuralFile).IniValues!.ContainsKey("CheekyFoveatedDLSS.EyeCalibrationLearnedYaw"), "the record owns only DCS Control's values");
    // 1.5 s later (no real wait here): the values are there; Cheeky's later save is taken as the file's new bytes.
    CheekySaves(t => t.Replace("\n", "\r\n"));
    Require(f.Service.RecheckLiveAsync(first.Rechecks, _ => Task.CompletedTask).GetAwaiter().GetResult().SequenceEqual([LiveRecheckOutcome.Kept]) && LiveEntry(f, LiveSettings.NeuralFile).InstalledSha256 == Hashing.FileSha256(ini), "kept, record follows the file");
    // A save of Cheeky's that raced the write drops a value: written once more, then kept.
    var second = WhileDcsRuns(f, () => f.Service.ApplyLive(draft with { NeuralIntensity = 0.5, NeuralStyle = NeuralStyle.Cinematic, NeuralPaperWhiteScale = 1.1 }, inventory));
    CheekySaves(t => t.Replace("NrIntensity=0.5", "NrIntensity=0.42"));
    var delays = 0;
    Require(f.Service.RecheckLiveAsync(second.Rechecks, _ => { delays++; return Task.CompletedTask; }).GetAwaiter().GetResult().SequenceEqual([LiveRecheckOutcome.Rewritten]) && delays == 2
        && IniFile.Parse(File.ReadAllText(ini))["CheekyFoveatedDLSS.NrIntensity"] == "0.5" && IniFile.Parse(File.ReadAllText(ini))["CheekyFoveatedDLSS.EyeCalibrationLearnedYaw"] == "0.0123", "written once more");
    // Dropped again after the rewrite: left to the next launch, never a loop; the record follows the file.
    var third = WhileDcsRuns(f, () => f.Service.ApplyLive(draft with { NeuralIntensity = 0.6, NeuralStyle = NeuralStyle.Cinematic, NeuralPaperWhiteScale = 1.1 }, inventory));
    var rounds = 0;
    var lost = f.Service.RecheckLiveAsync(third.Rechecks, _ => { if (rounds++ < 2) CheekySaves(t => t.Replace("NrIntensity=0.6", "NrIntensity=0.5")); return Task.CompletedTask; }).GetAwaiter().GetResult();
    Require(lost.SequenceEqual([LiveRecheckOutcome.Lost]) && IniFile.Parse(File.ReadAllText(ini))["CheekyFoveatedDLSS.NrIntensity"] == "0.5" && LiveEntry(f, LiveSettings.NeuralFile).InstalledSha256 == Hashing.FileSha256(ini), string.Join(",", lost));
    // An older check after a newer write never puts its values back.
    Require(f.Service.RecheckLive(first.Rechecks![0]) == LiveRecheckOutcome.Superseded && IniFile.Parse(File.ReadAllText(ini))["CheekyFoveatedDLSS.NrIntensity"] == "0.5", "superseded");
    // A value changed in Cheeky's own overlay (an owned value that is not DCS Control's any more): the file waits.
    CheekySaves(t => t.Replace("NrIntensity=0.5", "NrIntensity=0.9"));
    var overlay = WhileDcsRuns(f, () => f.Service.ApplyLive(draft with { NeuralIntensity = 0.7 }, inventory));
    Require(overlay.Written.Count == 0 && overlay.Waiting.Contains("neuralIntensity") && IniFile.Parse(File.ReadAllText(ini))["CheekyFoveatedDLSS.NrIntensity"] == "0.9", overlay.Message);
    CheekySaves(t => t.Replace("NrIntensity=0.9", "NrIntensity=0.6"));
    // Start-only keys (the focus size here) wait, with the whole file.
    var size = WhileDcsRuns(f, () => f.Service.ApplyLive(draft with { NeuralIntensity = 0.7, FoveaWidth = draft.FoveaWidth - 0.05 }, inventory));
    Require(!size.Written.Contains(ini) && size.Waiting.Contains("neuralIntensity") && size.Waiting.Contains("foveaWidth"), size.Message);
    // Launch DCS afterwards applies the draft over Cheeky's saves; then nothing is left; Back to stock DCS is complete.
    var edited = draft with { NeuralIntensity = 0.7 };
    Require(f.Service.SyncApplied(edited, inventory).Kind == LaunchSyncKind.Applied && f.Service.SyncApplied(edited, inventory).Kind == LaunchSyncKind.Unchanged);
    CheekySaves(t => t + "EyeCalibrationLearnedPitch=0.2\n");
    Require(f.Service.SyncApplied(edited, inventory).Kind == LaunchSyncKind.Unchanged, "Cheeky's own save is not an edit");
    Require(f.Service.RestoreOriginals().Complete && f.Service.Originals.Status() is { Count: 0, State: "clean" });
});
foreach (var (name, action) in tests)
{
    currentTest = name; var skips = skipped.Count;
    try { action(); Console.WriteLine((skipped.Count > skips ? "SKIPPED " : "PASS ") + name); }
    catch (Exception e) { failed.Add(name); Console.WriteLine("FAIL " + name + "\n" + e); }
}
// A test with a skipped part counts as skipped, not passed (it does not fail the run), and each skip is listed here
// with why, so a skip is never silent. With --require-all each one fails the run instead.
var skippedTests = skipped.Select(s => s.Test).Distinct().Where(test => !failed.Contains(test)).ToList();
if (skipped.Count > 0) Console.WriteLine(new string('!', 72));
Console.WriteLine($"{tests.Count - failed.Count - skippedTests.Count} passed, {failed.Count} failed, {skippedTests.Count} SKIPPED (not run here, not passed)" + (skipped.Count == 0 ? "." : requireAll ? " (--require-all: each skip fails this run):" : ":"));
foreach (var (test, reason) in skipped) Console.WriteLine("  SKIP " + test + ": " + reason);
if (skipped.Count > 0) Console.WriteLine(new string('!', 72));
if (requireAll) failed.AddRange(skippedTests);
var report = new { total = tests.Count, passed = tests.Count - failed.Count - (requireAll ? 0 : skippedTests.Count), failed, requireAll, durationSeconds = timer.Elapsed.TotalSeconds, fixtureDirectory = root, skipped = skipped.Select(s => new { test = s.Test, reason = s.Reason }).ToArray() };
Console.WriteLine(JsonData.Serialize(report));
// A fully passing run leaves nothing behind (each run used to add a fixture folder); a failing one keeps it to look at.
if (failed.Count == 0) try { Directory.Delete(root, true); } catch (Exception e) when (e is IOException or UnauthorizedAccessException) { }
else AtomicFile.WriteText(Path.Combine(root, "result.json"), JsonData.Serialize(report));
return failed.Count == 0 ? 0 : 1;
