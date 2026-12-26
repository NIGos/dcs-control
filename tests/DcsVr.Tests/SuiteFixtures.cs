using System.Text;
using DcsVr.Core;

namespace DcsVr.Tests;

/// <summary>What the test files share: helpers used by more than one of them.</summary>
static partial class Suite
{
    internal const string Lua = "-- preserve comment\r\noptions = { VR = {enable=false, openxr_quadView = true}, graphics = { Upscaling = \"DLSS\", maxFPS=89, }, [\"other\"] = { [1]=\"a\", }, }";
    // ---- Original files: back up once, overwrite afterwards, Back to stock DCS puts everything back ----------------------
    internal static ApplyPlan Plan(string profile, params FileMutation[] files) => new(profile, profile, files, new Dictionary<string, string>(), "fixture");
    internal static FileMutation Write(string path, string content, string? root = null, IReadOnlyList<string>? logs = null) =>
        new(path, File.Exists(path) ? Hashing.FileSha256(path) : null, Encoding.UTF8.GetBytes(content), "test", RuntimeLogs: logs, Root: root);
    // A Pimax server log: the camera's line, the panel's line at its start, then one compositor report a second, the last at
    // `now`. HeadsetRefresh.Clock is set to `age` seconds after it. One folder per rate: the folder is part of Detect's 3 s cache.
    // A new file each time, as each start of the Pimax server writes: what was read of a log is remembered.
    internal static void PimaxLog(string folder, double? panel, double[] rates, int age = 0, int missed = 0)
    {
        if (Directory.Exists(folder)) Directory.Delete(folder, true);
        Directory.CreateDirectory(folder);
        var now = new DateTime(2026, 12, 16, 15, 30, 0);
        string At(int back) => "[" + now.AddSeconds(-back).ToString("yy-MM-dd HH:mm:ss.fff", System.Globalization.CultureInfo.InvariantCulture) + "][35444][info][PSRV] ";
        var text = At(rates.Length + 1) + "w:1280,h:832,refresh_rate:60.000000,sub_type:YUY2\n";
        if (panel is { } hz) text += At(rates.Length + 1) + string.Create(System.Globalization.CultureInfo.InvariantCulture, $"eyeSize h: 4814 eyeSize w: 5200 refresh_rate:{hz:0.000000} driver_value: 4505.897125\n");
        text += new string('x', 300 * 1024) + "\n";
        for (var i = 0; i < rates.Length; i++) text += At(rates.Length - 1 - i) + string.Create(System.Globalization.CultureInfo.InvariantCulture, $"0 Normal rendering fps:(a:45.1,c:{rates[i]:0.000000}) Missed:(a:0,c:{(rates[i] < 20 ? missed : 0)},bl:0)\n");
        File.WriteAllText(Path.Combine(folder, "pvr_srv_log_" + Guid.NewGuid().ToString("N") + ".txt"), text);
        HeadsetRefresh.Clock = () => now.AddSeconds(age);
    }
    internal static double[] SteadyHz(double hz, int n = 15) => Enumerable.Repeat(hz, n).ToArray();
    /// <summary>The page's own code as one text: the scripts index.html loads, in its order, without the catalogue, the
    /// layout, the guided setup and the snow (which tests read by name).</summary>
    internal static string PageScript()
    {
        var ui = Path.Combine(workspace, "src/DcsVr.App/ui"); var html = File.ReadAllText(Path.Combine(ui, "index.html"));
        var files = System.Text.RegularExpressions.Regex.Matches(html, "<script src=\"([^\"]+)\" defer>").Select(m => m.Groups[1].Value).Except(["catalog.js", "layout.js", "setup.js", "snow.js"]).ToArray();
        Require(files.Length > 0 && files[^1] == "app.js", "index.html loads app.js after the page's other scripts");
        return string.Join("\n", files.Select(f => File.ReadAllText(Path.Combine(ui, f))));
    }
    /// <summary>The source of one class as one text, over its partial files: Name.cs, then Name.*.cs in name order.</summary>
    internal static string SourceOf(string project, string name)
    {
        var folder = Path.Combine(workspace, "src", project);
        return string.Join("\n", Directory.GetFiles(folder, name + ".*.cs").Order(StringComparer.Ordinal).Prepend(Path.Combine(folder, name + ".cs")).Select(File.ReadAllText));
    }
    // The page's <uses-rules> regions as one text (what the page's pure rules are made of; the twin test above evaluates the same regions).
    internal static string UsesRulesRegions(string app) => string.Join("\n", System.Text.RegularExpressions.Regex.Matches(app, @"// <uses-rules>\r?\n([\s\S]*?)// </uses-rules>").Select(m => m.Groups[1].Value));
    internal static string ReleaseFixture(string name, string version, string content)
    {
        var source = Path.Combine(root, "app-sources/" + name);
        Directory.CreateDirectory(source); AtomicFile.WriteText(Path.Combine(source, "app.bin"), content); AtomicFile.WriteText(Path.Combine(source, "readme.txt"), "fixture");
        var files = new[] { "app.bin", "readme.txt" }.Select(f => new ReleaseFile(f, Hashing.FileSha256(Path.Combine(source, f)), new FileInfo(Path.Combine(source, f)).Length)).ToList();
        AtomicFile.WriteText(Path.Combine(source, "release-manifest.json"), JsonData.Serialize(new ReleaseManifest(1, "DcsControl", version, files))); return source;
    }
    internal static (ControlService Service, string Runtime, string Library, string Options, string Exe) LaunchFixture(string name)
    {
        var prefix = "launch-check/" + name;
        var exe = Make(prefix + "/bin/DCS.exe", "Never execute this fixture"); var options = Make(prefix + "/options.lua", Lua);
        var library = Make(prefix + "/runtime.dll", "Never load this fixture"); var runtime = Make(prefix + "/runtime.json", "{\"runtime\":{\"library_path\":\"runtime.dll\"}}");
        var service = new ControlService(root, Path.Combine(root, prefix, "state"));
        service.Apply(service.Preview(new(), new() { DcsExecutable = exe, OptionsPath = options, PimaxRuntime = runtime }));
        return (service, runtime, library, options, exe);
    }
    // Pimax Play's global.json as stored on a Crystal Super: runtime_quadviews_fine_fov_<eye>_<side> is the share left OUT of the focus.
    internal static string PimaxJson(int type, double outer, double nasal, double up, double down, double gaze = .25, double periphery = .1919, int transition = 1) =>
        "{\"piplay_quadviews_fine_type\":" + type + ",\"piplay_quadviews_quick_horizontal_gaze_fov_scale\":0.33,\"piplay_quadviews_quick_vertical_gaze_fov_scale\":0.33,"
        + "\"runtime_quadviews_horizontal_fov_scale\":0.26,\"runtime_quadviews_vertical_fov_scale\":0.37,"
        + FormattableString.Invariant($"\"runtime_quadviews_fine_fov_left_left\":{outer},\"runtime_quadviews_fine_fov_left_right\":{nasal},\"runtime_quadviews_fine_fov_left_up\":{up},\"runtime_quadviews_fine_fov_left_down\":{down},")
        + FormattableString.Invariant($"\"runtime_quadviews_fine_fov_right_left\":{nasal},\"runtime_quadviews_fine_fov_right_right\":{outer},\"runtime_quadviews_fine_fov_right_up\":{up},\"runtime_quadviews_fine_fov_right_down\":{down},")
        + FormattableString.Invariant($"\"runtime_quadviews_gaze_resolution_scale\":{gaze},\"runtime_quadviews_periphery_resolution_scale\":{periphery},\"runtime_quadviews_focus_transition_type\":{transition},\"runtime_quadviews_focus_blend_area\":0.05}}");
    internal static BoostSnapshot BoostFixture() => new(new List<BoostProcessFact>
    {
        new(100, "DCS", 50, true),
        new(50, "msedge", 1, true),      // the only msedge is an ancestor of DCS
        new(1, "explorer", 0, true),
        new(200, "pi_server", 1, false), // a service under another account -> needs administrator
        new(300, "PimaxClient", 1, true),
    }, DcsPid: 100);
    // ---- Saved DLSS 5 runtime copy ------------------------------------------------------------------------------------
    // The user-supplied NVIDIA runtime is never in the repository: tests that need a genuinely signed file use
    // DCSVR_TEST_NEURAL_PATH (as the release and WebView checks do), then the copy kept in the neutral demo folder
    // (DcsVrDemo\Downloads at the root of the system drive or of this checkout's drive: scripts/build-release.ps1 makes its
    // demo folder at the root of the checkout's drive), then the usual download folder, and skip without one. The demo
    // folder is nobody's own, so its file counts only as NVIDIA's signed x64 runtime of a supported version.
    internal static string? RealNeuralRuntime()
    {
        var demo = new[] { Path.GetPathRoot(Environment.SystemDirectory), Path.GetPathRoot(workspace) }.Where(r => !string.IsNullOrEmpty(r)).Distinct(StringComparer.OrdinalIgnoreCase)
            .Select(r => ((string?)Path.Combine(r!, "DcsVrDemo", "Downloads", "nvngx_dlssnr.dll"), true));
        return PickNeuralRuntime([(Environment.GetEnvironmentVariable("DCSVR_TEST_NEURAL_PATH"), false), .. demo,
            (Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.UserProfile), "Downloads", "DLSSNR Package", "nvngx_dlssnr.dll"), false)]);
    }
    /// <summary>The first candidate that exists; one marked Signed must also be NVIDIA's signed x64 runtime of a supported version.</summary>
    internal static string? PickNeuralRuntime(IEnumerable<(string? Path, bool Signed)> candidates)
    {
        foreach (var (candidate, signed) in candidates)
        {
            if (string.IsNullOrWhiteSpace(candidate) || !File.Exists(candidate)) continue;
            if (signed && !(NativeBinary.Inspect(candidate) is { IsX64: true, TrustedSignature: true } found && NativeBinary.IsNvidiaSigner(found.Signer) && NativeBinary.SupportsNeuralContract(found.Version))) continue;
            return Path.GetFullPath(candidate);
        }
        return null;
    }
    // --- Go back to the previous version: what was replaced, the settings copies, the earlier setup, no nag (no network) ---
    // A state folder as a version leaves it: the draft, presets and the active preset's name.
    internal static string RollbackState(string name, string draft, params (string Preset, string Text)[] presets)
    {
        var state = Path.Combine(root, "rollback", name, "state"); Directory.CreateDirectory(state);
        File.WriteAllText(Path.Combine(state, "draft.json"), draft);
        foreach (var (preset, text) in presets) { Directory.CreateDirectory(Path.Combine(state, "presets")); File.WriteAllText(Path.Combine(state, "presets", preset), text); }
        return state;
    }

    // ---- End-to-end scenarios: a whole fake PC per test (DCS install, Saved Games, OpenXR runtimes, distribution, state) ----
    // Only fixture folders under the test root are written; the guard against a running DCS compares these paths only.
    internal const string E2eLua = "options = {\n\t[\"graphics\"] = {\n\t\t[\"maxFPS\"] = 120,\n\t\t[\"sync\"] = true,\n\t\t[\"Upscaling\"] = \"TAA\",\n\t\t[\"width\"] = 2560,\n\t\t[\"height\"] = 1440,\n\t\t[\"fullScreen\"] = true,\n\t\t[\"aspect\"] = 1.7777777777778,\n\t},\n\t[\"miscellaneous\"] = {\n\t\t[\"launcher\"] = true,\n\t},\n\t[\"VR\"] = {\n\t\t[\"enable\"] = false,\n\t\t[\"openxr_quadView\"] = false,\n\t\t[\"custom_IPD_enable\"] = true,\n\t\t[\"custom_IPD\"] = 63.5,\n\t},\n}\n";
    // A minimal PE32+ image whose resource directory holds one resource: type `type`, the string name `name`, one language,
    // `data` (Binaural.PayloadHasDefaultHrtf reads the table; nothing is ever loaded).
    internal static byte[] PeWithResource(int type, string name, byte[] data)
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
    // The engine payload of a release: the generic HRTF set is a resource in it (build-release.ps1 refuses a build without),
    // and it takes BillboardPack=272 (vb_spread.h kFlatContract; PayloadFixtureBeforeFlat: a payload before it).
    internal static byte[] PayloadFixtureBeforeFlat() => PeWithResource(10, "HRTF_DEFAULT", Encoding.ASCII.GetBytes("DHRT (fixture set)"));
    internal static byte[] PayloadFixture() => [.. PayloadFixtureBeforeFlat(), .. Encoding.ASCII.GetBytes(LiveSettings.FlatPackMarker + "1")];
    internal static E2eFixture E2e(string name)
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
    internal static InventorySnapshot E2eInventory(E2eFixture f)
    {
        var lua = new LuaOptions(File.ReadAllText(f.Options)); var settings = new Dictionary<string, string>();
        foreach (var key in new[] { "VR.openxr_quadView", "VR.openxr_eyeGaze", "graphics.Upscaling", "graphics.maxFPS", "graphics.sync", "VR.custom_IPD_enable", "VR.custom_IPD" })
            if (lua.Get(key.Split('.')) is { } raw) settings[key] = raw;
        return new() { DcsExecutable = f.Exe, OptionsPath = f.Options, PimaxRuntime = f.Pimax, SteamVrRuntime = f.SteamVr, DcsSettings = settings };
    }
    // Every file (with its hash) and folder below the given folders of the fixture.
    internal static SortedDictionary<string, string> E2eTree(E2eFixture f, params string[] folders)
    {
        var tree = new SortedDictionary<string, string>(StringComparer.OrdinalIgnoreCase);
        foreach (var folder in folders.Select(x => Path.Combine(f.Base, x)).Where(Directory.Exists))
        {
            foreach (var dir in Directory.GetDirectories(folder, "*", SearchOption.AllDirectories)) tree[Path.GetRelativePath(f.Base, dir) + "\\"] = "dir";
            foreach (var file in Directory.GetFiles(folder, "*", SearchOption.AllDirectories)) tree[Path.GetRelativePath(f.Base, file)] = Hashing.FileSha256(file);
        }
        return tree;
    }
    internal static string E2eDiff(SortedDictionary<string, string> expected, SortedDictionary<string, string> actual) =>
        string.Join("; ", expected.Keys.Union(actual.Keys).Where(k => expected.GetValueOrDefault(k) != actual.GetValueOrDefault(k)).Select(k => $"{k}: {expected.GetValueOrDefault(k) ?? "absent"} -> {actual.GetValueOrDefault(k) ?? "absent"}"));
    // After an apply: the launch contract holds, every installed file is what a fresh preview of the profile plans, nothing of an
    // earlier profile is left in DCS's folders or the managed folder, and options.lua holds exactly the owned settings (the
    // settings an earlier profile owned are back to the given originals).
    internal static void E2eCheckApplied(E2eFixture f, VrProfile profile, string step, SortedDictionary<string, string> baseTree, HashSet<string> ownedEver, LuaOptions? originals = null)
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
    internal static void E2eCheckClean(E2eFixture f, string step)
    {
        Require(f.Service.Originals.Status() is { State: "clean", Count: 0, Current: null }, step + ": originals still recorded");
        var leftovers = Directory.GetFiles(f.Service.Originals.Directory).Where(p => Path.GetExtension(p) is ".original" or ".replaced").ToArray();
        Require(leftovers.Length == 0, step + ": backups left: " + string.Join(", ", leftovers));
        var managed = f.Service.ManagedRoot;
        var left = Directory.Exists(managed) ? Directory.GetFileSystemEntries(managed, "*", SearchOption.AllDirectories) : [];
        Require(left.Length == 0, step + ": left in the managed folder: " + string.Join(", ", left));
    }
    // ---- 3D headphone audio (docs/BINAURAL_AUDIO.md) ------------------------------------------------------------------
    internal static VrProfile AudioOn(VrProfile? p = null) => (p ?? new VrProfile()) with { BinauralAudio = true };
    // ---- Live mode: settings the engine module and the pupil shift layer re-read in flight, written while DCS runs ----------
    internal static VrProfile LiveDraft() => ProfileValidation.ResolveFeatures(new VrProfile
    {
        // Developer options: these tests switch Diagnostic hooks and Turbo, which load at their safe values without it.
        DeveloperOptions = true, Id = "e2e-live", Name = "Live", QuadViews = QuadProvider.QuadViewsFoveated, Gaze = GazeMode.EyeTracked, EngineOptimizations = true, DepthBoost = true,
        ColorMode = ColorMode.Fix, FoveaSource = FoveaSource.Profile, RefreshFromHeadset = false, FpsLimit = FpsLimitMode.Custom, RenderedFpsCap = 45
    });
    // Runs with a DCS "running" from the fixture's install: Live mode never needs DCS closed.
    internal static T WhileDcsRuns<T>(E2eFixture f, Func<T> step)
    {
        var previous = DcsProcess.Provider; DcsProcess.Provider = () => [new(4242, f.Exe)];
        try { return step(); } finally { DcsProcess.Provider = previous; }
    }
    internal static JournalEntry LiveEntry(E2eFixture f, string name) => f.Service.Originals.ReadCurrent()!.Entries.Single(e => Path.GetFileName(e.Path).Equals(name, StringComparison.OrdinalIgnoreCase));
    // The app tells Cheeky's builds apart by their bytes: the release's runtime (the fixture as it is) reads its INI at start
    // only, DCS Control's own ("DCS Control live reload") while DCS runs. Before SyncApplied.
    internal static void CheekyRuntime(E2eFixture f, string says)
    {
        foreach (var runtime in Directory.GetFiles(f.Base, "CheekyFoveatedDLSSRuntime.dll", SearchOption.AllDirectories).Where(p => p.Contains("components")))
            { File.WriteAllText(runtime, "MZ runtime (fixture) " + says); AtomicFile.WriteText(runtime + ".sha256", Hashing.FileSha256(runtime)); }
    }
    internal static string CheekyReloads() => "DCS Control live reload: applied %s";
    internal static VrProfile LiveCheekyDraft() => ProfileValidation.ResolveFeatures(new VrProfile
    {
        Id = "e2e-live-cheeky", Name = "Live Cheeky", QuadViews = QuadProvider.None, FoveatedDlss = true, FrameGen = FrameGeneration.Nvidia,
        FoveaSource = FoveaSource.Profile, RefreshFromHeadset = false, FpsLimit = FpsLimitMode.Custom, RenderedFpsCap = 45
    });
}
