using System.IO;
using System.Text.Json;
using System.Windows.Interop;
using DcsVr.Core;
using Microsoft.Web.WebView2.Core;

namespace DcsVr.App;

/// <summary>Real WebView2 Chromium + .NET bridge, hosted in an HWND that is never shown.</summary>
internal static partial class WebVerification
{
    // Opt in only on the hidden fixture host. Some restricted runners cannot start
    // Chromium's separate compositor/renderer processes even with acceleration off.
    internal static bool SoftwareOnly => Environment.GetEnvironmentVariable("DCSVR_SMOKE_SOFTWARE") == "1";

    /// <summary>The manual as its window shows it, off screen: the PDF opens from the app's folder and a section's page is not
    /// the cover.</summary>
    private static async Task ManualView(CoreWebView2Environment env, IntPtr parent, string output, Action<string> log)
    {
        var folder = Path.Combine(AppContext.BaseDirectory, "ui", "manual");
        var manual = ManualPages.Read(folder) ?? throw new IOException("The user manual is not in this package.");
        var view = await env.CreateCoreWebView2ControllerAsync(parent).WaitAsync(TimeSpan.FromSeconds(30));
        try
        {
            view.Bounds = new(0, 0, 1000, 1000); view.IsVisible = true;
            ManualWindow.Configure(view.CoreWebView2, folder);
            var pictures = new List<byte[]>(); var request = 0;
            foreach (var page in new[] { 1, manual.PageOf("5.4"), manual.PageOf("8.4") })
            {
                var ready = new TaskCompletionSource<bool>(TaskCreationOptions.RunContinuationsAsynchronously);
                void Done(object? _, CoreWebView2NavigationCompletedEventArgs e) => ready.TrySetResult(e.IsSuccess);
                view.CoreWebView2.NavigationCompleted += Done;
                view.CoreWebView2.Navigate(ManualWindow.Address(page, ++request));
                if (!await ready.Task.WaitAsync(TimeSpan.FromSeconds(20))) throw new IOException("The user manual did not open.");
                view.CoreWebView2.NavigationCompleted -= Done;
                // The viewer draws the page after the navigation has ended: a picture of its own, the same twice.
                byte[] shown = [];
                for (var attempt = 0; attempt < 40; attempt++)
                {
                    await Task.Delay(250); using var stream = new MemoryStream(); await view.CoreWebView2.CapturePreviewAsync(CoreWebView2CapturePreviewImageFormat.Png, stream);
                    var before = shown; shown = stream.ToArray();
                    if (shown.Length >= 20_000 && shown.AsSpan().SequenceEqual(before) && (pictures.Count == 0 || !shown.AsSpan().SequenceEqual(pictures[^1]))) break;
                }
                pictures.Add(shown); File.WriteAllBytes(output + $"-manual-{page}.png", shown);
            }
            if (pictures.Any(p => p.Length < 20_000) || pictures[0].AsSpan().SequenceEqual(pictures[1]) || pictures[1].AsSpan().SequenceEqual(pictures[2])) throw new IOException("The user manual shows no page, or the same one for two sections.");
            log("User manual: opens at the cover, 5.4 and 8.4.");
        }
        finally { view.Close(); }
    }

    /// <summary>screenshots.json: for each screenshot file its index, page, window size, scale and whether the page was scrolled to its end.</summary>
    private static List<object> ShotList(string rendersJson)
    {
        using var renders = JsonDocument.Parse(rendersJson);
        return [.. renders.RootElement.EnumerateArray().Select(x => (object)new
        {
            index = x.GetProperty("index").GetInt32(), page = x.GetProperty("page").GetString(),
            width = x.GetProperty("width").GetInt32(), height = x.GetProperty("height").GetInt32(), scale = x.GetProperty("scale").GetDouble(),
            scrolled = x.GetProperty("scrolled").GetBoolean(), file = Path.GetFileName(x.GetProperty("path").GetString())
        })];
    }
    // Listen before navigation, including during app startup. Never write console arguments
    // (which can contain profile data) into the published verification results.
    private static async Task<Action> WatchErrors(CoreWebView2 core)
    {
        var errors = new List<string>();
        var console = core.GetDevToolsProtocolEventReceiver("Runtime.consoleAPICalled");
        var exceptions = core.GetDevToolsProtocolEventReceiver("Runtime.exceptionThrown");
        var browser = core.GetDevToolsProtocolEventReceiver("Log.entryAdded");
        browser.DevToolsProtocolEventReceived += (_, e) =>
        {
            using var json = JsonDocument.Parse(e.ParameterObjectAsJson);
            var entry = json.RootElement.GetProperty("entry");
            if (entry.GetProperty("level").GetString() == "error") errors.Add("browser error from " + entry.GetProperty("source").GetString());
        };
        console.DevToolsProtocolEventReceived += (_, e) =>
        {
            using var json = JsonDocument.Parse(e.ParameterObjectAsJson);
            if (json.RootElement.GetProperty("type").GetString() is "error" or "assert") errors.Add("console error");
        };
        exceptions.DevToolsProtocolEventReceived += (_, e) =>
        {
            using var json = JsonDocument.Parse(e.ParameterObjectAsJson);
            var detail = json.RootElement.GetProperty("exceptionDetails");
            // The file, the line and the message's first line: a line number alone fits every script of the page.
            var where = detail.TryGetProperty("url", out var url) ? (url.GetString() ?? "").Split('/')[^1] : "";
            var what = detail.TryGetProperty("exception", out var thrown) && thrown.TryGetProperty("description", out var text) ? (text.GetString() ?? "").Split('\n')[0] : "";
            errors.Add($"uncaught exception at {where} line {detail.GetProperty("lineNumber").GetInt32() + 1}: {what}");
        };
        await core.CallDevToolsProtocolMethodAsync("Log.enable", "{}");
        await core.CallDevToolsProtocolMethodAsync("Runtime.enable", "{}");
        return () =>
        {
            GC.KeepAlive(console); GC.KeepAlive(exceptions); GC.KeepAlive(browser);
            if (errors.Count != 0) throw new IOException("Web interface errors: " + string.Join(", ", errors.Take(5)));
        };
    }

    private static async Task HelmetAccessibility(CoreWebView2 core, string selected)
    {
        // Check the names, help and checked state Chromium actually exposes to assistive technology.
        using var tree = JsonDocument.Parse(await core.CallDevToolsProtocolMethodAsync("Accessibility.getFullAXTree", "{}"));
        var nodes = tree.RootElement.GetProperty("nodes").EnumerateArray().Where(n => !n.GetProperty("ignored").GetBoolean());
        static string? Text(JsonElement node, string key) =>
            node.TryGetProperty(key, out var item) && item.TryGetProperty("value", out var value) ? value.ToString() : null;
        var groups = nodes.Where(n => Text(n, "role") == "radiogroup" && Text(n, "name") == "Helmet symbols").ToArray();
        if (groups.Length != 1 || Text(groups[0], "description") is not { } help || !help.Contains("Less doubling in head turns.") || !help.Contains(selected + ":"))
            throw new IOException("Helmet group name or help missing in the accessibility tree.");
        var radios = nodes.Where(n => Text(n, "role") == "radio" && n.GetProperty("parentId").GetString() == groups[0].GetProperty("nodeId").GetString()).ToArray();
        if (!radios.Select(r => Text(r, "name")).SequenceEqual(["Best", "Faster", "Off"]) ||
            !radios.All(r => r.GetProperty("properties").EnumerateArray().Any(p => p.GetProperty("name").GetString() == "checked" &&
                Text(p, "value") == (Text(r, "name") == selected ? "true" : "false"))))
            throw new IOException("Helmet radio labels or checked state missing in the accessibility tree.");
    }

    // A fresh WebView, bridge and service per start. Only the on-disk fixture carries
    // the selection across starts. A deliberately different selection precedes each import.
    private static async Task HelmetProfiles(CoreWebView2Environment env, IntPtr parent, string root,
        InventorySnapshot inventory, FlightSources flight, string links, Action<string> log)
    {
        var state = Path.Combine(root, "state");
        // Apply/restore may clean up the module's logs. Keep the main flight fixture intact.
        var bin = Directory.CreateDirectory(Path.Combine(root, "game", "bin")).FullName;
        var config = Directory.CreateDirectory(Path.Combine(root, "saved", "Config")).FullName;
        inventory = inventory with { DcsExecutable = Path.Combine(bin, "DCS.exe"), OptionsPath = Path.Combine(config, "options.lua") };
        File.WriteAllText(inventory.DcsExecutable, "Offline placeholder. Never executed.");
        File.WriteAllText(inventory.OptionsPath, "options={graphics={Upscaling=\"DLSS\"},VR={enable=false}}");
        var update = UpdateFixture(Path.Combine(root, "updates"), state);
        new AppSettingsStore(state).Save(new(false, ProductInfo.Version));
        var notices = NoticesFixture(state, serve: false);
        var drafts = new DraftStore(state);
        drafts.Save(new VrProfile { FrameGen = FrameGeneration.Nvidia, QuadViews = QuadProvider.None }, inventory.DcsExecutable, inventory.OptionsPath);
        using (var old = JsonDocument.Parse(File.ReadAllText(drafts.Path)))
            if (old.RootElement.GetProperty("profile").TryGetProperty("frameGenHelmetSymbols", out _))
                throw new IOException("The legacy draft should have no helmet field.");
        var script = File.ReadAllText(Path.Combine(AppContext.BaseDirectory, "ui/smoke.js"));
        string expected = "Best";
        foreach (var choice in new string?[] { "Off", "Faster", "Best", null })
        {
            var service = new ControlService(AppContext.BaseDirectory, state) { AssumeGenericHrtf = true };
            var bridge = new WebBridge(service, capture: (_,_) => inventory, offline: true, flightSources: (_,_) => flight,
                updates: update.Updates, releaseNotesPath: update.NotesPath, linksPath: links, notices: notices.Notices);
            var view = await env.CreateCoreWebView2ControllerAsync(parent).WaitAsync(TimeSpan.FromSeconds(30));
            try
            {
                view.ShouldDetectMonitorScaleChanges = false;
                var scale = expected == "Off" || expected == "Faster" ? 1.5 : 1;
                view.RasterizationScale = scale;
                view.Bounds = new(0, 0, (int)(WebWindow.MinimumWidth * scale), (int)(WebWindow.MinimumHeight * scale));
                view.IsVisible = true;
                var core = view.CoreWebView2;
                var checkErrors = await WatchErrors(core);
                await WebHost.ConfigureAsync(core, bridge);
                await core.AddScriptToExecuteOnDocumentCreatedAsync("window.offlineFixture={};");
                var ready = new TaskCompletionSource<bool>(TaskCreationOptions.RunContinuationsAsynchronously);
                core.NavigationCompleted += (_, e) => ready.TrySetResult(e.IsSuccess);
                core.Navigate(WebHost.Address);
                if (!await ready.Task.WaitAsync(TimeSpan.FromSeconds(15))) throw new IOException("Helmet page navigation failed.");
                await core.ExecuteScriptAsync(script);
                var args = new { expected, choice, scale, width = WebWindow.MinimumWidth, height = WebWindow.MinimumHeight };
                var result = await core.CallDevToolsProtocolMethodAsync("Runtime.evaluate", JsonSerializer.Serialize(new
                {
                    expression = "window.checkHelmetProfile(" + JsonSerializer.Serialize(args) + ")", awaitPromise = true, returnByValue = true
                })).WaitAsync(TimeSpan.FromSeconds(20));
                using var reply = JsonDocument.Parse(result);
                if (!reply.RootElement.GetProperty("result").TryGetProperty("value", out var value) || value.ValueKind != JsonValueKind.True)
                    throw new IOException("Helmet verification on restart with " + expected + " failed: " + result);
                await HelmetAccessibility(core, choice ?? expected);
                if (choice is "Off" or "Faster")
                {
                    await using var image = File.Create(Path.Combine(root, $"helmet-{(int)(scale * 100)}.png"));
                    await core.CapturePreviewAsync(CoreWebView2CapturePreviewImageFormat.Png, image);
                }
                checkErrors();
                log($"Helmet restart {expected}, minimum window at {scale:P0} passed");
                if (choice is null) break;
                var applied = service.ReadAppliedProfile() ?? throw new IOException("No reproducible helmet profile.");
                foreach (var path in new[] { Path.Combine(state, "offline-profile.json"), applied.ProfilePath })
                {
                    using var file = JsonDocument.Parse(File.ReadAllText(path));
                    // Best is the default and is left out: 0.7.7 refuses a key it does not know.
                    if ((file.RootElement.TryGetProperty("frameGenHelmetSymbols", out var written) ? written.GetString() : "Best") != choice)
                        throw new IOException("Wrong helmet choice in " + Path.GetFileName(path));
                }
                if (drafts.Load()?.Profile.FrameGenHelmetSymbols.ToString() != choice) throw new IOException("Wrong helmet draft.");
                service.RestoreOriginals(inventory.DcsExecutable, inventory.OptionsPath);
                expected = choice;
            }
            finally { view.Close(); }
        }
    }

    public static async Task Run(string output)
    {
        output = Path.GetFullPath(output); Directory.CreateDirectory(Path.GetDirectoryName(output)!);
        // Documentation screenshots (DCSVR_SMOKE_DEMO_ROOT): the same fixture, laid out like a real PC under a neutral
        // folder (Steam library, Saved Games, AppData), so no path on screen names the machine or its user. The smoke
        // runs unchanged; then the documentation views are captured instead of the verification matrix.
        var demoRoot = Environment.GetEnvironmentVariable("DCSVR_SMOKE_DEMO_ROOT") is { Length: > 0 } demoSetting ? Path.GetFullPath(demoSetting) : null;
        var fixture = demoRoot ?? output + "-fixture";
        string At(string standard, string demo) { var path = Path.Combine(fixture, demoRoot is null ? standard : demo); Directory.CreateDirectory(Path.GetDirectoryName(path)!); return path; }
        void Log(string value) => File.AppendAllText(output+"-trace.txt",DateTimeOffset.Now.ToString("O")+" "+value+"\n");
        var exe = At("game/bin/DCS.exe", @"SteamLibrary\steamapps\common\DCSWorld\bin\DCS.exe"); var options = At("game/options.lua", @"Saved Games\DCS\Config\options.lua");
        File.WriteAllText(exe,"Offline placeholder. Never executed."); File.WriteAllText(options,"options={graphics={Upscaling=\"DLSS\"},VR={enable=false}}");
        var runtimeDll = At("runtime.dll", @"Pimax\Runtime\PiOpenXR_64.dll"); File.Copy(Path.Combine(AppContext.BaseDirectory,"WebView2Loader.dll"),runtimeDll,true); // PE fixture, never loaded as a runtime.
        var runtime = At("runtime.json", @"Pimax\Runtime\PiOpenXR_64.json"); File.WriteAllText(runtime,JsonData.Serialize(new { runtime = new { library_path = runtimeDll } }));
        var inventory = new InventorySnapshot { DcsExecutable = exe, OptionsPath = options, PimaxRuntime = runtime, SteamVrRuntime = runtime, PimaxVersion = "1.0.1.103", Tracking = TrackingKind.Lighthouse, Observations = ["Offline fixture. No DCS process or headset session."] };
        var service = new ControlService(AppContext.BaseDirectory,Path.Combine(fixture,demoRoot is null ? "state" : @"AppData\Local\DcsControl"));
        service.AssumeGenericHrtf = true;  // stands for a release build, which always has the generic HRTF set
        // The bridge logs what it does (Live: lines, errors) to AppLog: into the fixture, never the user's real app.log
        // (regress-07: web smoke runs wrote Live: lines there).
        AppLog.Path = Path.Combine(service.StateRoot, "app.log");
        Readiness.ActiveRouteProvider = () => new(null, "Offline verification: no headset route.", TrackingKind.Unknown);
        // Pimax Play as saved on a Crystal Super (float32 values as Pimax writes them), never the user's own file: Quick 33 %,
        // or with DCSVR_TEST_PIMAX_MODE=fine the Fine tab at 33/10 · 33/33. runtime_* is what Pimax's runtime renders.
        var fine = string.Equals(Environment.GetEnvironmentVariable("DCSVR_TEST_PIMAX_MODE"), "fine", StringComparison.OrdinalIgnoreCase);
        const string F33 = "0.6600000262260437", F10 = "0.2000000029802322", Q33 = "0.3300000131130219";
        string Sides(string eye, string left, string right, string up, string down) =>
            $"\"runtime_quadviews_fine_fov_{eye}_left\":{left},\"runtime_quadviews_fine_fov_{eye}_right\":{right},\"runtime_quadviews_fine_fov_{eye}_up\":{up},\"runtime_quadviews_fine_fov_{eye}_down\":{down},";
        var pimax = At("pimax-global.json", @"AppData\Roaming\Pimax\AppConfig\global.json");
        File.WriteAllText(pimax, "{\"piplay_quadviews_fine_type\":" + (fine ? 1 : 0) + $",\"piplay_quadviews_quick_horizontal_gaze_fov_scale\":{Q33},\"piplay_quadviews_quick_vertical_gaze_fov_scale\":{Q33},"
            + $"\"piplay_quadviews_fine_fov_top_to_center\":{F33},\"piplay_quadviews_fine_fov_bottom_to_center\":{F33},\"piplay_quadviews_fine_fov_left_left_to_center\":{F33},\"piplay_quadviews_fine_fov_left_right_to_center\":{F10},\"piplay_quadviews_fine_fov_right_left_to_center\":{F10},\"piplay_quadviews_fine_fov_right_right_to_center\":{F33},"
            + (fine ? Sides("left", F33, F10, F33, F33) + Sides("right", F10, F33, F33, F33) : Sides("left", Q33, Q33, Q33, Q33) + Sides("right", Q33, Q33, Q33, Q33))
            + "\"runtime_quadviews_gaze_resolution_scale\":0.25,\"runtime_quadviews_periphery_resolution_scale\":0.1918999999761581,\"runtime_quadviews_focus_transition_type\":1,\"runtime_quadviews_focus_blend_mode\":0,"
            + "\"runtime_quadviews_focus_blend_area\":0.05000000074505806,\"runtime_quadviews_focus_transition_opacity_percent\":0.5,\"runtime_quadviews_vertical_focus_offset\":0}");
        // DCS's log of the headset runtime's views (Quad Views block, then stereo) gives the per-eye resolution, 5424×5356.
        var logs = Path.GetDirectoryName(At(@"Logs\dcs.log", @"Saved Games\DCS\Logs\dcs.log"))!;
        var views = new[] { (0, 1074, 1060), (1, 1074, 1060), (2, 3478, 2048), (3, 3478, 2048), (0, 5424, 5356), (1, 5424, 5356) }
            .Select(v => $"2026-10-04 14:38:35.814 INFO    VISUALIZER (Main): [16:38:35.949][Info   ] OpenXR:     View [{v.Item1}]: Recommended Width={v.Item2} Height={v.Item3} SampleCount=1");
        // The last flight, as DCS, the Pimax runtime, OFXR, Cheeky, CPU Boost and the engine optimizations' prefetch fix log it (formats copied from
        // real logs; never the user's own): 2026-10-04 14:30:00-15:12:40 UTC, DCS PID 4242.
        var sessionStart = new DateTimeOffset(2026, 10, 4, 14, 30, 0, TimeSpan.Zero); var sessionEnd = sessionStart.AddSeconds(2560.5);
        // The log also carries DCS's CPU classification (a Ryzen 7 9800X3D), so What Boost will do is read from it and
        // never from this PC's own dcs.log.
        string[] cpu = ["CPU cores: 8, threads: 16", "logical cores with performance class 6: {4, 5, 6, 7}", "logical cores with performance class 5: {8, 9}",
            "logical cores with performance class 4: {2, 3}", "logical cores with performance class 3: {10, 11}", "logical cores with performance class 2: {0, 1}",
            "logical cores with performance class 1: {12, 13}", "logical cores with performance class 0: {14, 15}", "common cores: {10, 11, 0, 1, 12, 13, 14, 15}",
            "render cores: {4, 5, 6, 7, 8, 9, 2, 3}", "IO cores: {}", "unavailable cores: {}"];
        File.WriteAllLines(Path.Combine(logs, "dcs.log"), ["=== Log opened UTC 2026-10-04 14:30:00", .. cpu.Select(line => "2026-10-04 14:30:01.120 INFO    EDCORE (Main): " + line), .. views, "2026-10-04 14:38:35.900 INFO    VISUALIZER (Main): done",
            "2026-10-04 15:12:40.500 INFO    VISUALIZER (31660): render thread has stopped", "=== Log closed."]);
        var flight = WriteFlightFixture(Path.Combine(fixture, "flight"), Path.GetDirectoryName(logs)!, sessionStart, sessionEnd);
        PimaxFovea.SettingsPath = pimax;
        HeadsetRefresh.PimaxRuntimeFolder = Path.Combine(fixture, "no-pimax-runtime"); HeadsetRefresh.SteamVrSettings = Path.Combine(fixture, "no-steamvr.vrsettings");
        GpuInfo.Adapters = () => [new("NVIDIA GeForce RTX 4090", "NVIDIA", "32.0.15.0")];
        NvidiaSettings.ThreadedOptimizationForDcs = () => new(ThreadedOptimization.Auto, false);
        NvidiaSettings.MfaaForDcs = () => new(false, false);
        NvidiaSettings.DlssPresetForDcs = () => null;
        LaunchSafety.SteamRunning = () => true; // the fixture is the Steam edition; the build machine's Steam does not matter
        var update = UpdateFixture(Path.Combine(fixture, "updates"), service.StateRoot);
        var noticeFixture = NoticesFixture(service.StateRoot, serve: demoRoot is null);
        // What a setup ended mid-way leaves in %TEMP%, in a folder of this fixture: the first update check removes it.
        var setupTemp = Path.Combine(fixture, "setup-temp"); var staleSetup = Path.Combine(setupTemp, "DcsControl-Setup-1-1");
        Directory.CreateDirectory(staleSetup); File.WriteAllText(Path.Combine(staleSetup, "package.zip"), "left by a setup that was ended");
        var longAgo = DateTime.UtcNow - Updates.SetupLeftoverAge - TimeSpan.FromDays(1);
        Directory.SetCreationTimeUtc(staleSetup, longAgo); Directory.SetLastWriteTimeUtc(staleSetup, longAgo);
        // 3D headphone audio's SOFA import: fixture files for the converter's test double (FixtureHrtfConverter), never a
        // real SOFA file or the real converter.
        var sofa = Directory.CreateDirectory(Path.Combine(fixture, "sofa")).FullName;
        File.WriteAllText(Path.Combine(sofa, "My ears.sofa"), "warn: fixture SOFA"); File.WriteAllText(Path.Combine(sofa, "broken.sofa"), "reject: not a SimpleFreeFieldHRIR file");
        // The shipped links.json with every link set (the shipped one may still hold placeholders), so Home shows all of its cards.
        var links = Path.Combine(fixture, "links.json");
        File.WriteAllText(links, JsonData.Serialize(new { patreon = "https://www.patreon.com/example", kofi = "https://ko-fi.com/example", youtube = "https://www.youtube.com/@example", github = "https://github.com/NIGos/dcs-control",
            manual = "https://github.com/NIGos/dcs-control/blob/main/docs/USER_GUIDE.md", releases = "https://github.com/NIGos/dcs-control/releases",
            video = new { title = "From install to first flight", length = "5:12", url = "https://www.youtube.com/watch?v=example", thumbnail = "video-thumb.svg" },
            tips = new[] { "Ctrl+K finds any setting.", "Presets keep whole setups: one for day, one for night, one for a heavy mission." } }));
        var bridge = new WebBridge(service,capture: (_,_) => inventory,offline:true,flightSources:(_,_) => flight with { DcsLog = Path.Combine(logs, "dcs.log") },updates:update.Updates,releaseNotesPath:update.NotesPath,setupTemp:setupTemp,hrtfConverter:new FixtureHrtfConverter(),linksPath:links,notices:noticeFixture.Notices);
        using var source = new HwndSource(new HwndSourceParameters("DCS Control offline web verification") { Width = 1320, Height = 920, WindowStyle = unchecked((int)0x80000000), PositionX = -32000, PositionY = -32000 });
        var software = SoftwareOnly ? " --disable-gpu --disable-webgl --in-process-gpu --single-process --disable-sync --host-resolver-rules=\"MAP * ~NOTFOUND\"" : "";
        // The browser's PDF viewer, and a page that ends without its browser, need processes of their own: as one process (the
        // software fixture) the browser ends.
        var separate = software.Replace(" --in-process-gpu --single-process", "");
        static string Arguments(string more) => WebHost.BrowserArguments + more + " --disable-background-networking --disable-component-update --no-first-run --disable-renderer-backgrounding --disable-background-timer-throttling --disable-features=CalculateNativeWinOcclusion";
        Task<CoreWebView2Environment> Browser(string folder, string arguments) => CoreWebView2Environment.CreateAsync(null,Path.Combine(fixture,folder),new CoreWebView2EnvironmentOptions(Arguments(arguments)));
        var env = await Browser("browser", software);
        Log("Environment ready, creating hidden controller (software fixture: " + SoftwareOnly + ")");
        CoreWebView2Controller controller;
        try { controller = await env.CreateCoreWebView2ControllerAsync(source.Handle).WaitAsync(TimeSpan.FromSeconds(30)); }
        catch (TimeoutException ex)
        {
            throw new IOException("WebView2 controller creation timed out. Check the fixture browser crash reports." +
                (SoftwareOnly ? "" : " For a restricted offline runner try DCSVR_SMOKE_SOFTWARE=1."), ex);
        }
        try
        {
            // Keep the initial CSS viewport deterministic, independent of the desktop's display scaling.
            controller.ShouldDetectMonitorScaleChanges = false;
            controller.RasterizationScale = 1;
            controller.Bounds = new System.Drawing.Rectangle(0,0,1320,920); controller.IsVisible = true;
            var core = controller.CoreWebView2;
            await HelmetProfiles(env, source.Handle, Path.Combine(fixture, "helmet"), inventory, flight, links, Log);
            await BrowserEnds(Path.Combine(fixture, "browser-ends"), Arguments(separate), inventory, flight, links, Log);
            var checkErrors = await WatchErrors(core);
            // Every reply to the page is walked: a whole number past 2^53 arrives rounded in JavaScript (End DCS's start
            // ticks did, 0.7.6), so it must travel as a string. The first one found fails the verification, by name.
            var rounded = new TaskCompletionSource<JsonElement>();
            await WebHost.ConfigureAsync(core,bridge,reply =>
            {
                string? found;
                try { found = JsonData.UnsafeInteger(reply); } catch (JsonException e) { found = "not JSON (" + e.Message + ")"; }
                if (found is not null) rounded.TrySetException(new IOException("A reply to the page carries a whole number past 2^53, which JavaScript rounds; send it as a string: " + found + " in " + reply[..Math.Min(400,reply.Length)]));
            });
            var neural = Environment.GetEnvironmentVariable("DCSVR_TEST_NEURAL_PATH");
            // A signed x64 DLL that is not NVIDIA's, named like the runtime: it must never become the saved copy.
            var invalidRuntime = Path.Combine(fixture,"not-nvidia/nvngx_dlssnr.dll"); Directory.CreateDirectory(Path.GetDirectoryName(invalidRuntime)!);
            File.Copy(Path.Combine(AppContext.BaseDirectory,"WebView2Loader.dll"),invalidRuntime,true);
            var sound = Path.Combine(fixture, "My sound.wav"); File.WriteAllBytes(sound, DcsVr.Core.Bindings.BindingTone.All[0].Wave());
            await core.AddScriptToExecuteOnDocumentCreatedAsync("window.offlineFixture="+JsonSerializer.Serialize(new { neuralRuntimePath = neural, invalidRuntimePath = invalidRuntime, pimaxMode = fine ? "Fine" : "Quick", updateVersion = update.Version, notices = demoRoot is null, soundPath = sound, sofaPath = Path.Combine(sofa, "My ears.sofa"), sofaRejected = Path.Combine(sofa, "broken.sofa") })+";");
            Log("Controller ready");
            core.NavigationStarting += (_,e) => Log("Navigation: "+e.Uri+" cancelled="+e.Cancel);
            core.ProcessFailed += (_,e) => Log("Process failed: "+e.ProcessFailedKind+" "+e.Reason);
            core.WebResourceResponseReceived += (_,e) => Log("Resource: "+e.Request.Uri+" "+e.Response.StatusCode);
            core.WebMessageReceived += (_,e) => Log("Web message: "+e.WebMessageAsJson[..Math.Min(150,e.WebMessageAsJson.Length)]);
            var ready = new TaskCompletionSource<bool>();
            core.NavigationCompleted += (_,e) => { if (e.IsSuccess) ready.TrySetResult(true); else ready.TrySetException(new IOException("Web navigation failed: "+e.WebErrorStatus)); };
            // Motion follows Windows' setting; the verification renders as with animations off.
            await core.CallDevToolsProtocolMethodAsync("Emulation.setEmulatedMedia", "{\"features\":[{\"name\":\"prefers-reduced-motion\",\"value\":\"reduce\"}]}");
            core.Navigate(WebHost.Address); await ready.Task.WaitAsync(TimeSpan.FromSeconds(30));
            Log("Navigation completed");
            for (var attempt = 0; attempt < 500 && await core.ExecuteScriptAsync("Boolean(window.uiReady)") != "true"; attempt++) await Task.Delay(20);
            if (await core.ExecuteScriptAsync("Boolean(window.uiReady)") != "true") throw new IOException("The web interface did not connect to the .NET bridge.");
            Log("UI connected");
            if (Environment.GetEnvironmentVariable("DCSVR_SMOKE_INSTALLED") == "1")
            {
                await InstalledCheck(core, SoftwareOnly ? await Browser("browser-manual", separate) : env, source.Handle, output, Log); checkErrors(); return;
            }
            var completed = new TaskCompletionSource<JsonElement>();
            core.WebMessageReceived += (_,e) => { using var doc = JsonDocument.Parse(e.WebMessageAsJson); if (doc.RootElement.TryGetProperty("smokeResult",out var result)) completed.TrySetResult(result.Clone()); };
            Log("Smoke injection: "+await core.ExecuteScriptAsync(File.ReadAllText(Path.Combine(AppContext.BaseDirectory,"ui/smoke.js"))));
            var guide = File.ReadAllText(Path.Combine(AppContext.BaseDirectory, "docs", "USER_GUIDE.md"));
            Log("Smoke run: "+await core.ExecuteScriptAsync("window.runWebSmoke(" + JsonSerializer.Serialize(guide) + ")"));
            Task<JsonElement> finished;
            try { finished = await Task.WhenAny(completed.Task,rounded.Task).WaitAsync(TimeSpan.FromSeconds(100)); }
            catch (TimeoutException)
            {
                // Which check it stopped after: the page counts them as they pass (smoke.js, check).
                string reached;
                try { reached = await core.ExecuteScriptAsync("window.webSmokeProgress || null").WaitAsync(TimeSpan.FromSeconds(5)); }
                catch (Exception e) when (e is TimeoutException or InvalidOperationException or System.Runtime.InteropServices.COMException) { reached = "unknown, the page did not answer"; }
                throw new IOException("The web interface verification did not finish in 100 s. Checks passed and the last one reached: " + reached);
            }
            var checks = await finished;
            if (rounded.Task.IsFaulted) await rounded.Task;
            File.WriteAllText(output+"-checks.json",checks.GetRawText());
            if (!checks.GetProperty("passed").GetBoolean()) throw new IOException("Web interface verification failed: "+checks.GetRawText());
            checkErrors();
            if (new DraftStore(service.StateRoot).Load() is null) throw new IOException("The draft was not kept for the next start.");
            if (Directory.Exists(staleSetup) || !Directory.Exists(setupTemp)) throw new IOException("The update check did not remove the folder a setup left behind: " + staleSetup);
            // The update: the altered first download was deleted, the second kept with its signature; nothing else was fetched.
            var downloads = Directory.Exists(update.Updates.DownloadRoot) ? Directory.GetFiles(update.Updates.DownloadRoot, "*", SearchOption.AllDirectories).Select(Path.GetFileName).Order(StringComparer.Ordinal).ToArray() : [];
            var setupName = $"DcsControl-{update.Version}-Setup.exe";
            if (!downloads.SequenceEqual([setupName, setupName + ".sig"]) || !update.Updates.VerifyFile(Path.Combine(update.Updates.DownloadRoot, update.Version, setupName)))
                throw new IOException("The update download did not end with only the verified setup: " + string.Join(", ", downloads));
            if (update.Handler.Requests.Any(r => !r.StartsWith("https://api.github.com/", StringComparison.Ordinal) && !r.StartsWith("https://github.com/NIGos/dcs-control/releases/download/", StringComparison.Ordinal)))
                throw new IOException("The update asked another address: " + string.Join(", ", update.Handler.Requests));
            // The notices: the feed and its signature, nothing else, and only once (the next check is 6 hours later).
            if (noticeFixture.Handler.Requests.Any(r => r != Notices.FeedUrl && r != Notices.SignatureUrl) || noticeFixture.Handler.Requests.Count(r => r == Notices.FeedUrl) != 1)
                throw new IOException("The notices asked another address, or more than once: " + string.Join(", ", noticeFixture.Handler.Requests));
            if (new AppSettingsStore(service.StateRoot).Load().LastSeenVersion != ProductInfo.Version) throw new IOException("What's new was not recorded as seen.");
            // The neutral demo layout alone keeps the regular renders (release previews); DCSVR_SMOKE_DOC_VIEWS=1 makes the
            // documentation screenshots instead.
            if (demoRoot is not null && Environment.GetEnvironmentVariable("DCSVR_SMOKE_DOC_VIEWS") == "1") { await DocumentationViews(core, controller, service, output, neural, Log); return; }
            // DCSVR_SMOKE_VIDEO_VIEWS=1: full-HD stills of the real interface for the feature video (artifacts/video).
            if (demoRoot is not null && Environment.GetEnvironmentVariable("DCSVR_SMOKE_VIDEO_VIEWS") == "1") { await VideoViews(core, controller, service, output, neural, Log); return; }
            // DCSVR_SMOKE_VIDEO_VIEWS=2: the presentation film's app pictures (p-*), 3840 pixels wide, each with the place of every control.
            if (demoRoot is not null && Environment.GetEnvironmentVariable("DCSVR_SMOKE_VIDEO_VIEWS") == "2") { await PresentationViews(core, controller, service, output, neural, Log); return; }
            // DCSVR_SMOKE_VIDEO_VIEWS=3: the pictures a list names (CaptureList.cs).
            if (demoRoot is not null && Environment.GetEnvironmentVariable("DCSVR_SMOKE_VIDEO_VIEWS") == "3") { await CaptureList(core, controller, service, output, neural, Log); return; }
            // DCSVR_SMOKE_FOCUS=<file.json>: close-ups of single settings for a UI text review, instead of the page matrix.
            if (Environment.GetEnvironmentVariable("DCSVR_SMOKE_FOCUS") is { Length: > 0 } focusList) { await FocusViews(core, controller, output, focusList, Log); return; }
            await ManualView(SoftwareOnly ? await Browser("browser-manual", separate) : env, source.Handle, output, Log);
            var screenshots = new List<object>(); var index = 0;
            // Every page of the rail, in a fixed order (the first ten as before); a page added to the rail without being
            // listed here fails the run, so no page goes without screenshots.
            string[] shotPages = ["home","engine","boost","helpers","quad","framegen","edges","dlss","dlss5","fsr","color","lights","night","gvision","dof","far","depthboost","eyedist","pupil","audio","keys","panel","live","flight","presets","dcs","addons","help"];
            var railPages = JsonSerializer.Deserialize<string[]>(JsonSerializer.Deserialize<string>(await core.ExecuteScriptAsync("JSON.stringify(window.UI.sections.flatMap(s => s.tabs.length ? s.tabs : [s.id]))"))!)!;
            if (railPages.Except(shotPages).ToArray() is { Length: > 0 } unlisted) throw new IOException("Pages without screenshots: " + string.Join(", ", unlisted));
            await core.ExecuteScriptAsync("window.screenshotDraft=window.dcsUi.draft();");
            foreach (var (width,height,scale) in new[] { (1320,920,1d),(940,660,1d),(1320,920,1.5),(1700,1240,2d) })
            {
                await core.ExecuteScriptAsync("window.renderRefreshPending=true;window.dcsUi.run('refresh',window.screenshotDraft).finally(()=>window.renderRefreshPending=false)");
                for (var wait = 0; wait < 300 && await core.ExecuteScriptAsync("window.renderRefreshPending") == "true"; wait++) await Task.Delay(20);
                if (await core.ExecuteScriptAsync("window.renderRefreshPending") == "true") throw new IOException("Screenshot draft refresh timed out.");
                controller.Bounds = new System.Drawing.Rectangle(0,0,width,height);
                var controller3 = controller as CoreWebView2Controller; controller3.RasterizationScale = scale; controller3.ShouldDetectMonitorScaleChanges = false;
                // At the default size each page also once scrolled to the bottom of its content, so long pages are seen whole.
                var scrolledToo = (width,height,scale) == (1320,920,1d);
                foreach (var (page,scrolled) in shotPages.SelectMany(p => scrolledToo ? new[] { (p,false),(p,true) } : new[] { (p,false) }))
                {
                    if (page == "help" && !scrolled)
                    {
                        // Checks as after Check this PC: Must fix, Check yourself and the folded OK group.
                        await core.ExecuteScriptAsync("window.renderRefreshPending=true;window.dcsUi.run('checkReadiness').finally(()=>window.renderRefreshPending=false)");
                        for (var wait = 0; wait < 300 && await core.ExecuteScriptAsync("window.renderRefreshPending") == "true"; wait++) await Task.Delay(20);
                    }
                    // The scrolled view stays on the page just shown (its content already loaded) and scrolls the content area to its end.
                    await core.ExecuteScriptAsync(scrolled ? "(s=>{s.scrollTop=s.scrollHeight;})(document.getElementById('scrollArea'));" : "window.dcsUi.navigate("+JsonSerializer.Serialize(page)+");");
                    // Last flight's "Set and ran" is read from the logs: its picture waits for the table (or its "No launch" line).
                    if (page == "flight" && !scrolled)
                        for (var wait = 0; wait < 300 && await core.ExecuteScriptAsync("Boolean(document.querySelector('#ranTable table')) || /No launch/.test(document.getElementById('ranTable').textContent)") != "true"; wait++) await Task.Delay(20);
                    await Task.Delay(80);
                    var layout = await core.ExecuteScriptAsync("JSON.stringify({overflow:document.documentElement.scrollWidth>innerWidth,footerVisible:document.getElementById('launch').getBoundingClientRect().bottom<=innerHeight,headerVisible:document.querySelector('.top').getBoundingClientRect().top>=0,panelFits:(t=>t.scrollWidth<=t.clientWidth)(document.querySelector('.top')),viewport:[innerWidth,innerHeight],page:"+JsonSerializer.Serialize(page)+",shown:(e=>e.getClientRects().length>0)(document.getElementById('panel-'+"+JsonSerializer.Serialize(page)+")||document.getElementById('page-'+"+JsonSerializer.Serialize(page)+")),scrollable:(s=>s.scrollHeight>s.clientHeight+1)(document.getElementById('scrollArea')),atBottom:(s=>s.scrollTop+s.clientHeight>=s.scrollHeight-1)(document.getElementById('scrollArea'))})");
                    var parsed = JsonDocument.Parse(JsonSerializer.Deserialize<string>(layout)!);
                    if (!parsed.RootElement.GetProperty("shown").GetBoolean()) throw new IOException("Web page not shown: "+page);
                    if (scrolled && !parsed.RootElement.GetProperty("atBottom").GetBoolean()) throw new IOException("Web page did not scroll to its end: "+page);
                    if (parsed.RootElement.GetProperty("overflow").GetBoolean()) throw new IOException("Web page overflows: "+page+(scrolled ? " (scrolled)" : ""));
                    if (!parsed.RootElement.GetProperty("footerVisible").GetBoolean() || !parsed.RootElement.GetProperty("headerVisible").GetBoolean()) throw new IOException("Web workflow leaves the viewport: "+page+(scrolled ? " (scrolled)" : ""));
                    // At the default window size everything in the top bar has its place.
                    if ((width,height,scale) == (1320,920,1d) && !parsed.RootElement.GetProperty("panelFits").GetBoolean()) throw new IOException("The top bar does not fit at 1320 × 920: "+page);
                    var shot = index++; var path = output+$"-{shot}.png"; await using var stream = File.Create(path);
                    await core.CapturePreviewAsync(CoreWebView2CapturePreviewImageFormat.Png,stream);
                    screenshots.Add(new { index=shot,page,width,height,scale,scrolled,path,layout=parsed.RootElement.Clone() });
                }
                await core.ExecuteScriptAsync("document.getElementById('scrollArea').scrollTop=0;");
                {
                    // Bind & Sound of the diagnostic panel key, showing what is pressed: all of it fits, its body scrolls.
                    await core.ExecuteScriptAsync("(()=>{const ui=window.dcsUi;ui.navigate('keys');ui.revealSetting(ui.fields.find(f=>f.path==='diagnosticOverlayKey'));window.comboEditor.open(ui.fields.find(f=>f.path==='diagnosticOverlayKey'));document.getElementById('comboShow').click();})()");
                    await Task.Delay(400);
                    var raw = await core.ExecuteScriptAsync("JSON.stringify({overflow:document.documentElement.scrollWidth>innerWidth,footerVisible:document.getElementById('launch').getBoundingClientRect().bottom<=innerHeight,headerVisible:document.querySelector('.top').getBoundingClientRect().top>=0,showing:window.comboEditor.mode==='show'&&document.getElementById('comboSave').getBoundingClientRect().bottom<=innerHeight,viewport:[innerWidth,innerHeight]})");
                    using var parsed = JsonDocument.Parse(JsonSerializer.Deserialize<string>(raw)!);
                    if (parsed.RootElement.GetProperty("overflow").GetBoolean() || !parsed.RootElement.GetProperty("showing").GetBoolean() || !parsed.RootElement.GetProperty("footerVisible").GetBoolean()) throw new IOException("Bind & Sound layout failed.");
                    var shot = index++; var path = output+$"-{shot}.png"; await using (var stream = File.Create(path)) await core.CapturePreviewAsync(CoreWebView2CapturePreviewImageFormat.Png,stream);
                    screenshots.Add(new { index=shot,page="osd-key-bind",width,height,scale,scrolled=false,path,layout=parsed.RootElement.Clone() });
                    await core.ExecuteScriptAsync("document.getElementById('comboCancel').click();");
                }
                await core.ExecuteScriptAsync("window.setupWizard.open(); window.setupWizard.choose({route:'Pimax',features:{quad:false,dlss:false,framegen:false,boost:false}});");
                for (var stage = 0; stage < 2; stage++)
                {
                    if (stage > 0)
                    {
                        await core.ExecuteScriptAsync("window.setupRenderPending=true;window.setupWizard.next().finally(()=>window.setupRenderPending=false)");
                        for (var wait = 0; wait < 300 && await core.ExecuteScriptAsync("window.setupRenderPending") == "true"; wait++) await Task.Delay(30);
                    }
                    var raw = await core.ExecuteScriptAsync("JSON.stringify({overflow:document.documentElement.scrollWidth>innerWidth,footerVisible:document.getElementById('setupNext').getBoundingClientRect().bottom<=innerHeight,headerVisible:document.getElementById('setupTitle').getBoundingClientRect().top>=0,step:window.setupWizard.step,viewport:[innerWidth,innerHeight]})");
                    using var parsed = JsonDocument.Parse(JsonSerializer.Deserialize<string>(raw)!);
                    var layout = parsed.RootElement;
                    if (layout.GetProperty("step").GetInt32() != stage || layout.GetProperty("overflow").GetBoolean() || !layout.GetProperty("footerVisible").GetBoolean() || !layout.GetProperty("headerVisible").GetBoolean()) throw new IOException("Wizard layout or step failed: " + stage);
                    var shot = index++; var path = output+$"-{shot}.png"; await using var stream = File.Create(path); await core.CapturePreviewAsync(CoreWebView2CapturePreviewImageFormat.Png,stream);
                    screenshots.Add(new { index=shot,page="guided-setup-"+stage,width,height,scale,scrolled=false,path,layout=layout.Clone() });
                }
                await core.ExecuteScriptAsync("document.getElementById('setupClose').click()");
            }
            // Launch DCS after Pimax Play's Quad View values changed: only the focus values are updated in place (same
            // applied profile, new installed hash recorded), and Back to stock DCS then completes.
            async Task<string> Await(string script)
            {
                await core.ExecuteScriptAsync("window.verifyStep='pending';Promise.resolve().then(()=>"+script+").then(()=>window.verifyStep='done',e=>window.verifyStep='error:'+e.message)");
                for (var wait = 0; wait < 500 && await core.ExecuteScriptAsync("window.verifyStep") == "\"pending\""; wait++) await Task.Delay(20);
                return JsonSerializer.Deserialize<string>(await core.ExecuteScriptAsync("window.verifyStep"))!;
            }
            async Task<string> Text(string script) => JsonSerializer.Deserialize<string>(await core.ExecuteScriptAsync(script))!;
            async Task Capture(string name, string page = "home")
            {
                controller.Bounds = new System.Drawing.Rectangle(0,0,1320,920); ((CoreWebView2Controller)controller).RasterizationScale = 1;
                await core.ExecuteScriptAsync("window.dcsUi.navigate("+JsonSerializer.Serialize(page)+");document.getElementById('toast').hidden=true;(f=>{if(f)f.open=true;})(document.getElementById('originalFiles'));"); await Task.Delay(120);
                var layout = await core.ExecuteScriptAsync("JSON.stringify({overflow:document.documentElement.scrollWidth>innerWidth,footerVisible:document.getElementById('launch').getBoundingClientRect().bottom<=innerHeight,headerVisible:document.querySelector('.top').getBoundingClientRect().top>=0,panelFits:(t=>t.scrollWidth<=t.clientWidth)(document.querySelector('.top')),viewport:[innerWidth,innerHeight],page:"+JsonSerializer.Serialize(name)+"})");
                var parsed = JsonDocument.Parse(JsonSerializer.Deserialize<string>(layout)!).RootElement.Clone();
                if (parsed.GetProperty("overflow").GetBoolean() || !parsed.GetProperty("footerVisible").GetBoolean() || !parsed.GetProperty("panelFits").GetBoolean()) throw new IOException("Top bar layout failed: " + name);
                var shot = index++; var path = output+$"-{shot}.png"; await using (var stream = File.Create(path)) await core.CapturePreviewAsync(CoreWebView2CapturePreviewImageFormat.Png,stream);
                screenshots.Add(new { index=shot,page=name,width=1320,height=920,scale=1d,scrolled=false,path,layout=parsed });
            }
            var pimaxBefore = File.ReadAllText(pimax);
            await core.ExecuteScriptAsync("(()=>{const p=window.dcsUi.profile;p.quadViews='QuadViewsFoveated';p.foveaSource='PimaxPlay';p.neuralRendering=false;p.foveatedDlss=false;p.quadViewsLayerDirectory=null;window.dcsUi.invalidate();})()");
            if (await Await("window.dcsUi.run('launch')") is var first && first != "done") throw new IOException("Pimax-sourced launch failed: " + first);
            var appliedJournal = service.Originals.ReadCurrent() ?? throw new IOException("No applied profile after launch."); var originalCount = service.Originals.Status().Count;
            var settingsBefore = appliedJournal.Entries.Single(e => e.Path.EndsWith(@"quadviews\settings.cfg", StringComparison.OrdinalIgnoreCase));
            if (await Text("document.getElementById('statusTitle').textContent") != "Ready to fly") throw new IOException("The applied profile does not read Ready to fly.");
            await Capture("ready-to-fly");
            // Recovery with a profile applied: one Original files card, its file list open.
            if (!(await Text("document.getElementById('originals').textContent")).Contains("files changed by DCS Control", StringComparison.Ordinal)) throw new IOException("Recovery does not list the original files.");
            await Capture("recovery-applied", "stock");
            File.WriteAllText(pimax, pimaxBefore.Replace("\"runtime_quadviews_gaze_resolution_scale\":0.25", "\"runtime_quadviews_gaze_resolution_scale\":0.5"));
            try
            {
                if (await Await("window.dcsUi.run('refresh')") != "done") throw new IOException("Refresh failed.");
                var shown = await Text("document.getElementById('statusTitle').textContent+'|'+document.getElementById('status').textContent");
                if (!shown.StartsWith("Ready to fly|", StringComparison.Ordinal) || !shown.Contains("Pimax Play changed: focus will be updated to", StringComparison.Ordinal)) throw new IOException("The Pimax change is not announced: " + shown);
                await Capture("pimax-changed");
                if (await Await("window.dcsUi.run('launch')") is var second && second != "done") throw new IOException("Launch after a Pimax change failed: " + second);
                var expected = "Pimax Play changed: focus updated to " + (fine ? "Fine 33/10 · 33/33 · 175% · 20%" : "Quick 33% × 33% · 175% · 20%") + ".";
                var status = await Text("window.dcsUi.state.status");
                if (!status.StartsWith(expected, StringComparison.Ordinal) || !status.Contains("DCS was not started", StringComparison.Ordinal)) throw new IOException("Unexpected launch status: " + status);
                var journal = service.Originals.ReadCurrent() ?? throw new IOException("The applied profile disappeared.");
                if (journal.Id != appliedJournal.Id || service.Originals.Status().Count != originalCount) throw new IOException("The Pimax change was not applied in place.");
                var settings = journal.Entries.Single(e => e.Path == settingsBefore.Path);
                if (settings.InstalledSha256 == settingsBefore.InstalledSha256 || settings.InstalledSha256 != Hashing.FileSha256(settings.Path)
                    || !File.ReadAllText(settings.Path).Contains("focus_multiplier=1.75", StringComparison.Ordinal)) throw new IOException("The applied profile does not record the updated settings.");
                if (journal.Entries.Where(e => e.Path != settings.Path && !e.Path.EndsWith(AppliedFovea.FileName, StringComparison.OrdinalIgnoreCase)).Any(e => e.InstalledSha256 != appliedJournal.Entries.Single(x => x.Path == e.Path).InstalledSha256))
                    throw new IOException("Files other than the Pimax-derived settings changed.");
                if (await Text("document.getElementById('statusTitle').textContent") != "Ready to fly") throw new IOException("Not Ready to fly after the update.");
                await Capture("pimax-updated");
                if (await Await("window.dcsUi.run('restore')") != "done") throw new IOException("Restore failed.");
                if (service.Originals.Status() is not { Count: 0, Current: null } || File.Exists(settings.Path)) throw new IOException("Restore after the in-place update did not complete cleanly.");
            }
            finally { File.WriteAllText(pimax, pimaxBefore); }
            // The update banner on Home (the smoke hid it), then the update dialog with the fixture's release notes.
            await core.ExecuteScriptAsync("document.getElementById('updateBanner').hidden=false;");
            await Capture("update-available");
            await core.ExecuteScriptAsync("document.getElementById('updateNotesOpen').click();");
            await Capture("update-dialog");
            await core.ExecuteScriptAsync("document.getElementById('updateLater').click();document.getElementById('updateBanner').hidden=true;");
            // A DCS that looks stuck, as the top bar says it on a page other than Home (GitHub #21); then gone again.
            async Task<string> DcsNow(string says) => await Await("window.dcsUi.request('dcsStatus',"+says+").then(()=>window.dcsUi.pollDcs())") is var polled && polled != "done" ? polled
                : await Text("document.getElementById('statusTitle').textContent+'|'+document.getElementById('statusEndDcs').hidden");
            if (await DcsNow("{simulate:true,stuck:'NoWindow'}") is var stuckBar && stuckBar != "DCS has no window|false") throw new IOException("The top bar does not offer to end a DCS with no window: " + stuckBar);
            await Capture("dcs-stuck", "support");
            if (await DcsNow("{simulate:false,stuck:null}") is var freeBar && (freeBar.StartsWith("DCS ", StringComparison.Ordinal) || !freeBar.EndsWith("|true", StringComparison.Ordinal))) throw new IOException("The top bar still shows a stuck DCS: " + freeBar);
            // Home: the side column's Support card, the rail's Support menu, and DCS running (the side column folded away).
            await core.ExecuteScriptAsync("window.dcsUi.supportPrompt=true;");
            await Capture("support-card", "help");
            await core.ExecuteScriptAsync("window.dcsUi.supportPrompt=false;setTimeout(()=>document.getElementById('railSupport').click(),0);"); await Task.Delay(60);
            await Capture("support-menu");
            await core.ExecuteScriptAsync("document.body.click();");
            if (await DcsNow("{simulate:true,stuck:null}") is var running && !running.StartsWith("DCS is running|", StringComparison.Ordinal)) throw new IOException("Home does not show DCS running: " + running);
            await Capture("home-dcs-running");
            await DcsNow("{simulate:false,stuck:null}");
            checkErrors();
            File.WriteAllText(output+"-renders.json",JsonData.Serialize(screenshots));
            // The same list, short, next to the checks: which screenshot file shows which page, at which size, scrolled or not.
            File.WriteAllText(Path.Combine(Path.GetDirectoryName(Path.GetFullPath(output))!,"screenshots.json"),JsonData.Serialize(ShotList(JsonData.Serialize(screenshots))));
            var after = File.ReadAllText(options);
            if (after != "options={graphics={Upscaling=\"DLSS\"},VR={enable=false}}") throw new IOException("Fixture restoration was incomplete.");
        }
        finally { controller.Close(); }
    }
}
