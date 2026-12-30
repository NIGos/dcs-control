using System.Diagnostics;
using System.Text;
using DcsVr.Core;

namespace DcsVr.Tests;

/// <summary>The page's scripts and texts, read as files or run in Node.</summary>
static class InterfaceTests
{
    public static void Register()
    {
        Test("Compare: every setting with pictures has both in the app, whole (git once took a byte out of three of them)", () =>
        {
            var ui = Path.Combine(workspace, "src/DcsVr.App/ui");
            var named = System.Text.RegularExpressions.Regex.Matches(File.ReadAllText(Path.Combine(ui, "catalog.js")), @"compare:\{pictures:'([a-z-]+)'").Select(m => m.Groups[1].Value).ToArray();
            var expected = named.SelectMany(n => new[] { n + "-off.webp", n + "-on.webp" }).Order().ToArray();
            Require(named.Length >= 2 && Directory.GetFiles(Path.Combine(ui, "compare")).Select(f => Path.GetFileName(f)!).Order().SequenceEqual(expected), string.Join(", ", expected));
            foreach (var name in expected)
            {
                var bytes = File.ReadAllBytes(Path.Combine(ui, "compare", name));
                Require(Encoding.ASCII.GetString(bytes, 0, 4) == "RIFF" && Encoding.ASCII.GetString(bytes, 8, 4) == "WEBP" && BitConverter.ToUInt32(bytes, 4) + 8 == bytes.Length, name + ": the length in its header is not the file's");
            }
            Require(File.ReadAllText(Path.Combine(workspace, ".gitattributes")).Contains("*.webp binary"), "git keeps them as they are");
        });
        Test("Home's links come only from ui/links.json: https on the allowed sites, placeholders and other sites left out", () =>
        {
            Require(SupportLinks.Usable("https://ko-fi.com/nigos") == "https://ko-fi.com/nigos" && SupportLinks.Usable("https://www.youtube.com/@x") is not null && SupportLinks.Usable("https://youtu.be/abc") is not null);
            Require(SupportLinks.Usable("http://ko-fi.com/nigos") is null && SupportLinks.Usable("https://ko-fi.com.evil.example/") is null && SupportLinks.Usable("https://evilgithub.com/") is null
                && SupportLinks.Usable("https://user@github.com/") is null && SupportLinks.Usable("https://github.com:8443/") is null && SupportLinks.Usable("TODO: Patreon page") is null && SupportLinks.Usable("") is null && SupportLinks.Usable("javascript:alert(1)") is null);
            var dir = Directory.CreateDirectory(Path.Combine(root, "support-links")).FullName; var file = Path.Combine(dir, "links.json");
            File.WriteAllText(file, """{"patreon":"TODO","kofi":"https://ko-fi.com/a","github":"https://example.com/","video":{"title":"T","length":"1:00","url":"https://youtu.be/x","thumbnail":"../secret.png"},"tips":["One",7,""]}""");
            var read = SupportLinks.Read(file);
            Require(read.Urls["patreon"] is null && read.Urls["kofi"] == "https://ko-fi.com/a" && read.Urls["github"] is null && read.Video is { Title: "T", Thumbnail: null } && read.Tips.SequenceEqual(["One"]), "placeholders, other sites and a thumbnail outside the interface folder are left out");
            File.WriteAllText(file, "{ not json"); Require(SupportLinks.Read(file).Urls.Count == 0 && SupportLinks.Read(Path.Combine(dir, "missing.json")).Video is null);
            // The shipped file: every link it sets is usable, its thumbnail ships next to it, and it has tips. Placeholders are allowed
            // here (they are not shown) and listed for the release checklist.
            var ui = Path.Combine(workspace, "src/DcsVr.App/ui");
            var shipped = SupportLinks.Read(Path.Combine(ui, "links.json"));
            Require(shipped.Urls["kofi"] is not null && shipped.Urls["github"] is not null && shipped.Urls["manual"] is not null && shipped.Urls["releases"] is not null && shipped.Tips.Count >= 3, "links.json sets Ko-fi, GitHub, the manual and the release notes, with tips");
            using (var doc = System.Text.Json.JsonDocument.Parse(File.ReadAllText(Path.Combine(ui, "links.json"))))
                if (doc.RootElement.GetProperty("video").GetProperty("thumbnail").GetString() is { } thumb) Require(File.Exists(Path.Combine(ui, thumb)), "the video thumbnail ships with the interface: " + thumb);
            // Patreon is set since 2026-12-12, YouTube and the video tour since 0.8.1.
            Require(shipped.Urls["patreon"] == "https://www.patreon.com/NIG0sModding" && shipped.Urls["youtube"] == "https://www.youtube.com/@NIG0s.x" && shipped.Video is { Length: "10:22" } && SupportLinks.Url(shipped, "video") == "https://youtu.be/-GRmRwiYnNg", "Patreon, YouTube and the video tour are set");
            var unset = SupportLinks.Keys.Where(k => SupportLinks.Url(shipped, k) is null).ToArray();
            if (unset.Length > 0) Console.WriteLine("    links.json: not set yet (hidden in the app): " + string.Join(", ", unset));
        });
        Test("The user manual ships with the app: every page's ? names a section the PDF has, and an unknown one opens the cover", () =>
        {
            var ui = Path.Combine(workspace, "src/DcsVr.App/ui"); var folder = Path.Combine(ui, "manual");
            var manual = ManualPages.Read(folder) ?? throw new Exception("ui/manual is incomplete: python scripts/set-manual.py <User-Manual.pdf>");
            var pdf = File.ReadAllBytes(Path.Combine(folder, ManualPages.FileName));
            Require(pdf.AsSpan(0, 5).SequenceEqual("%PDF-"u8) && manual.Sections.Count >= 40 && manual.Sections.Values.All(p => p > 1 && p <= manual.Pages), "a PDF, with every section on one of its pages");
            var catalog = File.ReadAllText(Path.Combine(ui, "catalog.js"));
            var map = System.Text.RegularExpressions.Regex.Matches(System.Text.RegularExpressions.Regex.Match(catalog, @"const manual = \{(.*?)\};", System.Text.RegularExpressions.RegexOptions.Singleline).Groups[1].Value, @"(\w+):'([\d.]+)'").ToDictionary(m => m.Groups[1].Value, m => m.Groups[2].Value);
            foreach (System.Text.RegularExpressions.Match section in System.Text.RegularExpressions.Regex.Matches(catalog, @"\{id:'(\w+)', name:'[^']+', tabs:\[([^\]]*)\]"))
                foreach (var page in section.Groups[2].Value.Length > 0 ? section.Groups[2].Value.Split(',').Select(t => t.Trim().Trim('\'')) : [section.Groups[1].Value])
                    Require(map.TryGetValue(page, out var number) && manual.Sections.ContainsKey(number), $"the page {page} has a section in the manual");
            Require(manual.PageOf(null) == 1 && manual.PageOf("99.9") == 1 && manual.PageOf("5.4") == manual.Sections["5.4"]);
            var empty = Directory.CreateDirectory(Path.Combine(root, "no-manual")).FullName; Require(ManualPages.Read(empty) is null);
            File.WriteAllText(Path.Combine(empty, ManualPages.FileName), "x"); File.WriteAllText(Path.Combine(empty, "pages.json"), "{ not json"); Require(ManualPages.Read(empty) is null, "a damaged list counts as no manual");
        });
        // The rest of code review 2026-12-11 (Undo with an active preset, the page's own X, a refused save, a busy Live edit) is run by the interface check (ui/smoke.js).
        Test("Window: Alt+F4 and the taskbar save the last edit first, and the window always closes; Undo leaves the preset under the draft lock", () =>
        {
            // The interface check has no WebWindow, and a test opens none: these lines are all that keeps an edit made just before
            // Alt+F4 from being lost (review 2026-12-11, 02).
            var window = File.ReadAllText(Path.Combine(workspace, "src/DcsVr.App/WebWindow.cs"));
            int In(string from, params string[] lines)
            {
                var at = window.IndexOf(from, StringComparison.Ordinal); Require(at > 0, from);
                foreach (var line in lines) { var next = window.IndexOf(line, at, StringComparison.Ordinal); Require(next > at, "in this order after " + from + ": " + line); at = next; }
                return at;
            }
            In("Closing += (_, e) =>", "if (_closeFlushing || _browser.Core is not { } core) return;", "e.Cancel = true;", "_closeFlushing = true;", "_ = FlushThenClose(core);", "Closed += (_, _) =>");
            In("private async Task FlushThenClose(CoreWebView2 core)", "if (core.IsSuspended) core.Resume();", "window.dcsUi.closeAfterFlush()", "WaitAsync(TimeSpan.FromMilliseconds(2500))", "if (asked) await Task.Delay(2500);", "if (_closed) return;", "        Close();");
            Require(PageScript().Contains("Object.assign(window.dcsUi, {closeAfterFlush", StringComparison.Ordinal), "the page offers what the window asks for");
            // Two saves at once would otherwise write the draft of one and the active preset of the other (05).
            var bridge = SourceOf("DcsVr.App", "WebBridge");
            var save = bridge.IndexOf("if (detach) presets.SetActive(null); preset = Drafts.SaveEdit(presets, _presetHeld, draft,", StringComparison.Ordinal);
            Require(save > 0 && bridge.LastIndexOf("lock (_draftLock)", save, StringComparison.Ordinal) > bridge.LastIndexOf("private string? SaveDraftRequest", save, StringComparison.Ordinal), "saveDraft detaches the active preset under _draftLock");
        });
        Test("Pupil shift: the restarted gaze sampler starts empty", () =>
        {
            var layer = File.ReadAllText(Path.Combine(workspace, "native/pupil_shift/pupil_shift_layer.cpp"));
            var reset = layer.IndexOf("latest = {}; latest_queried = false;", StringComparison.Ordinal);
            Require(reset > 0 && reset < layer.IndexOf("poll_thread = CreateThread(nullptr, 0, poll_main", StringComparison.Ordinal) && reset > layer.IndexOf("void poll_ensure(bool want, unsigned hz)", StringComparison.Ordinal), "poll_ensure clears latest before CreateThread");
        });
        Test("Round 8 review: Ko-fi opens from links.json only; the video memory census logs an error's type and HResult, never its message", () =>
        {
            var bridge = SourceOf("DcsVr.App", "WebBridge");
            // 10: one source for Ko-fi (the Support menu and the "Support" buttons open the same address).
            Require(!bridge.Contains("ko-fi.com", StringComparison.OrdinalIgnoreCase) && bridge.Contains("SupportLinks.Url(Links(), \"kofi\")", StringComparison.Ordinal), "supportOpen goes through SupportLinks");
            // 16: a process name or path in the exception's message stays out of app.log.
            Require(!bridge.Contains("AppLog.Error(\"Video memory census\"", StringComparison.Ordinal) && bridge.Contains("\"Video memory census: \" + Diagnostics.ErrorKind(e)", StringComparison.Ordinal), "census errors logged by kind");
            var error = new System.ComponentModel.Win32Exception(5, @"Access denied: C:\Users\someone\secret.exe");
            Require(Diagnostics.ErrorKind(error) == "Win32Exception 0x" + error.HResult.ToString("X8") && !Diagnostics.ErrorKind(error).Contains("someone", StringComparison.Ordinal), Diagnostics.ErrorKind(error));
            Require(Diagnostics.ErrorKind(new IOException("x", unchecked((int)0x80070020))) == "IOException 0x80070020");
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
                // GitHub #68/#71: a joystick button as the panel's key; Native, with and without Only when needed, on a monitor, without frame generation.
                new() { HeadsetPanel = true, DiagnosticOverlayKey = "joy:044F:0402:5" }, new() { HeadsetPanel = true, DiagnosticOverlayKey = "joy:044F:0402:33" },
                new() { FrameGen = FrameGeneration.Nvidia, FrameGenFactor = VrProfile.FrameGenNative }, new() { FrameGen = FrameGeneration.Nvidia, FrameGenFactor = VrProfile.FrameGenNative, FrameGenAdaptiveCadence = false },
                new() { FrameGen = FrameGeneration.Nvidia, FrameGenFactor = VrProfile.FrameGenNative, Desktop = true }, new() { FrameGenFactor = VrProfile.FrameGenNative },
                new() { FrameGen = FrameGeneration.Nvidia, FrameGenModeKey = "120:6" }, new() { FrameGen = FrameGeneration.Nvidia, FrameGenModeKey = "joy:044F:0402:2" }, new() { FrameGen = FrameGeneration.Nvidia, FrameGenModeKey = "0:0" },
                new() { FrameGenModeKey = "120:6" }, new() { FrameGen = FrameGeneration.Nvidia, FrameGenModeKey = "joy:44F:0402:2" },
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
                // DLSS improvements and its parts: the switch, Engine Optimizations, VR; each part on its own.
                new() { DlssImprovements = true, DlssAutoExposure = true, EngineOptimizations = true }, new() { DlssImprovements = true, DlssAutoExposure = true },
                new() { DlssImprovements = true, DlssAutoExposure = true, EngineOptimizations = true, Desktop = true }, new() { DlssAutoExposure = true, EngineOptimizations = true },
                new() { DlssImprovements = true, EngineOptimizations = true, DlssEdgeRepair = false, DlssLightMotion = false, DlssEdgeRepairGlass = false },
                new() { DlssImprovements = true, EngineOptimizations = true, DlssEdgeRepair = false, DlssLightMotion = false, DlssEdgeRepairEffects = false, DlssEdgeRepairGlass = false },
                // The frame generation Fine-tune options: off while Canopy frame and aircraft trails runs, unless Developer options.
                new() { FrameGen = FrameGeneration.Nvidia, DlssImprovements = true, EngineOptimizations = true }, new() { FrameGen = FrameGeneration.Nvidia, DlssImprovements = true, EngineOptimizations = true, DeveloperOptions = true },
                new() { FrameGen = FrameGeneration.Nvidia, DlssImprovements = true, EngineOptimizations = true, DlssEdgeRepair = false }, new() { FrameGen = FrameGeneration.Nvidia, DlssImprovements = true, EngineOptimizations = true, Desktop = true },
                // HUD fix: with Sharp HUD and Foveated frame generation, not with FidelityFX or on a monitor.
                new() { FrameGen = FrameGeneration.Nvidia, FrameGenHudFix = true, FrameGenHudSymbology = true }, new() { FrameGen = FrameGeneration.FidelityFx, FrameGenHudFix = true },
                eye with { FrameGen = FrameGeneration.Nvidia, FrameGenFoveated = true, FrameGenHudFix = true }, new() { FrameGen = FrameGeneration.Nvidia, FrameGenHudFix = true, Desktop = true },
                // 3D headphone audio: the layer for the head pose in VR only, with Follow the head on; on a monitor too.
                new() { BinauralAudio = true }, new() { BinauralAudio = true, Desktop = true }, new() { BinauralAudio = true, BinauralLateHeadTracking = false }, new() { BinauralLateHeadTracking = true },
                eye with { BinauralAudio = true, PupilShift = true }, new() { BinauralAudio = true, Runtime = RuntimeKind.VirtualDesktop, QuadViews = QuadProvider.None },
                // 0.7.4: DLSS improvements and the presets without Engine Optimizations and on a monitor, the Focus DLSS preset on its
                // own (not while Cheeky upscales the focus), the CPU optimizations alone, the layer's own gaze and foveated frame
                // generation on the Sboys route.
                new() { DlssImprovements = true }, new() { DlssImprovements = true, Desktop = true }, new() { DlssImprovements = true, Desktop = true, DlssEdgeRepair = false, DlssLightMotion = false },
                new() { QuadViews = QuadProvider.QuadViewsFoveated, PeripheryDlssPreset = PeripheryDlssPreset.E }, new() { QuadViews = QuadProvider.QuadViewsFoveated, FocusDlssPreset = 11 },
                new() { QuadViews = QuadProvider.QuadViewsFoveated, FocusDlssPreset = 13, Desktop = true }, new() { QuadViews = QuadProvider.PimaxNative, FocusDlssPreset = 12 },
                new() { QuadViews = QuadProvider.QuadViewsFoveated, FocusDlssPreset = 11, NeuralRendering = true, QuadFocusAdapter = true }, new() { QuadViews = QuadProvider.None, FocusDlssPreset = 5, FoveatedDlss = true },
                new() { EngineCpuOptInflate = true }, new() { EngineCpuOptSoundCull = true }, new() { EngineCpuOptSoundCull = true, BinauralAudio = true }, new() { EngineCpuOptLowPowerPacer = true, Desktop = true },
                new() { Runtime = RuntimeKind.SboysSteamVr, QuadViews = QuadProvider.None, PupilShift = true }, new() { Runtime = RuntimeKind.SboysSteamVr, QuadViews = QuadProvider.QuadViewsFoveated, Gaze = GazeMode.Fixed, GazeDof = true },
                new() { Runtime = RuntimeKind.SboysSteamVr, QuadViews = QuadProvider.QuadViewsFoveated, FrameGen = FrameGeneration.Nvidia, FrameGenFoveated = true },
                new() { Runtime = RuntimeKind.VirtualDesktop, QuadViews = QuadProvider.None, PupilShift = true },
                // A SteamVR headset and Link: fixed and eye tracked, with and without Quad Views, and each mark on another route.
                .. new Func<VrProfile, VrProfile>[] { HeadsetRoute.WithSteamVrHeadsetFocus, HeadsetRoute.WithPicoConnectFocus, HeadsetRoute.WithMetaLinkFocus }.SelectMany(with => new[] { RuntimeKind.SboysSteamVr, RuntimeKind.VirtualDesktop, RuntimeKind.Pimax }.SelectMany(kind => new[] { GazeMode.Fixed, GazeMode.EyeTracked }.SelectMany(gaze => new[] { QuadProvider.None, QuadProvider.QuadViewsFoveated, QuadProvider.PimaxNative }.Select(quad =>
                    with(new VrProfile { FrameGen = FrameGeneration.Nvidia, FrameGenFoveated = true, NeuralRendering = true, PeripheryStability = true }) with { Runtime = kind, Gaze = gaze, QuadViews = quad, QuadHeadFocus = true, PupilShift = true, GazeDof = true, DepthBoost = true })))),
                // The focus that follows the head: a Quest 3 with a fixed focus.
                new() { Runtime = RuntimeKind.VirtualDesktop, QuadViews = QuadProvider.QuadViewsFoveated, Gaze = GazeMode.Fixed, QuadHeadFocus = true }, new() { Runtime = RuntimeKind.VirtualDesktop, QuadViews = QuadProvider.QuadViewsFoveated, Gaze = GazeMode.Fixed, QuadHeadFocus = true, QuestPro = true }, new() { Runtime = RuntimeKind.VirtualDesktop, QuadViews = QuadProvider.QuadViewsFoveated, Gaze = GazeMode.Fixed, QuadHeadFocus = true, Desktop = true },
            ];
            var dir = PathPolicy.UnderRoot(root, "uses-rules"); Directory.CreateDirectory(dir);
            var profiles = Path.Combine(dir, "profiles.json"); File.WriteAllText(profiles, "[" + string.Join(",", table.Select(p => JsonData.ProfileNode(p).ToJsonString())) + "]"); // as the bridge sends them (every key)
            var harness = Path.Combine(dir, "harness.js");
            File.WriteAllText(harness, """
                const fs = require('fs'), vm = require('vm');
                const [, , appPath, profilesPath, catalogPath] = process.argv;
                const regions = [...fs.readFileSync(appPath, 'utf8').matchAll(/\/\/ <uses-rules>\r?\n([\s\S]*?)\/\/ <\/uses-rules>/g)].map(m => m[1]);
                if (regions.length === 0) throw new Error('No <uses-rules> region on the page');
                const profiles = JSON.parse(fs.readFileSync(profilesPath, 'utf8'));
                // The page's catalog as the app sets it (WebHost.CatalogScript): the parts of DLSS improvements.
                const window = {}; vm.runInNewContext(fs.readFileSync(catalogPath, 'utf8'), {window});
                const result = vm.runInNewContext(regions.join('\n') + `
                ;profiles.map(p0 => {
                  const p = JSON.parse(JSON.stringify(p0)), r = resolveFeatures(JSON.parse(JSON.stringify(p0)));
                  return {eyeTrackedVr:eyeTrackedVr(p), layerOwnGaze:layerOwnGaze(p), layerGaze:layerGaze(p), usesPupilShift:usesPupilShift(p), usesDepthBoost:usesDepthBoost(p), usesPerceptionLayer:Boolean(usesPerceptionLayer(p)),
                    usesColorKey:usesColorKey(p), colorOn:Boolean(colorOn(p)), usesGazeDof:usesGazeDof(p), gVisionOn:gVisionOn(p), usesVisualRealism:Boolean(usesVisualRealism(p)),
                    usesGazePublish:Boolean(usesGazePublish(p)), usesPeripheryDlssPreset:usesPeripheryDlssPreset(p), foveatedSr:foveatedSr(p), dlss:featureState(p).dlss, stereoCheeky:stereoCheeky(p), quad:Boolean(quad(p)),
                    nativeAllowed:Boolean(nativeAllowed(p)), depthMax:depthMax(p), usesAdaptiveCadence:usesAdaptiveCadence(p), capDivider:capDivider(p), resolvedFoveatedDlss:Boolean(r.foveatedDlss), resolvedQuadViews:r.quadViews, resolvedQuadFocusAdapter:r.quadFocusAdapter,
                    usesFoveatedFg:usesFoveatedFg(p), usesHudSymbology:usesHudSymbology(p), usesHeadsetPanel:usesHeadsetPanel(p), usesPeripheryStability:usesPeripheryStability(p), usesFarDepth:usesFarDepth(p), usesEvenLights:usesEvenLights(p), usesHeadFocus:usesHeadFocus(p), usesRecordersEmulatedLists:usesRecordersEmulatedLists(p),
                    usesBinauralAudio:usesBinauralAudio(p), usesHeadPosePublish:usesHeadPosePublish(p), usesFgModeKey:usesFgModeKey(p), startsNative:startsNative(p), hudFixCan:hudFixCan(p),
                    usesDlssImprovements:usesDlssImprovements(p), usesAnyDlssImprovement:usesAnyDlssImprovement(p), usesFrameGenFineTune:usesFrameGenFineTune(p), dlssParts:Object.fromEntries(DLSS_PARTS.map(k => [k, usesDlssPart(p, k)])),
                    usesQuadFocus:usesQuadFocus(p), usesFocusDlssPreset:usesFocusDlssPreset(p), usesDlssViewPresets:Boolean(usesDlssViewPresets(p)), usesCpuOpt:usesCpuOpt(p)};
                })`, {profiles, window});
                // The slider values of Pimax Play, 1 to 100, through each conversion.
                const pimax = vm.runInNewContext(regions.join('\n') + `
                ;Array.from({length:100}, (_, i) => i + 1).map(v => ({quickFromShare:PIMAX.quickFromShare(v / 100), shareFromQuick:PIMAX.shareFromQuick(v), centerFromDensity:PIMAX.centerFromDensity(v / 50),
                  densityFromCenter:PIMAX.densityFromCenter(v * 2), peripheralPercent:PIMAX.peripheralPercent(PIMAX.peripheryFromPercent(v)), peripheryFromPercent:PIMAX.peripheryFromPercent(v),
                  offsetFromStored:PIMAX.offsetFromStored((v * 2 - 101) / 200), storedFromOffset:PIMAX.storedFromOffset(v * 2 - 101)}))`, {});
                // The constants the page keeps next to the rules: Quest 3 focus and refresh rates, Cheeky's floor, the focus fields' bounds.
                const constants = vm.runInNewContext(regions.join('\n') + `
                ;({quest3Focus:QUEST3_FOCUS, quest3Refresh:QUEST3_REFRESH, questProFocus:QUESTPRO_FOCUS, questProRefresh:QUESTPRO_REFRESH, routeFocus:ROUTE_FOCUS, cheekyMin:CHEEKY_MIN, ranges:FOCUS_RANGES, nearest:Array.from({length:121}, (_, i) => [40 + i, questRefresh(40 + i)]),
                  // The rules other tests run in Node (the Engine page's Home line, Quad Views off, low-power pacing) are in the regions, so they evaluate here too.
                  kinds:[typeof amdCpu, typeof lowPowerPacerEditable, typeof engineSummary, typeof quadOffSummary, typeof engineRuns, typeof ENGINE_PARTS, typeof GPU_SAVINGS]})`, {});
                process.stdout.write(JSON.stringify({result, pimax, constants}));
                """);
            ProcessStartInfo start = new("node") { UseShellExecute = false, RedirectStandardOutput = true, RedirectStandardError = true, CreateNoWindow = true };
            var catalog = Path.Combine(dir, "catalog.js"); File.WriteAllText(catalog, PageCatalog.Script);
            var script = Path.Combine(dir, "page-script.js"); File.WriteAllText(script, PageScript());
            foreach (var argument in new[] { harness, script, profiles, catalog }) start.ArgumentList.Add(argument);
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
                    ["usesFoveatedFg"] = p.UsesFoveatedFrameGen, ["usesHudSymbology"] = p.UsesHudSymbology, ["usesHeadsetPanel"] = p.UsesHeadsetPanel, ["usesPeripheryStability"] = p.UsesPeripheryStability, ["usesFarDepth"] = p.UsesFarDepth, ["usesEvenLights"] = p.UsesEvenLights, ["usesHeadFocus"] = p.UsesHeadFocus,
                    ["usesRecordersEmulatedLists"] = p.UsesRecordersEmulatedLists, ["usesBinauralAudio"] = p.UsesBinauralAudio, ["usesHeadPosePublish"] = p.UsesHeadPosePublish,
                    ["usesFgModeKey"] = p.UsesFrameGenModeKey, ["startsNative"] = p.StartsNative, ["hudFixCan"] = p.HudFixCan,
                    ["usesDlssImprovements"] = p.UsesDlssImprovements, ["usesAnyDlssImprovement"] = p.UsesAnyDlssImprovement, ["usesFrameGenFineTune"] = p.UsesFrameGenFineTune,
                    ["usesQuadFocus"] = p.UsesQuadFocus, ["usesFocusDlssPreset"] = p.UsesFocusDlssPreset, ["usesDlssViewPresets"] = p.UsesDlssViewPresets, ["usesCpuOpt"] = p.UsesCpuOpt,
                };
                // Each part of DLSS improvements (the page's usesDlssPart over DlssParts.All) against its VrProfile.Uses* property.
                var partUses = new Dictionary<string, bool> { ["dlssEdgeRepair"] = p.UsesDlssEdgeRepair, ["dlssLightMotion"] = p.UsesDlssLightMotion,
                    ["dlssEdgeRepairEffects"] = p.UsesDlssEdgeRepairEffects, ["dlssEdgeRepairGlass"] = p.UsesDlssEdgeRepairGlass, ["dlssAutoExposure"] = p.UsesDlssAutoExposure };
                Require(partUses.Count == DlssParts.All.Count && DlssParts.All.All(x => partUses.ContainsKey(x.Json)), "every part has its Uses* property here");
                foreach (var part in DlssParts.All)
                {
                    var uses = partUses[part.Json];
                    Require(uses == (part.Get(p) && p.UsesDlssImprovements), part.Json + ": Uses* is its switch and the master's");
                    if (!rows[i].TryGetProperty("dlssParts", out var uiParts) || !uiParts.TryGetProperty(part.Json, out var actual)) mismatches.Add($"profile {i}: dlssParts.{part.Json} missing");
                    else if (actual.ValueKind != (uses ? System.Text.Json.JsonValueKind.True : System.Text.Json.JsonValueKind.False)) mismatches.Add($"profile {i}: {part.Json} UI={actual.GetRawText()} C#={uses}");
                }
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
            // The page's constants against C#: the Quest 3 focus and refresh rates, Cheeky's floor and the focus fields' bounds. A change on
            // either side alone fails here (the ranges are driven through ProfileValidation: each end passes and one step beyond it does not).
            var constants = json.RootElement.GetProperty("constants");
            var kinds = constants.GetProperty("kinds").EnumerateArray().Select(x => x.GetString()).ToArray();
            if (!kinds.SequenceEqual(["function", "function", "function", "function", "function", "object", "object"])) mismatches.Add("the Node-tested rules are not all in <uses-rules> regions: " + string.Join(",", kinds));
            // From a focus moved by hand: the position is one of the values a headset starts with.
            var moved = new VrProfile { QuadVerticalOffset = -.25, QuadHorizontalOffset = -.3 };
            var quest = JsonData.ProfileNode(HeadsetRoute.WithQuest3Focus(moved));
            var uiFocus = constants.GetProperty("quest3Focus").EnumerateObject().ToArray(); Require(uiFocus.Length == 9, "QUEST3_FOCUS keys: " + uiFocus.Length);
            foreach (var item in uiFocus)
            {
                var csValue = quest[item.Name]; var uiValue = item.Value;
                var same = csValue is null ? false : uiValue.ValueKind == System.Text.Json.JsonValueKind.String ? uiValue.GetString() == csValue.ToString() : Math.Abs(uiValue.GetDouble() - (double)csValue) < 1e-9;
                if (!same) mismatches.Add($"QUEST3_FOCUS.{item.Name}: UI={item.Value.GetRawText()} C#={csValue}");
            }
            // Every field HeadsetRoute.WithQuest3Focus changes is in the page's object (the object may not miss one).
            var csChanged = new[] { "foveaSource", "gaze", "foveaWidth", "foveaHeight", "peripheralScale", "quadFocusScale", "quadEdgeBlend", "quadVerticalOffset", "quadHorizontalOffset" };
            var csDefault = JsonData.ProfileNode(moved);
            foreach (var key in csChanged.Where(k => quest[k]?.ToJsonString() != csDefault[k]?.ToJsonString()))
                if (!constants.GetProperty("quest3Focus").TryGetProperty(key, out _)) mismatches.Add($"QUEST3_FOCUS lacks {key}, which WithQuest3Focus sets");
            var uiRates = constants.GetProperty("quest3Refresh").EnumerateArray().Select(x => x.GetDouble()).ToArray();
            var pro = JsonData.ProfileNode(HeadsetRoute.WithQuestProFocus(moved));
            foreach (var item in constants.GetProperty("questProFocus").EnumerateObject())
                if (!(item.Value.ValueKind == System.Text.Json.JsonValueKind.String ? item.Value.GetString() == pro[item.Name]?.ToString() : pro[item.Name] is { } n && Math.Abs(item.Value.GetDouble() - (double)n) < 1e-9)) mismatches.Add($"QUESTPRO_FOCUS.{item.Name}: UI={item.Value.GetRawText()} C#={pro[item.Name]}");
            // Link and a SteamVR headset start from the values C# gives them (HeadsetRoute.WithMetaLinkFocus, WithSteamVrHeadsetFocus).
            foreach (var (id, first) in new[] { ("MetaLink", HeadsetRoute.WithMetaLinkFocus(new VrProfile())), ("SteamVr", HeadsetRoute.WithSteamVrHeadsetFocus(new VrProfile())), ("Pico", HeadsetRoute.WithPicoConnectFocus(new VrProfile())) })
            {
                var given = JsonData.ProfileNode(first);
                foreach (var item in constants.GetProperty("routeFocus").GetProperty(id).EnumerateObject())
                    if (!(item.Value.ValueKind == System.Text.Json.JsonValueKind.String ? item.Value.GetString() == given[item.Name]?.ToString() : given[item.Name] is { } n && Math.Abs(item.Value.GetDouble() - (double)n) < 1e-9)) mismatches.Add($"ROUTE_FOCUS.{id}.{item.Name}: UI={item.Value.GetRawText()} C#={given[item.Name]}");
                if (constants.GetProperty("routeFocus").GetProperty(id).EnumerateObject().Count() != 9) mismatches.Add("ROUTE_FOCUS." + id + " misses a value");
            }
            if (!constants.GetProperty("questProRefresh").EnumerateArray().Select(x => x.GetDouble()).SequenceEqual(ProfileValidation.QuestProRefreshHz)) mismatches.Add("QUESTPRO_REFRESH differs from ProfileValidation.QuestProRefreshHz");
            if (!uiRates.SequenceEqual(ProfileValidation.Quest3RefreshHz)) mismatches.Add($"QUEST3_REFRESH: UI={string.Join(",", uiRates)} C#={string.Join(",", ProfileValidation.Quest3RefreshHz)}");
            foreach (var pair in constants.GetProperty("nearest").EnumerateArray())
                if (pair[1].GetDouble() != HeadsetRoute.NearestQuest3RefreshHz(pair[0].GetDouble())) mismatches.Add($"questRefresh({pair[0]}): UI={pair[1]} C#={HeadsetRoute.NearestQuest3RefreshHz(pair[0].GetDouble())}");
            bool Accepts(VrProfile candidate, string code) => !ProfileValidation.Validate(candidate with { Id = "x", Name = "x" }).Any(issue => issue.Code == code);
            var cheekyMin = constants.GetProperty("cheekyMin").GetDouble();
            var stereoCheeky = new VrProfile { QuadViews = QuadProvider.None, FoveatedDlss = true };
            if (!Accepts(stereoCheeky with { FoveatedDlssPeripheralScale = cheekyMin }, "foveated-sr-periphery") || Accepts(stereoCheeky with { FoveatedDlssPeripheralScale = cheekyMin - .01 }, "foveated-sr-periphery")) mismatches.Add($"CHEEKY_MIN={cheekyMin}: ProfileValidation's foveated-sr-periphery floor differs");
            if (cheekyMin != 0.2) mismatches.Add($"CHEEKY_MIN={cheekyMin}: Cheeky's own floor (ConfigurationWriters, 0.2) differs");
            var ranges = constants.GetProperty("ranges");
            double[] RangeOf(string name) => ranges.GetProperty(name).EnumerateArray().Select(x => x.GetDouble()).ToArray();
            var qv = new VrProfile { QuadViews = QuadProvider.QuadViewsFoveated };
            void CheckRange(string name, string code, Func<double, VrProfile> with)
            {
                var r = RangeOf(name); var (lo, hi, step) = (r[0], r[1], r[2]);
                if (!Accepts(with(lo), code)) mismatches.Add($"FOCUS_RANGES.{name}: the minimum {lo} is refused by {code}");
                if (Accepts(with(lo - step), code)) mismatches.Add($"FOCUS_RANGES.{name}: {lo - step}, one step below the minimum {lo}, is accepted by {code}");
                if (!Accepts(with(hi), code)) mismatches.Add($"FOCUS_RANGES.{name}: the maximum {hi} is refused by {code}");
                // Peripheral resolution: the field stops at 100 %, a little under where the stored 1 lands (101 %), so only the lower end is a C# limit.
                if (name == "peripheral") return;
                if (Accepts(with(hi + step), code)) mismatches.Add($"FOCUS_RANGES.{name}: {hi + step}, one step above the maximum {hi}, is accepted by {code}");
            }
            CheckRange("center", "quad-focus-scale", v => qv with { QuadFocusScale = PimaxPlayUnits.DensityFromCenter(v) });
            CheckRange("peripheral", "peripheral-scale", v => qv with { PeripheralScale = PimaxPlayUnits.PeripheryFromPercent(v) });
            // The focus width and height: the lower end is ProfileValidation's (fovea-width/-height); the upper end is the bundled Quad Views' cap of 90 %.
            var fov = RangeOf("fov");
            foreach (var (code, with) in new (string, Func<double, VrProfile>)[] { ("fovea-width", v => qv with { FoveaWidth = PimaxPlayUnits.ShareFromQuickFov(v) }), ("fovea-height", v => qv with { FoveaHeight = PimaxPlayUnits.ShareFromQuickFov(v) }) })
            {
                if (!Accepts(with(fov[0]), code) || Accepts(with(fov[0] - fov[2]), code)) mismatches.Add($"FOCUS_RANGES.fov: the minimum {fov[0]} is not ProfileValidation's {code} floor");
                if (!Accepts(with(fov[1]), "quad-coverage-cap") || Accepts(with(fov[1] + fov[2]), "quad-coverage-cap")) mismatches.Add($"FOCUS_RANGES.fov: the maximum {fov[1]} is not the bundled Quad Views' coverage cap");
            }
            Require(mismatches.Count == 0, "The page differs from C#:\n  " + string.Join("\n  ", mismatches));
        });
        Test("The headset button follows the headset software after an edit, as the checks do (Node)", () =>
        {
            var page = File.ReadAllText(Path.Combine(workspace, "src/DcsVr.App/ui/page.js")); var start = page.IndexOf("function applyChanged(r) {", StringComparison.Ordinal);
            var rule = page[start..(page.IndexOf("\n}", start, StringComparison.Ordinal) + 2)];
            const string setup = "let drawn = null, engineStatus = null; const renderAddOns = () => {}, renderFeatures = () => {}, renderEngine = () => {}, renderEdits = () => {}, updateControls = () => { drawn = state.activeRoute?.route; }; let profile, state = {activeRoute:{route:'SteamVr'}};\n";
            if (InPageRules(setup + rule, "[[{issues:[],activeRoute:{route:null}}, null], [{issues:[],activeRoute:{route:'VirtualDesktop'}}, 'VirtualDesktop'], [{issues:[]}, 'VirtualDesktop'], [{invalidated:true}, 'VirtualDesktop']].map(([reply, want]) => { applyChanged(reply); return drawn === want; })") is not { } output) { Skip("node is not on PATH"); return; }
            Require(output == "[true,true,true,true]", output);
            // The reply carries the look at this PC its checks were made with.
            Require(SourceOf("DcsVr.App", "WebBridge").Contains("issues, activeRoute = new { route = route.Id", StringComparison.Ordinal), "the reply to an edit names the route");
        });
        Test("Checks: every issue code ProfileValidation and the bridge emit has a title and a way to its fix in app.js", () =>
        {
            // Without an entry a check shows under the generic title "Profile" with no button (CHECK_INFO, checkItems).
            var source = File.ReadAllText(Path.Combine(workspace, "src/DcsVr.Core/ProfileValidation.cs")) + SourceOf("DcsVr.App", "WebBridge");
            var codes = System.Text.RegularExpressions.Regex.Matches(source, "\\b(?:Error|Range)\\(\"([a-z0-9-]+)\"|\\bnew\\(\"([a-z0-9-]+)\", IssueSeverity\\.")
                .Select(m => m.Groups[1].Success ? m.Groups[1].Value : m.Groups[2].Value).Distinct().ToList();
            var app = PageScript();
            var start = app.IndexOf("const CHECK_INFO = {", StringComparison.Ordinal);
            Require(start >= 0, "CHECK_INFO in the page's scripts");
            var block = app[start..app.IndexOf("\n};", start, StringComparison.Ordinal)];
            var known = System.Text.RegularExpressions.Regex.Matches(block, "'([a-z0-9-]+)':\\[").Select(m => m.Groups[1].Value).ToHashSet();
            // Handled outside CHECK_INFO: key conflicts (conflictInfo), app lists (APP_LIST_CHECKS) and Visual realism ranges (visualInfo).
            var handled = new[] { "hotkey-conflict", "boost-launcher", "boost-vd-stream", "boost-app-name", "boost-app-wildcard" };
            Require(codes.Count > 80, "codes found: " + codes.Count);
            var missing = codes.Where(c => !known.Contains(c) && !handled.Contains(c) && !c.StartsWith("visual-", StringComparison.Ordinal)).ToList();
            Require(missing.Count == 0, "no CHECK_INFO entry for: " + string.Join(", ", missing));
            foreach (var c in handled) Require(app.Contains("'" + c + "'", StringComparison.Ordinal), "the page handles " + c);
        });
        // An expression over the page's own rules, evaluated in Node: its JSON, or null without Node on this PC.
        static string? InPageRules(string setup, string expression)
        {
            ProcessStartInfo start = new("node") { UseShellExecute = false, RedirectStandardOutput = true, RedirectStandardError = true, CreateNoWindow = true };
            start.ArgumentList.Add("-e"); start.ArgumentList.Add(setup + "\n" + UsesRulesRegions(PageScript()) + "\nprocess.stdout.write(JSON.stringify(" + expression + "));");
            Process node;
            try { node = Process.Start(start)!; } catch (System.ComponentModel.Win32Exception e) when (e.NativeErrorCode == 2) { return null; } // not found; a command line too long fails
            using (node)
            {
                var output = node.StandardOutput.ReadToEndAsync(); var error = node.StandardError.ReadToEndAsync();
                if (!node.WaitForExit(30000)) { node.Kill(true); throw new Exception("node timed out"); }
                Require(node.ExitCode == 0, "node: " + error.Result); return output.Result;
            }
        }
        Test("Guided setup looks at a headset as often as it likes: a Pimax still gets its own focus back (Node)", () =>
        {
            var features = File.ReadAllText(Path.Combine(workspace, "src/DcsVr.App/ui/features.js"));
            const string own = "{runtime:'Pimax', quadViews:'QuadViewsFoveated', foveaSource:'Profile', gaze:'EyeTracked', foveaWidth:.4, foveaHeight:.3, peripheralScale:.25, quadFocusScale:1.3, quadEdgeBlend:.1, headsetRefreshHz:144}";
            const string run = """
                ;process.stdout.write(JSON.stringify(['VirtualDesktop','QuestPro','MetaLink','SteamVr','Pico'].map(away => {
                  const keys = ['runtime','foveaSource','gaze','foveaWidth','foveaHeight','peripheralScale','quadFocusScale','quadEdgeBlend','headsetRefreshHz'], seen = p => keys.map(k => p[k]).join(' ');
                  preVdFocus = null; const p = {...OWN}, want = seen(p); switchRoute(p, away);
                  const none = gazeBefore(p, away), choice = {route:'Pimax', features:{quad:true}, gaze:gazeBefore(p, 'Pimax')};
                  const preview = seen(withFeatures(p, choice)), next = seen(withFeatures(p, choice));
                  switchRoute(p, 'Pimax');
                  return none === null && preview === want && next === want && seen(p) === want && gazeBefore(p, 'Pimax') === null ? '' : [away, none, preview, next, seen(p)].join(' | ');
                })));
                """;
            ProcessStartInfo start = new("node") { UseShellExecute = false, RedirectStandardInput = true, RedirectStandardOutput = true, RedirectStandardError = true, CreateNoWindow = true };
            Process node;
            try { node = Process.Start(start)!; } catch (System.ComponentModel.Win32Exception e) when (e.NativeErrorCode == 2) { Skip("node is not on PATH"); return; }
            using (node)
            {
                var output = node.StandardOutput.ReadToEndAsync(); var error = node.StandardError.ReadToEndAsync();
                node.StandardInput.Write(features + "\nvar state = null, lastProvider = 'QuadViewsFoveated', lastFrameGen = 'Nvidia', FEATURES = [['quad']], clone = structuredClone, quad = p => p.quadViews === 'QuadViewsFoveated', nr = p => p.neuralRendering;\nconst OWN = " + own + run);
                node.StandardInput.Close();
                if (!node.WaitForExit(30000)) { node.Kill(true); throw new Exception("node timed out"); }
                Require(node.ExitCode == 0, "node: " + error.Result);
                Require(output.Result == "[\"\",\"\",\"\",\"\",\"\"]", output.Result);
            }
        });
        Test("A recorded key: the page takes AltGr as Alt, as every part that reads the keys does (Node)", () =>
        {
            // native/dcsqvcull/src/dcsvr_keys.h: AltGr is Right Alt with a Left Ctrl of Windows' own, and counts as Alt alone.
            // What the browser says with it: Ctrl and Alt with a key that types nothing, only AltGraph with one that does.
            (string What, string Flags, string Held, int Modifiers)[] table =
            [
                ("AltGr+F9", "ca", "ControlLeft AltRight", 2), ("AltGr+Shift+F9", "cas", "ControlLeft AltRight ShiftLeft", 6), ("AltGr+E", "g", "ControlLeft AltRight", 2), ("AltGr+E, held before the recording began", "g", "", 2),
                ("Ctrl+Alt+F9", "ca", "ControlLeft AltLeft", 3), ("Ctrl+Alt+E", "g", "ControlLeft AltLeft", 3), ("Ctrl+Alt+K, the sides unknown", "ca", "", 3), ("Right Ctrl+AltGr+F9", "ca", "ControlRight ControlLeft AltRight", 3), ("Alt+AltGr+F9", "ca", "ControlLeft AltRight AltLeft", 3),
                ("Right Alt+F9 without AltGr", "a", "AltRight", 2), ("Ctrl+Shift+F12", "cs", "ControlRight ShiftLeft", 5), ("Shift+F9", "s", "ShiftRight", 4), ("F9", "", "", 0),
            ];
            var calls = string.Join(",", table.Select(t => $"heldModifiers({{ctrlKey:{(t.Flags.Contains('c') ? "true" : "false")},altKey:{(t.Flags.Contains('a') ? "true" : "false")},shiftKey:{(t.Flags.Contains('s') ? "true" : "false")},getModifierState:k => k === 'AltGraph' && {(t.Flags.Contains('g') ? "true" : "false")}}},new Set('{t.Held}'.split(' ')))"));
            if (InPageRules("let state, profile;", "[" + calls + "]") is not { } output) { Skip("node is not on PATH"); return; }
            var got = System.Text.Json.JsonDocument.Parse(output).RootElement.EnumerateArray().Select(e => e.GetInt32()).ToArray();
            var wrong = table.Zip(got).Where(x => x.First.Modifiers != x.Second).Select(x => $"{x.First.What}: {x.Second}, not {x.First.Modifiers}").ToArray();
            Require(got.Length == table.Length && wrong.Length == 0, string.Join("; ", wrong));
        });
        Test("Last flight: the focus area followed the eyes only when the log says a gaze came (Node)", () =>
        {
            // The page's own renderFlight on a flight that has nothing but the eye tracking line.
            var output = InPageRules("const nodes = {}, $ = id => nodes[id] ??= {innerHTML:'',textContent:''}, escape = x => String(x), renderTrouble = () => {}, renderNavigation = () => {}, renderFlightChanges = () => {}, headsetOf = p => p.runtime; let state = {}, flight, profile = {quadViews:'QuadViewsFoveated',gaze:'EyeTracked',runtime:'SteamVr'};\n"
                + $"require('vm').runInThisContext(require('fs').readFileSync({System.Text.Json.JsonSerializer.Serialize(Path.Combine(workspace, "src/DcsVr.App/ui/flight.js"))},'utf8')); renderFlightStrip = renderShare = () => {{}};\n",
                "[{supported:true,gazeCame:true},{supported:true},{supported:true,noGaze:true},{supported:false}].map(eyeTracking => { flight = {flight:{start:'2026-12-01T10:00:00Z',end:'2026-12-01T10:30:00Z',closed:true,eyeTracking}}; renderFlight(); return $('flightBody').innerHTML; })");
            if (output is null) { Skip("node is not on PATH"); return; }
            var got = System.Text.Json.JsonDocument.Parse(output).RootElement.EnumerateArray().Select(e => e.GetString()!).ToArray();
            Require(got[0].Contains("Reached Quad Views") && got[0].Contains("The focus area followed your eyes."), "a gaze came: " + got[0]);
            Require(got[1].Contains("Reached Quad Views") && !got[1].Contains("followed your eyes"), "the log does not say: " + got[1]);
            Require(got[2].Contains("No gaze arrived") && got[2].Contains("stayed in the center") && got[3].Contains("Did not reach Quad Views"), "no gaze: " + got[2] + " / " + got[3]);
        });
        Test("DLSS 5 area: the faster model's times only while the file is known to be version 310.9 (Node)", () =>
        {
            // A file the profile names itself has no version here: the model is offered, the times stay Original's, the longer ones.
            var output = InPageRules("let state, profile;", """
                [['310.9.16.0','','Faster'],['310,9,16,0',undefined,'Faster'],['310.9.16.0','','Original'],['310.8.0.0','','Faster'],[null,'','Faster'],[null,'C:/own/nvngx_dlssnr.dll','Faster'],['310.9.16.0','C:/own/nvngx_dlssnr.dll','Faster']]
                  .map(([version,neuralRuntimePath,neuralModel]) => { state = {savedRuntime:version && {version}}; const p = {neuralRuntimePath,neuralModel}; return (neuralModels(p) ? 'offered' : 'hidden')+(usesFasterModel(p) ? ', faster' : ''); })
                """);
            if (output is null) { Skip("node is not on PATH"); return; }
            var got = System.Text.Json.JsonDocument.Parse(output).RootElement.EnumerateArray().Select(e => e.GetString()).ToArray();
            Require(got.SequenceEqual(["offered, faster", "offered, faster", "offered", "hidden", "hidden", "offered", "offered"]), string.Join(" / ", got));
        });
        Test("Set and ran is read again when DCS starts or closes while Last flight is open, and an old table is never copied (Node)", () =>
        {
            // The page's own pollDcs and refreshRan; the app's answers, the timers and what else the page draws are stand-ins.
            var output = InPageRules($"const UI = {System.Text.Json.JsonSerializer.Serialize(Path.Combine(workspace, "src/DcsVr.App/ui/"))};\n" + """
                const write = process.stdout.write.bind(process.stdout); process.stdout.write = () => true;
                const nodes = {}, $ = id => nodes[id] ??= {innerHTML:'',get firstChild() { return this.innerHTML; },classList:{remove() {}}}, escape = x => String(x), document = {addEventListener() {}}; let page = 'flight', state = {}, busy = false, profile = null, running = false, reads = 0, timers = [];
                setInterval = () => 0; clearTimeout = id => { delete timers[id-1]; }; setTimeout = (call, delay) => timers.push({call,delay});
                const request = async action => action === 'dcsStatus' ? {dcsRunning:running} : {rows:[{part:'Quad Views',configured:'On',ran:'read '+(++reads)}],text:'read '+reads};
                for (const file of ['status.js','live.js']) require('vm').runInThisContext(require('fs').readFileSync(UI+file,'utf8'));
                for (const name of ['followFlight','updateControls','renderPage','sendChangedSoon','renderOriginals','updateWorkflow','renderDashboard','renderInventory','renderChecks','loadFlight','loadNotices','showLaunchNotice']) globalThis[name] = () => {};
                async function dcs(now) { running = now; await pollDcs(); }
                async function fire() { const due = timers.filter(Boolean); timers = []; due.forEach(t => t.call()); await new Promise(setImmediate); return due.map(t => t.delay); }
                async function run() {
                  const seen = [], see = what => seen.push([what,ranCopy,/read \d+/.exec($('ranTable').innerHTML)?.[0]].join('|'));
                  await refreshRan(); see('opened'); await dcs(true); see('DCS started'); await fire(); see('read'); await dcs(true); await fire(); see('no change');
                  await dcs(false); see('DCS closed'); const delays = await fire(); see('read after '+delays);
                  page = 'home'; await dcs(true); await dcs(false); await fire(); see('on another page'); return seen;
                }
                """, "(run().then(r => write(JSON.stringify(r)), e => write(JSON.stringify([String(e.stack)]))),0)");
            if (output is null) { Skip("node is not on PATH"); return; }
            // What was done | the text Copy has | the table shown.
            var got = System.Text.Json.JsonDocument.Parse(output).RootElement.EnumerateArray().Select(e => e.GetString()!).ToArray();
            Require(got.SequenceEqual(["opened|read 1|read 1", "DCS started||read 1", "read|read 2|read 2", "no change|read 2|read 2", "DCS closed||read 2", "read after 3000|read 3|read 3", "on another page||read 3"]), string.Join(" / ", got));
        });
        Test("Two keys that AltGr works at once: the page and the app name the same pairs (Node)", () =>
        {
            Hotkey[] keys = [default, .. from vk in new[] { 75, 120 } from modifiers in Enumerable.Range(0, 8) select new Hotkey(vk, modifiers)];
            var list = "[" + string.Join(",", keys.Select(k => $"[{k.VirtualKey},{k.Modifiers}]")) + "]";
            if (InPageRules("let state, profile;", $"{{none:[altGrWorksBoth(null,[75,3]),altGrWorksBoth([75,2],null)],pairs:{list}.map(a => {list}.map(b => altGrWorksBoth(a,b)))}}") is not { } output) { Skip("node is not on PATH"); return; }
            var page = System.Text.Json.JsonDocument.Parse(output).RootElement;
            Require(page.GetProperty("none").EnumerateArray().All(e => !e.GetBoolean()), "no key, no pair");
            var pairs = keys.SelectMany((a, i) => keys.Select((b, j) => (A: a, B: b, Page: page.GetProperty("pairs")[i][j].GetBoolean()))).ToArray();
            var wrong = pairs.Where(p => p.Page != NeuralHotkeys.AltGrWorksBoth(p.A, p.B)).Select(p => $"{p.A.Code} and {p.B.Code}").ToArray();
            Require(pairs.Count(p => p.Page) == 8 && wrong.Length == 0, string.Join("; ", wrong));
        });
        Test("Last flight: a frame rate held at DCS's own frame limit names that limit, not motion smoothing (Node)", () =>
        {
            var output = InPageRules("const nodes = {}, $ = id => nodes[id] ??= {innerHTML:'',textContent:''}, escape = x => String(x), renderTrouble = () => {}, renderNavigation = () => {}, renderFlightChanges = () => {}; let state, flight, profile = {};\n"
                + $"require('vm').runInThisContext(require('fs').readFileSync({System.Text.Json.JsonSerializer.Serialize(Path.Combine(workspace, "src/DcsVr.App/ui/flight.js"))},'utf8')); renderFlightStrip = renderShare = () => {{}};\n",
                """
                [{dcsSettings:{'graphics.maxFPS':'45'}},{dcsSettings:{'graphics.maxFPS':'180'}},{dcsSettings:{}},undefined,{dcsSettings:{'graphics.maxFPS':'45'},autoexecPath:'x',autoexecMaxFps:'90'}]
                  .map(inventory => { state = {inventory}; flight = {flight:{start:'2026-12-01T10:00:00Z',end:'2026-12-01T10:30:00Z',closed:true,cap:{fps:45,refreshHz:90,divider:2,reports:10,cappedReports:9}}}; renderFlight(); return $('flightBody').innerHTML; })
                """);
            if (output is null) { Skip("node is not on PATH"); return; }
            var got = System.Text.Json.JsonDocument.Parse(output).RootElement.EnumerateArray().Select(e => e.GetString()!).ToArray();
            Require(got[0].Contains("by DCS's frame limit (45 FPS)") && got[0].Contains("Raise Frame limit") && !got[0].Contains("motion smoothing"), "held at DCS's limit: " + got[0]);
            Require(got[1..].All(t => t.Contains("Frame rate held") && t.Contains("by the headset software (motion smoothing)") && !t.Contains("frame limit")), "another limit, none read, or one in autoexec.cfg: " + string.Join(" / ", got[1..]));
        });
        Test("Far depth's help says it grows with Depth boost's eye distance (FAR_DEPTH.md section 1: the rendered IPD, Depth boost included)", () =>
        {
            var catalog = File.ReadAllText(Path.Combine(workspace, "src/DcsVr.App/ui/catalog.js"));
            Require(File.ReadAllText(Path.Combine(workspace, "docs/FAR_DEPTH.md")).Contains("rendered IPD, Depth boost included", StringComparison.Ordinal)
                && System.Text.RegularExpressions.Regex.IsMatch(catalog, @"farDepth: \{name:'Far depth',[^\n]*'With Depth boost on, it grows with the boosted eye distance too\.'"), "the Far depth field's help");
        });
    }
}
