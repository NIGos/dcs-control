using System.IO;
using System.Net.Http;
using System.Text.Json;
using System.Windows;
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
    /// <summary>Logs of one flight in the formats DCS Control reads (see LastFlight): 2× most of the time, 3× for a
    /// stretch, DLSS 5 on, CPU Boost restored with one service it could not move, the engine optimizations' prefetch fix
    /// skipping repeats (in <paramref name="savedGames"/>\Scripts\DcsQvCull).</summary>
    private static FlightSources WriteFlightFixture(string root, string savedGames, DateTimeOffset start, DateTimeOffset end)
    {
        var invariant = System.Globalization.CultureInfo.InvariantCulture;
        string Local(DateTimeOffset t, string format) => t.ToLocalTime().ToString(format, invariant);
        var pimax = Directory.CreateDirectory(Path.Combine(root, "pimax-runtime")).FullName;
        File.WriteAllLines(Path.Combine(pimax, "pvr_srv_log_" + Local(start.AddMinutes(-6), "yy-MM-dd-HH-mm-ss") + ".txt"), Enumerable.Range(0, 2400).Select(i =>
        {
            var t = start.AddSeconds(30 + i); var slow = i % 9 == 0; var loading = i < 20;
            var a = loading ? 0.04 : slow ? 79.84 : 89.97; var missed = loading ? 87 : slow ? 9 : 0;
            return $"[{Local(t, "yy-MM-dd HH:mm:ss.fff")}][26424][info][PSRV] 4242 {(missed > 0 ? "Warning" : "Normal")} rendering fps:(a:{a.ToString(invariant)},c:89.996) Missed:(a:{missed},c:0,bl:0) Stale:(a:0) Discard:(a:{(slow ? 3 : 0)}) GPU: 64% CPU: 71%";
        }));
        var ofxr = Directory.CreateDirectory(Path.Combine(root, "profiles", "pimax-qv-dlss5-fg-boost", "ofxr")).FullName;
        File.WriteAllLines(Path.Combine(ofxr, $"ofxr-bridge-flight-{Local(start.AddSeconds(40), "yyyyMMdd-HHmmss")}-pid4242.log"),
            ["seq=1 ms=0.000 tid=27164 phase=I op=logger result=401 dur_us=0 a=128 b=0 c=4242", "seq=14 ms=51876.732 tid=31660 phase=I op=adaptive_switch result=5 dur_us=0 a=0 b=2 c=0",
             .. Enumerable.Range(0, 2200).Select(i => $"seq={100 + i} ms={60000 + i * 1000}.000 tid=31660 phase=I op=latency_status result={(i is >= 900 and < 1300 ? 13 : 12)} dur_us=0 a={(i is >= 900 and < 1300 ? 24800 + i % 7 * 300 : 15200 + i % 11 * 250)} b=90 c=11111"),
             "seq=9000 ms=960000.000 tid=31660 phase=I op=adaptive_switch result=2 dur_us=0 a=2 b=3 c=24581", "seq=9400 ms=1360000.000 tid=31660 phase=I op=adaptive_switch result=1 dur_us=0 a=3 b=2 c=16752"]);
        var boost = Path.Combine(Directory.CreateDirectory(Path.Combine(root, "boost")).FullName, "status.json");
        File.WriteAllText(boost, JsonData.Serialize(new { schemaVersion = 1, state = "restored", updatedAt = end.AddSeconds(5), dcsPid = 4242,
            changed = new[] { "DCS (PID 4242): priority AboveNormal", "DCS (PID 4242): affinity all CPUs 0xFFFF", "PimaxClient (PID 31476): Normal, affinity 0xFC03", "pi_server (PID 8736): High, affinity 0xFC03", "steamwebhelper (PID 32368): BelowNormal, affinity 0xC000" },
            closed = Array.Empty<string>(), restored = 3, errors = new[] { "platform_runtime_VR4PIMAXP3B_service (PID 32536): Access is denied. (it may need the administrator rights option)" } }));
        var bin = Directory.CreateDirectory(Path.Combine(root, "bin")).FullName;
        // The engine optimizations module's prefetch fix, in Saved Games\DCS\Scripts\DcsQvCull next to the Logs folder.
        var module = Directory.CreateDirectory(Path.Combine(savedGames, "Scripts", "DcsQvCull")).FullName;
        File.WriteAllLines(Path.Combine(module, "DcsQvCullPrefetch.log"), [Local(start.AddSeconds(4), "yyyy-MM-dd HH:mm:ss") + " prefetch fix started mode=skip window_ms=1000",
            .. Enumerable.Range(1, 250).Select(i => Local(start.AddSeconds(4 + i * 10), "yyyy-MM-dd HH:mm:ss") + $" calls/s={(i < 20 ? 0 : 150000 + i % 13 * 9000)} skipped={(i < 20 ? "0.0" : "99.4")}% pointers=1 imports=41 lookups=0 faults=0")]);
        // Its log (time of day only): all 18 optimizations on after a 95 s shader warm-up.
        const string all = " AllocSlabs=on BigPages=on FrameHeap=on TriCounter=on TaskClock=on TimerCache=on TexDedupe=on CbSkip=on CostWeights=on PartitionBoost=on ShadowInst=on ShadowBatch=on PlanAsync=on ShadowTexSkip=on ShadowRec=on GBufferRec=on SplitFilter=on Prefetch=on";
        var moduleLog = Path.Combine(module, "DcsQvCull.log");
        File.WriteAllLines(moduleLog, [Local(start.AddSeconds(2), "HH:mm:ss.fff") + " DcsQvCull loader started from DcsQvCull.dll",
            Local(start.AddSeconds(20), "HH:mm:ss.fff") + " features: 16 of 18 configured on;" + all.Replace("BigPages=on", "BigPages=idle(waiting)").Replace("ShadowRec=on", "ShadowRec=idle(starting)"),
            Local(start.AddSeconds(30), "HH:mm:ss.fff") + " warmup: shader variants compiling (40 keys queued, 4 in progress); shadow instancing, batching, the texture skip and the recorders are only partly active until done",
            Local(start.AddSeconds(125), "HH:mm:ss.fff") + " warmup: done after 95 s (cache: 30 hits, 14 compiled in this batch; 30 hits, 14 compiled since start)",
            .. Enumerable.Range(0, 40).Select(i => Local(start.AddSeconds(130 + i * 60), "HH:mm:ss.fff") + " features: 18 of 18 configured on;" + all),
            // 3D headphone audio running with the generic set, rendering 32 sounds at 0.21 ms per block (docs/BINAURAL_AUDIO.md, "Log lines the app reads").
            Local(start.AddSeconds(21), "HH:mm:ss.fff") + " audio: on (48000 Hz stereo, HRTF default: 2562 directions, head radius 9.1 cm, near field on, at most 48 sounds)",
            Local(start.AddSeconds(2400), "HH:mm:ss.fff") + " audio: running, 32 sounds, p99 0.21 ms per block (budget 25% of a block, about 2.50 ms at 10 ms), limit 48; fades in/out 40/8, fallbacks 0, refused 0, torn 0, pan solves 912 (median 900, mismatch 0), overruns 0; head pose on"]);
        File.SetLastWriteTimeUtc(moduleLog, end.AddSeconds(-30).UtcDateTime);
        var cheeky = Directory.CreateDirectory(Path.Combine(bin, "CheekyFoveatedDLSS")).FullName;
        var standalone = Path.Combine(cheeky, "CheekyFoveatedDLSS-Standalone.log"); var host = Path.Combine(cheeky, "CheekyFoveatedDLSS-Host.log");
        // Cheeky appends every session to the same logs, with the time of day only: an earlier session that failed and
        // toggled DLSS 5 off comes first and must not count.
        File.WriteAllLines(standalone, ["11:02:11.100 [T1200] Cheeky 0.5.3 Standalone initializing; runtime remains resident until game exit",
            "11:02:40.836 [T1200] DLSS-NR feature creation failed error=-1160773628",
            "14:31:24.334 [T26404] Cheeky 0.5.3 Standalone initializing; runtime remains resident until game exit",
            "14:35:40.836 [T31660] DLSS-NR runtime search path=bin\\CheekyFoveatedDLSS\\nvngx_dlssnr.dll error=0", "14:35:40.836 [T31660] DLSS-NR 310.8 feature-18 runtime initialized"]);
        File.WriteAllLines(host, ["11:02:11.000 Initializing standalone host", "11:20:00.000 DLSS-NR hotkey toggled enabled=no",
            "14:31:24.332 Initializing standalone host", "14:31:25.729 Host ready; waiting for game graphics. F8 opens settings.", "14:52:56.971 DLSS-NR hotkey toggled enabled=no", "14:53:10.551 DLSS-NR hotkey toggled enabled=yes"]);
        foreach (var file in new[] { standalone, host }) File.SetLastWriteTimeUtc(file, end.AddSeconds(-30).UtcDateTime);
        return new(null, pimax, Path.Combine(root, "profiles"), boost, bin);
    }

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
                // The viewer draws the page after the navigation has ended.
                await Task.Delay(2500);
                using var stream = new MemoryStream(); await view.CoreWebView2.CapturePreviewAsync(CoreWebView2CapturePreviewImageFormat.Png, stream);
                pictures.Add(stream.ToArray()); File.WriteAllBytes(output + $"-manual-{page}.png", stream.ToArray());
            }
            if (pictures.Any(p => p.Length < 20_000) || pictures[0].AsSpan().SequenceEqual(pictures[1]) || pictures[1].AsSpan().SequenceEqual(pictures[2])) throw new IOException("The user manual shows no page, or the same one for two sections.");
            log("User manual: opens at the cover, 5.4 and 8.4.");
        }
        finally { view.Close(); }
    }

    /// <summary>The documentation views (docs/screenshots) at 1320 × 920, 100 %: a new profile's default values with every
    /// feature checked on the Pimax route and Pimax Play running, then Launch DCS (offline: DCS is never started) for the
    /// applied Home and Recovery, then Back to stock DCS. Written next to <paramref name="output"/> under the names
    /// the documentation uses.</summary>
    private static async Task DocumentationViews(CoreWebView2 core, CoreWebView2Controller controller, ControlService service, string output, string? neural, Action<string> log)
    {
        var folder = Path.GetDirectoryName(output)!;
        async Task Step(string script)
        {
            await core.ExecuteScriptAsync("window.docStep='pending';Promise.resolve().then(()=>"+script+").then(()=>window.docStep='done',e=>window.docStep='error:'+e.message)");
            for (var wait = 0; wait < 1000 && await core.ExecuteScriptAsync("window.docStep") == "\"pending\""; wait++) await Task.Delay(20);
            var result = JsonSerializer.Deserialize<string>(await core.ExecuteScriptAsync("window.docStep"));
            if (result != "done") throw new IOException("Documentation step failed: " + script + " → " + result);
        }
        async Task Shot(string name, string? page, string prepare = "")
        {
            if (page is not null) await core.ExecuteScriptAsync("window.dcsUi.navigate("+JsonSerializer.Serialize(page)+");");
            await core.ExecuteScriptAsync("document.getElementById('toast').hidden=true;" + prepare);
            await Task.Delay(700);
            var overflow = await core.ExecuteScriptAsync("document.documentElement.scrollWidth>innerWidth");
            if (overflow != "false") throw new IOException("Documentation view overflows: " + name);
            var path = Path.Combine(folder, name + ".png"); await using (var stream = File.Create(path)) await core.CapturePreviewAsync(CoreWebView2CapturePreviewImageFormat.Png, stream);
            log("Documentation view: " + path);
        }
        controller.Bounds = new System.Drawing.Rectangle(0, 0, 1320, 920); controller.RasterizationScale = 1;
        // An RTX 50 card, so the DLSS page shows NVIDIA's original runtime as usable (not "will not apply").
        GpuInfo.Adapters = () => [new(DemoGpu, "NVIDIA", "32.0.15.0")];
        // Pimax Play running; a new profile's default values with every feature checked on the Pimax route (Engine Optimizations too).
        Readiness.ActiveRouteProvider = () => new(null, "Pimax Play is running and SteamVR is not. Choose Pimax headset, or start SteamVR for Pimax through SteamVR.", TrackingKind.Unknown);
        if (neural is not null) await Step("window.dcsUi.saveRuntime("+JsonSerializer.Serialize(neural)+")");
        await Step("(()=>{const ui=window.dcsUi;ui.adoptDraft({profile:ui.withFeatures("+JsonData.ProfileNode(new VrProfile()).ToJsonString()+",{route:'Pimax',features:{engine:true,quad:true,dlss:true,framegen:true,boost:true}})});"
            + "return ui.run('refresh',ui.draft());})()");
        await Step("window.dcsUi.refreshBoostPlan ? window.dcsUi.refreshBoostPlan() : null");
        // Two presets, the second one active: the Presets page, and the Preset button on Home.
        await Step("window.dcsUi.run('presetDelete',{name:'Heavy mission'})");
        await Step("window.dcsUi.run('presetSave',{name:'Day flying',replace:true})");
        await Step("(()=>{" + EditField + "edit('colorMode','Enhanced');edit('nightVision',true);edit('glare',true);edit('frameGenFactor','2');})()");
        await Step("window.dcsUi.run('presetSave',{name:'Night flying',replace:true})");
        await Shot("presets", "presets");
        await Step("window.dcsUi.run('presetLoad',{name:'Day flying'})");
        await Shot("overview-changes-apply", "home");
        await Shot("quad-views-pimax-play", "quad", "(b=>{if(b)b.scrollIntoView({block:'center'});})(document.getElementById('pimaxFovea'));");
        await Shot("dlss5-runtime-file", "dlss5");
        await Shot("framegen-auto-2x-3x", "framegen");
        // Generated picture and DCS frame limit, the lower Frame generation page.
        await Shot("framegen-image-quality", "framegen", CloseFolds() + ScrollTo("group-fgimage", "start"));
        // Quad Views' Advanced open: the eye-tracking settings, then the focus edge's.
        await Shot("quad-views-eye-tracking", "quad", CloseFolds() + OpenFoldOf("quadLostGazeEase") + ScrollTo("more-quad", "start"));
        await Shot("quad-views-hide-edge", "quad", CloseFolds() + OpenFoldOf("quadGazeGlideMs") + ScrollTo("setting-quadGazeGlideMs", "start"));
        await Shot("lights-fix", "lights", CloseFolds() + ScrollTo("setting-evenLightsCity"));
        await Shot("lights-compare", "lights", "document.querySelector('#setting-evenLightsCity .compare-open').click();");
        await Shot("lights-compare-stars", null, "document.getElementById('compareClose').click();document.querySelector('#setting-evenLightsStars .compare-open').click();");
        await Shot("flight-helpers", "helpers", "document.getElementById('compareClose').click();(b=>{if(b.getAttribute('aria-expanded')!=='true')b.click();})(document.querySelector('#setting-frameGenLowMemory .more-toggle'));" + ScrollTo("setting-freeVram", "start"));
        await Step("(()=>{" + CloseFolds() + EditField + "edit('farDepth',true);edit('colorMode','Enhanced');})()");
        await Shot("perception", "far", "");
        await Shot("visual-realism", "color", "");
        await Step("(()=>{" + EditField + "edit('farDepth',false);edit('colorMode','Off');})()");
        await Shot("engine-optimizations", "engine");
        await Shot("cpu-boost-plan", "boost");
        // The Audio page with 3D headphone audio on (default ears, Cockpit space Subtle) before launch; then off again.
        await Step("(()=>{" + EditField + "edit('binauralAudio',true);})()");
        await Shot("audio-on", "audio", "document.getElementById('scrollArea').scrollTop=0;");
        await Step("(()=>{" + EditField + "edit('binauralAudio',false);})()");
        await Step("window.dcsUi.run('checkReadiness')");
        await Shot("checks", "checks");
        await Shot("framegen-hotkey-capture", "keys", "(()=>{const key=document.getElementById('input-diagnosticOverlayKey');key.click();window.dispatchEvent(new KeyboardEvent('keydown',{keyCode:17,ctrlKey:true,shiftKey:true,bubbles:true,cancelable:true}));document.getElementById('setting-diagnosticOverlayKey').scrollIntoView({block:'center'});})()");
        await core.ExecuteScriptAsync("window.dispatchEvent(new KeyboardEvent('keydown',{keyCode:27,bubbles:true,cancelable:true}));");
        await core.ExecuteScriptAsync("window.dcsUi.navigate('home');window.setupWizard.open(); window.setupWizard.choose({route:'Pimax',features:{quad:true,dlss:true,framegen:true,boost:true}});");
        await Shot("guided-setup-choose", null);
        await Step("window.setupWizard.next()");
        await Shot("guided-setup-check", null);
        await core.ExecuteScriptAsync("document.getElementById('setupClose').click()");
        // Launch DCS (the offline host stops after the launch contract check), then the applied state.
        await Step("window.dcsUi.run('launch')");
        await Step("window.dcsUi.run('refresh',window.dcsUi.draft())");
        await Shot("overview-last-flight", "home");
        // The Last flight card at the top of the Overview's scroll area (the Sound row pushes it below the fold).
        await Shot("overview-last-flight-card", "flight");
        await core.ExecuteScriptAsync("document.getElementById('scrollArea').scrollTop=0;");
        await Shot("recovery-original-files", "stock", "(f=>{if(f)f.open=true;})(document.getElementById('originalFiles'));");
        await Step("window.dcsUi.run('restore')");
        if (service.Originals.Status() is not { Count: 0, Current: null }) throw new IOException("The documentation fixture was not restored.");
    }

    /// <summary>The feature video's stills: the neutral demo layout at 1920 × 1080 (1600 × 900 at 120 %), every feature
    /// on (Depth boost and Far depth included), each page as a pilot sees it, then Launch DCS and Back to stock DCS.</summary>
    private static async Task VideoViews(CoreWebView2 core, CoreWebView2Controller controller, ControlService service, string output, string? neural, Action<string> log)
    {
        var folder = Path.GetDirectoryName(output)!;
        // The runtime file for the views alone (DCSVR_VIDEO_NEURAL_PATH), when the smoke itself runs without one.
        neural ??= Environment.GetEnvironmentVariable("DCSVR_VIDEO_NEURAL_PATH");
        async Task Step(string script)
        {
            await core.ExecuteScriptAsync("window.docStep='pending';Promise.resolve().then(()=>"+script+").then(()=>window.docStep='done',e=>window.docStep='error:'+e.message)");
            for (var wait = 0; wait < 1000 && await core.ExecuteScriptAsync("window.docStep") == "\"pending\""; wait++) await Task.Delay(20);
            var result = JsonSerializer.Deserialize<string>(await core.ExecuteScriptAsync("window.docStep"));
            if (result != "done") throw new IOException("Video step failed: " + script + " → " + result);
        }
        async Task Shot(string name, string? page, string prepare = "")
        {
            if (page is not null) await core.ExecuteScriptAsync("window.dcsUi.navigate("+JsonSerializer.Serialize(page)+");");
            await core.ExecuteScriptAsync("document.getElementById('toast').hidden=true;document.getElementById('scrollArea').scrollTop=0;" + prepare);
            await Task.Delay(300);
            // Always 1920 pixels wide, whatever the desktop's display scaling does to the window's own capture.
            var view = JsonSerializer.Deserialize<double[]>(await core.ExecuteScriptAsync("[innerWidth,innerHeight,devicePixelRatio]"))!;
            var shot = await core.CallDevToolsProtocolMethodAsync("Page.captureScreenshot", JsonSerializer.Serialize(new { format = "png", clip = new { x = 0, y = 0, width = view[0], height = view[0] * 9 / 16, scale = 1920 / (view[0] * view[2]) } }));
            var path = Path.Combine(folder, name + ".png"); await File.WriteAllBytesAsync(path, Convert.FromBase64String(JsonDocument.Parse(shot).RootElement.GetProperty("data").GetString()!));
            log($"Video view: {path} ({view[0]} × {view[1]} CSS px)");
        }
        const string Edit = EditField;
        // An RTX 50 card, so the DLSS page shows NVIDIA's original runtime as usable (not "will not apply").
        GpuInfo.Adapters = () => [new(DemoGpu, "NVIDIA", "32.0.15.0")];
        controller.Bounds = new System.Drawing.Rectangle(0, 0, 1600, 900);
        var scaled = controller as CoreWebView2Controller; scaled.RasterizationScale = 1.2; scaled.ShouldDetectMonitorScaleChanges = false;
        Readiness.ActiveRouteProvider = () => new(null, "Pimax Play is running and SteamVR is not. Choose Pimax headset, or start SteamVR for Pimax through SteamVR.", TrackingKind.Unknown);
        if (neural is not null) await Step("window.dcsUi.saveRuntime("+JsonSerializer.Serialize(neural)+")");
        // Stock first: a new profile with nothing on, as at the first start.
        await Step("(()=>{const ui=window.dcsUi;ui.adoptDraft({profile:ui.withFeatures("+JsonData.ProfileNode(new VrProfile()).ToJsonString()+",{route:'Pimax',features:{}})});return ui.run('refresh',ui.draft());})()");
        await Shot("v-overview-stock", "home");
        // The features ticked one at a time in the right panel, for the video's click-through.
        var steps = new[] { "engine:true", "engine:true,boost:true", "engine:true,boost:true,quad:true", "engine:true,boost:true,quad:true,dlss:true", "engine:true,boost:true,quad:true,dlss:true,framegen:true" };
        for (var step = 0; step < steps.Length; step++)
        {
            await Step("(()=>{const ui=window.dcsUi;ui.adoptDraft({profile:ui.withFeatures("+JsonData.ProfileNode(new VrProfile()).ToJsonString()+",{route:'Pimax',features:{"+steps[step]+"}})});return ui.run('refresh',ui.draft());})()");
            await Shot($"v-step{step + 1}", "overview");
        }
        // Depth boost off, then on, on the Perception page.
        await Shot("v-depth-off", "depthboost", "(c=>{if(c)c.scrollIntoView({block:'start'});})(document.getElementById('group-depthboost'));");
        // Then every feature, Depth boost and Far depth included.
        await Step("(()=>{const ui=window.dcsUi;ui.adoptDraft({profile:ui.withFeatures("+JsonData.ProfileNode(new VrProfile()).ToJsonString()+",{route:'Pimax',features:{engine:true,boost:true,quad:true,dlss:true,framegen:true}})});return ui.run('refresh',ui.draft());})()");
        await Step("(()=>{"+Edit+"edit('depthBoost',true);edit('farDepth',true);edit('peripheryStability',true);})()");
        await Step("window.dcsUi.refreshBoostPlan ? window.dcsUi.refreshBoostPlan() : null");
        await Shot("v-overview", "home");
        await Shot("v-guide", "guide");
        await Shot("v-guide-perception", "guide", "(s=>{if(s)s.scrollIntoView({block:'start'});})(document.getElementById('featureGuide'));");
        await Shot("v-engine", "engine");
        await Shot("v-boost", "boost");
        await Shot("v-foveation", "quad");
        await Shot("v-framegen", "framegen");
        await Shot("v-dlss", "dlss5");
        await Shot("v-perception", "pupil");
        await Shot("v-perception-depth", "depthboost", "(c=>{if(c)c.scrollIntoView({block:'start'});})(document.getElementById('group-depthboost'));");
        await Shot("v-osd", "keys");
        await Step("window.dcsUi.run('checkReadiness')");
        await Shot("v-checks", "checks");
        // The 0.6 update video (v06-*): the reworked pages, Visual realism off (reasons shown), then on; put back after.
        // Frame limit left on Keep (the default): with Only when needed it is set to the refresh rate (0.6.2).
        await Shot("v06-framegen", "framegen");
        await Shot("v06-framegen-hud", "framegen", "(s=>{if(s)s.scrollIntoView({block:'center'});})(document.getElementById('setting-frameGenHudSymbology'));");
        await Shot("v06-engine", "engine");
        await Shot("v06-quad", "quad");
        await Shot("v06-inflight", "keys");
        await Shot("v06-support", "support");
        await Shot("v06-visual-off", "color");
        await Step("(()=>{"+Edit+"edit('colorMode','Fix');})()");
        await Shot("v06-visual-fix", "color");
        await Step("(()=>{"+Edit+"edit('colorMode','Enhanced');edit('panelGamut',1);edit('gVision',true);edit('peripheryDlssPreset','E');})()");
        await Shot("v06-visual", "color");
        await Shot("v06-dlss-periphery", "dlss", "(c=>{if(c)c.scrollIntoView({block:'start'});})(document.getElementById('setting-focusDlssPreset'));");
        await Step("(()=>{"+Edit+"edit('colorMode','Off');edit('panelGamut',0);edit('gVision',false);edit('peripheryDlssPreset','Off');edit('fpsLimit','Preserve');})()");
        await Video07(Step, Shot, Edit);
        await Video075(Step, Shot, Edit);
        // The tutorial video (vt-*): DCS & headset with Read settings from this PC, and Guided setup's first step.
        await Shot("vt-setup", "dcs");
        await core.ExecuteScriptAsync("window.dcsUi.navigate('home');window.setupWizard.open(); window.setupWizard.choose({route:'Pimax',features:{quad:true,dlss:true,framegen:true,boost:true}});");
        await Shot("vt-guided", null);
        await core.ExecuteScriptAsync("document.getElementById('setupClose').click()");
        // The manual's Presets page: two presets, the second one active (as in DocumentationViews).
        await Step("window.dcsUi.run('presetDelete',{name:'Heavy mission'})");
        await Step("window.dcsUi.run('presetSave',{name:'Day flying',replace:true})");
        await Step("window.dcsUi.run('presetSave',{name:'Night flying',replace:true})");
        await Shot("vt-presets", "presets");
        await Step("window.dcsUi.run('launch')");
        await Step("window.dcsUi.run('refresh',window.dcsUi.draft())");
        await Shot("v-overview-applied", "home");
        await Shot("v-recovery", "stock", "(f=>{if(f)f.open=true;})(document.getElementById('originalFiles'));");
        await Video07Applied(Step, Shot, log);
        await Step("window.dcsUi.run('restore')");
        await Shot("v-recovery-restored", "stock");
        if (service.Originals.Status() is not { Count: 0, Current: null }) throw new IOException("The video fixture was not restored.");
    }

    /// <summary>The presentation film's app pictures: 3840 × 2160, the states before and after each click, and next to each
    /// picture a JSON list of where every control sits (in picture pixels), so a drawn cursor lands exactly on it.</summary>
    private static async Task PresentationViews(CoreWebView2 core, CoreWebView2Controller controller, ControlService service, string output, string? neural, Action<string> log)
    {
        var folder = Path.GetDirectoryName(output)!;
        neural = Environment.GetEnvironmentVariable("DCSVR_VIDEO_NEURAL_PATH") ?? neural;
        async Task Step(string script)
        {
            await core.ExecuteScriptAsync("window.docStep='pending';Promise.resolve().then(()=>"+script+").then(()=>window.docStep='done',e=>window.docStep='error:'+e.message)");
            for (var wait = 0; wait < 1000 && await core.ExecuteScriptAsync("window.docStep") == "\"pending\""; wait++) await Task.Delay(20);
            var result = JsonSerializer.Deserialize<string>(await core.ExecuteScriptAsync("window.docStep"));
            if (result != "done") throw new IOException("Presentation step failed: " + script + " → " + result);
        }
        async Task Shot(string name, string? page, string prepare = "document.getElementById('scrollArea').scrollTop=0;")
        {
            if (page is not null) await core.ExecuteScriptAsync("window.dcsUi.navigate("+JsonSerializer.Serialize(page)+");");
            await core.ExecuteScriptAsync("document.getElementById('toast').hidden=true;" + prepare);
            await Task.Delay(350);
            var view = JsonSerializer.Deserialize<double[]>(await core.ExecuteScriptAsync("[innerWidth,innerHeight,devicePixelRatio]"))!;
            var shot = await core.CallDevToolsProtocolMethodAsync("Page.captureScreenshot", JsonSerializer.Serialize(new { format = "png", clip = new { x = 0, y = 0, width = view[0], height = view[0] * 9 / 16, scale = 3840 / (view[0] * view[2]) } }));
            await File.WriteAllBytesAsync(Path.Combine(folder, name + ".png"), Convert.FromBase64String(JsonDocument.Parse(shot).RootElement.GetProperty("data").GetString()!));
            var places = JsonSerializer.Deserialize<string>(await core.ExecuteScriptAsync("(()=>{const k=3840/innerWidth,out=[];for(const e of document.querySelectorAll('button,summary,[id^=setting-],[id^=input-],[id^=featureCheck],h1,h2,.block,.feature')){const r=e.getBoundingClientRect();if(r.width<2||r.height<2||r.bottom<0||r.top>innerHeight)continue;out.push({tag:e.tagName.toLowerCase(),id:e.id||undefined,text:(e.innerText||'').trim().replace(/\\s+/g,' ').slice(0,60)||undefined,x:Math.round(r.x*k),y:Math.round(r.y*k),w:Math.round(r.width*k),h:Math.round(r.height*k)});}return JSON.stringify(out);})()"))!;
            await File.WriteAllTextAsync(Path.Combine(folder, name + ".json"), places);
            log($"Presentation view: {name} ({view[0]} × {view[1]} CSS px at {view[2]})");
        }
        Task Edits(string calls) => Step("(()=>{" + EditField + calls + "})()");
        Task Features(string route, string features) => Step("(()=>{const ui=window.dcsUi;ui.adoptDraft({profile:ui.withFeatures("+JsonData.ProfileNode(new VrProfile { RefreshFromHeadset = false, HeadsetRefreshHz = 90 }).ToJsonString()+",{route:'"+route+"',features:{"+features+"}})});return ui.run('refresh',ui.draft());})()");
        GpuInfo.Adapters = () => [new(DemoGpu, "NVIDIA", "32.0.15.0")];
        controller.Bounds = new System.Drawing.Rectangle(0, 0, 3840, 2160);
        var scaled = controller as CoreWebView2Controller; scaled.RasterizationScale = 2.88; scaled.ShouldDetectMonitorScaleChanges = false;
        Readiness.ActiveRouteProvider = () => new(null, "Pimax Play is running and SteamVR is not. Choose Pimax headset, or start SteamVR for Pimax through SteamVR.", TrackingKind.Unknown);
        if (neural is not null) await Step("window.dcsUi.saveRuntime("+JsonSerializer.Serialize(neural)+")");
        await Features("Pimax", "");
        await core.ExecuteScriptAsync("window.dcsUi.navigate('home');");
        // The side cards hold this fixture's own placeholder texts: closed with their × as a user would.
        foreach (var card in new[] { "news", "video", "tip" }) await core.ExecuteScriptAsync("document.querySelector('[data-hide-card=" + card + "]')?.click();");
        await Shot("p-home-0-off", "home");
        string[] order = ["engine:true", "boost:true", "quad:true", "dlss:true", "framegen:true"];
        string[] names = ["engine", "boost", "quad", "dlss5", "framegen"];
        for (var step = 0; step < order.Length; step++) { await Features("Pimax", string.Join(",", order[..(step + 1)])); await Shot($"p-home-{step + 1}-{names[step]}", "overview"); }
        await Features("Desktop", "engine:true,boost:true"); await Shot("p-home-only", "home");
        await Features("Pimax", string.Join(",", order));
        await Shot("p-engine", "engine");
        await Shot("p-engine-parts", "engine", CloseFolds() + OpenFoldOf("engineGBufferRecorder"));
        await Shot("p-engine-gpu", "engine", CloseFolds() + OpenFoldOf("engineAsubGpuGrid"));
        await Step("window.dcsUi.refreshBoostPlan ? window.dcsUi.refreshBoostPlan() : null"); await Shot("p-boost-plan", "boost", "document.getElementById('scrollArea').scrollTop=99999;");
        await Edits("edit('gaze','EyeTracked');"); await Shot("p-quad-eyes", "quad", CloseFolds() + "document.getElementById('scrollArea').scrollTop=0;");
        await Edits("edit('gaze','Fixed');"); await Shot("p-quad-fixed", "quad");
        await Edits("edit('gaze','EyeTracked');"); await Shot("p-quad-eyetracking", "quad", OpenFoldOf("quadLostGazeEase") + ScrollTo("setting-gaze", "start"));
        await core.ExecuteScriptAsync("{const b=document.querySelector('.saved-runtime-head b'),s=document.querySelector('.saved-runtime-head small');if(b)b.textContent=b.textContent.replace(/ · from .*/,'');if(s)s.textContent=s.textContent.replace(/^Kept at .*? · /,'');}"); await Shot("p-dlss", "dlss5");
        await Edits("edit('dlssImprovements',false);"); await Shot("p-improve-off", "dlss", CloseFolds() + ScrollTo("setting-dlssImprovements"));
        await Edits("edit('dlssImprovements',true);"); await Shot("p-improve-on", null, OpenFoldOf("dlssEdgeRepairLight") + ScrollTo("setting-dlssImprovements"));
        await Edits("edit('dlssImprovements',false);");
        foreach (var (factor, value) in new[] { ("Auto", 0), ("X2", 2), ("X3", 3), ("Native", 1) })
            { await Edits("edit('frameGenFactor'," + value + ");"); await Shot("p-framegen-" + factor.ToLowerInvariant(), "framegen"); }
        await Edits("edit('frameGenFactor',0);"); await Shot("p-framegen-image", "framegen", CloseFolds() + "document.getElementById('scrollArea').scrollTop=99999;");
        await Edits("edit('frameGenHelmetSymbols','Off');"); await Shot("p-helmet-off", null, ""); await Edits("edit('frameGenHelmetSymbols','Best');"); await Shot("p-helmet-best", null, "");
        foreach (var mode in new[] { "Off", "Fix", "Enhanced" }) { await Edits("edit('colorMode','" + mode + "');"); await Shot("p-color-" + mode.ToLowerInvariant(), "visual"); }
        await Shot("p-tune-a", "color", OpenFoldOf("colorEnhancedSaturation") + ScrollTo("setting-colorEnhancedNightEv"));
        await Edits("edit('colorEnhancedNightEv',0.5);"); await Shot("p-tune-b", null, "");
        await Edits("edit('colorEnhancedSaturation',1.05);"); await Shot("p-tune-c", null, "");
        await Edits("edit('colorEnhancedWarmth',0.6);"); await Shot("p-tune-d", null, "");
        await Edits("edit('colorEnhancedNightEv',0);edit('colorEnhancedSaturation',1.15);edit('colorEnhancedWarmth',0.35);");
        await Edits("edit('gVision',true);"); await Shot("p-gvision", "gvision"); await Edits("edit('gVision',false);edit('colorMode','Off');");
        await Shot("p-depth-off", "pupil");
        await Edits("edit('farDepth',true);"); await Shot("p-depth-far", "far", "document.getElementById('scrollArea').scrollTop=99999;");
        await Edits("edit('depthBoost',true);"); await Shot("p-depth-boost", "depthboost", ScrollTo("group-depthboost", "start"));
        await Edits("edit('depthBoost',false);edit('farDepth',false);");
        await Shot("p-audio-off", "audio"); await Edits("edit('binauralAudio',true);"); await Shot("p-audio-on", "audio"); await Edits("edit('binauralAudio',false);");
        await Shot("p-keys", "keys");
        await Step("(()=>{const ui=window.dcsUi,d=ui.draft();ui.adoptDraft({profile:{...(d.profile??d),frameGenModeKey:'joy:1234:5678:5'}});})()"); await Shot("p-keys-stick", "keys"); await Features("Pimax", string.Join(",", order));
        await Edits("edit('freeVram',true);edit('freeVramApps','browser\\nmusic player\\nscreen recorder');"); await Shot("p-boost", "boost");
        await Edits("edit('freeVram',false);");
        // As while DCS flies: the test suite's buttons available (no DCS runs here).
        await Shot("p-engine-suite", "engine", "document.getElementById('engineSuiteNote').hidden=true;document.querySelectorAll('#engineSuiteNote ~ * button, #engineSuiteNote ~ button').forEach(b=>b.disabled=false);");
        await Features("VirtualDesktop", "engine:true,boost:true,quad:true,framegen:true"); await Shot("p-quest-home", "home"); await Shot("p-quest-quad", "quad", CloseFolds() + "document.getElementById('scrollArea').scrollTop=0;");
        await Features("Pimax", string.Join(",", order));
        await core.ExecuteScriptAsync("window.setupWizard.open(); window.setupWizard.choose({route:'Desktop',features:{boost:true}});"); await Shot("p-guided-monitor", null);
        Readiness.ActiveRouteProvider = () => new(RuntimeKind.VirtualDesktop, "Virtual Desktop is running and VDXR is the active OpenXR runtime.", TrackingKind.Unknown); await Step("window.dcsUi.run('refresh',window.dcsUi.draft())");
        await core.ExecuteScriptAsync("window.setupWizard.choose({route:'VirtualDesktop',features:{quad:true,framegen:true,boost:true}});"); await Shot("p-guided-quest", null);
        Readiness.ActiveRouteProvider = () => new(null, "Pimax Play is running and SteamVR is not. Choose Pimax headset, or start SteamVR for Pimax through SteamVR.", TrackingKind.Unknown); await core.ExecuteScriptAsync("document.getElementById('setupClose').click()");
        await Features("Pimax", string.Join(",", order));
        await core.ExecuteScriptAsync("window.dcsUi.navigate('home');window.setupWizard.open(); window.setupWizard.choose({route:'Pimax',features:{quad:true,dlss:true,framegen:true,boost:true}});"); await Shot("p-guided-1", null);
        await core.ExecuteScriptAsync("window.setupWizard.choose({features:{dlss:false}})"); await Step("window.setupWizard.next()"); await Shot("p-guided-2", null); await core.ExecuteScriptAsync("document.getElementById('setupClose').click()");
        await Step("window.dcsUi.run('checkReadiness')"); await Shot("p-checks", "checks");
        foreach (var preset in new[] { "Heavy mission", "Day", "Night" }) await Step("window.dcsUi.run('presetSave',{name:'" + preset + "',replace:true})");
        await Shot("p-presets", "presets");
        await Step("window.dcsUi.run('presetLoad',{name:'Heavy mission'})"); await Shot("p-presets-heavy", "presets"); await Step("window.dcsUi.run('presetLoad',{name:'Night'})");
        await Step("window.dcsUi.run('launch')"); await Step("window.dcsUi.run('refresh',window.dcsUi.draft())");
        await Shot("p-home-applied", "home"); await Shot("p-last-flight", "flight");
        await Shot("p-engine-ready", "engine", CloseFolds()); await Shot("p-engine-ready-parts", "engine", CloseFolds() + OpenFoldOf("engineGBufferRecorder"));
        await Shot("p-engine-ready-suite", "engine", CloseFolds() + "document.getElementById('engineSuiteNote').hidden=true;document.querySelectorAll('#engineSuiteNote ~ * button, #engineSuiteNote ~ button').forEach(b=>b.disabled=false);");
        await Shot("p-support", "support");
        await Shot("p-stock", "stock", "(f=>{if(f)f.open=true;})(document.getElementById('originalFiles'));");
        await Step("window.dcsUi.run('restore')"); await Shot("p-stock-done", "stock");
        if (service.Originals.Status() is not { Count: 0, Current: null }) throw new IOException("The presentation fixture was not restored.");
    }

    /// <summary>The demo PC's graphics card in the documentation and video views: an RTX 50, where NVIDIA's original DLSS 5
    /// runtime runs (the smoke itself keeps the verified pipeline's RTX 4090).</summary>
    private const string DemoGpu = "NVIDIA GeForce RTX 5080";
    /// <summary>JavaScript: open the folds that hold a setting's row (the setting's own fold first, then any around it).</summary>
    private static string OpenFoldOf(string path) => "(()=>{const f=window.dcsUi.fields.find(x=>x.path==='"+path+"');for(let b=f.element.closest('details');b;b=b.parentElement.closest('details'))b.open=true;})();";
    /// <summary>JavaScript: scroll an element into view by id.</summary>
    private static string ScrollTo(string id, string block = "center") => "(s=>{if(s)s.scrollIntoView({block:'"+block+"'});})(document.getElementById('"+id+"'));";
    /// <summary>JavaScript: <c>edit(path, value)</c> sets a setting's input as a click or typing would.</summary>
    private const string EditField = "const edit=(path,value)=>{const f=window.dcsUi.fields.find(x=>x.path===path);if(f.type==='toggle')f.input.checked=value;else f.input.value=value;f.input.dispatchEvent(new Event(f.type==='toggle'||f.type==='select'?'change':'input',{bubbles:true}));};";
    /// <summary>JavaScript: close every fold of a page.</summary>
    private static string CloseFolds() => "document.querySelectorAll('#pages details').forEach(d=>d.open=false);";

    /// <summary>The 0.7.5 release video's stills (v075-*): the new GPU savings, Low light only, Horizontal offset and
    /// Keep VectorXR head rotation; every edit put back.</summary>
    private static async Task Video075(Func<string, Task> step, Func<string, string?, string, Task> shot, string edit)
    {
        Task Edits(string calls) => step("(()=>{"+edit+calls+"})()");
        await step("(()=>{window.dcsUi.navigate('engine');return new Promise(r=>setTimeout(r,900));})()");
        await shot("v075-engine-gpusavings", null, "setTimeout(()=>{" + OpenFoldOf("engineAsubGpuGrid") + "window.dcsUi.fields.find(x=>x.path==='engineBillboardSpread').element.scrollIntoView({block:'start'});},120);");
        await Edits("edit('dlssImprovements',true);edit('dlssEdgeRepair',true);");
        await shot("v075-dlss-lowlight", "dlss", CloseFolds() + OpenFoldOf("dlssEdgeRepairLight") + ScrollTo("setting-dlssEdgeRepairLight"));
        await Edits("edit('gaze','Fixed');edit('foveaSource','Profile');edit('pimaxHorizontalOffset',-20);");
        await shot("v075-quad-hoffset", "quad", CloseFolds() + ScrollTo("setting-pimaxHorizontalOffset"));
        await Edits("edit('pimaxHorizontalOffset',0);edit('foveaSource','PimaxPlay');edit('gaze','EyeTracked');");
        await Edits("edit('keepVectorXrHeadRotation',true);");
        await shot("v075-vectorxr", "addons", ScrollTo("setting-keepVectorXrHeadRotation"));
        await Edits("edit('keepVectorXrHeadRotation',false);");
    }

    /// <summary>The 0.7 release video's stills (v07-*, artifacts/video/STILLS-TODO.md "0.7 video, round 6"), on the Pimax
    /// profile with every feature: the new switches and folds, the Quest 3 VD route, then everything put back.</summary>
    private static async Task Video07(Func<string, Task> step, Func<string, string?, string, Task> shot, string edit)
    {
        Task Edits(string calls) => step("(()=>{"+edit+calls+"})()");
        // Foveated frame generation right under Only when needed, the page scrolled so Method is the first row.
        await Edits("edit('frameGen','Nvidia');edit('frameGenFactor','Auto');edit('frameGenAdaptiveCadence',true);edit('frameGenFoveated',true);");
        await shot("v07-framegen-foveated", "framegen", CloseFolds() + ScrollTo("setting-frameGen", "start"));
        // Its Advanced fold: Stop generating, Smoothness buffer, Both eyes at once.
        await shot("v07-framegen-advanced", "framegen", CloseFolds() + OpenFoldOf("frameGenParallelEyes") + ScrollTo("setting-frameGenParallelEyes"));
        await Edits("edit('smoothCursor',true);");
        await shot("v07-framegen-cursor", "framegen", CloseFolds() + ScrollTo("setting-smoothCursor"));
        await Edits("edit('smoothCursor',false);");
        // Quad Views, eye tracked: Hide the focus edge with its Fine-tune fold closed, then open, then Eye-tracking options.
        await Edits("edit('gaze','EyeTracked');edit('quadHideFocusEdge',true);edit('peripheryStability',true);");
        await shot("v07-quad-hide-edge", "quad", CloseFolds() + ScrollTo("setting-quadHideFocusEdge"));
        await shot("v07-quad-finetune", "quad", CloseFolds() + OpenFoldOf("quadGazeGlideMs") + ScrollTo("setting-quadEdgeMatch"));
        await shot("v07-quad-eyetracking", "quad", CloseFolds() + OpenFoldOf("quadLostGazeEase") + ScrollTo("setting-quadSaccadeTail"));
        // The Engine page renders again once its status is read: open the fold after that.
        await step("(()=>{window.dcsUi.navigate('engine');return new Promise(r=>setTimeout(r,900));})()");
        await shot("v07-engine-gpusavings", null, "setTimeout(()=>{" + OpenFoldOf("engineWaterSkip") + "window.dcsUi.fields.find(x=>x.path==='engineWaterSkip').element.closest('details').scrollIntoView({block:'center'});},120);");
        await Edits("edit('neuralBrightnessMatch',true);");
        await shot("v07-dlss-match", "dlss5", OpenFoldOf("neuralBrightnessMatch") + ScrollTo("setting-neuralBrightnessMatch"));
        await Edits("edit('neuralBrightnessMatch',false);edit('foveaSource','Profile');edit('pimaxVerticalOffset',-20);");
        await shot("v07-quad-vertical-offset", "quad", CloseFolds() + ScrollTo("setting-pimaxVerticalOffset"));
        await Edits("edit('pimaxVerticalOffset',0);edit('foveaSource','PimaxPlay');");
        // Pimax Play on its Balanced preset (runtime_quadviews_rendering_level 1) for one shot, then the fixture's Custom values again.
        var pimax = PimaxFovea.SettingsPath; var saved = File.ReadAllText(pimax);
        File.WriteAllText(pimax, saved.Replace("\"piplay_quadviews_fine_type\":", "\"runtime_quadviews_rendering_level\":1,\"piplay_quadviews_fine_type\":"));
        await step("window.dcsUi.rereadPimax(false)");
        await shot("v07-quad-pimax-preset", "quad", CloseFolds() + ScrollTo("pimaxFovea"));
        File.WriteAllText(pimax, saved);
        await step("window.dcsUi.rereadPimax(false)");
        // Go back as after an update from 0.6.6 (0.6.7 was never published), without the fixture's newer release.
        await step("(async()=>{const ui=window.dcsUi;const s=await ui.request('updateStatus',{simulatePrevious:'0.6.6-preview'});ui.updates={...s,update:null};ui.renderUpdates();})()");
        await shot("v07-support-goback", "support", "window.dcsUi.renderUpdates();");
        // A DCS stuck in the background, in the top bar of another page.
        await step("(async()=>{const ui=window.dcsUi;await ui.request('dcsStatus',{simulate:true,stuck:'NoWindow'});await ui.pollDcs();})()");
        await shot("v07-topbar-end-dcs", "framegen", CloseFolds());
        await step("(async()=>{const ui=window.dcsUi;await ui.request('dcsStatus',{simulate:false});await ui.request('dcsStatus',{stuck:null});await ui.pollDcs();ui.state.dcsRunning=false;ui.refreshWorkflow();})()");
        // Quest 3 through Virtual Desktop: the route in the top bar, its fixed focus with Hide the focus edge.
        await step("(()=>{const ui=window.dcsUi;ui.adoptDraft({profile:ui.withFeatures("+JsonData.ProfileNode(new VrProfile()).ToJsonString()+",{route:'VirtualDesktop',features:{engine:true,boost:true,quad:true,framegen:true}})});return ui.run('refresh',ui.draft());})()");
        await shot("v07-vd-overview", "home", "");
        await shot("v07-vd-quad", "quad", CloseFolds() + ScrollTo("setting-pimaxHorizontalFov"));
        // Back to the Pimax profile with every feature, as before, for the shots that follow.
        await step("(()=>{const ui=window.dcsUi;ui.adoptDraft({profile:ui.withFeatures("+JsonData.ProfileNode(new VrProfile()).ToJsonString()+",{route:'Pimax',features:{engine:true,boost:true,quad:true,dlss:true,framegen:true}})});return ui.run('refresh',ui.draft());})()");
        await Edits("edit('depthBoost',true);edit('farDepth',true);edit('peripheryStability',true);edit('fpsLimit','Preserve');");
    }

    /// <summary>The 0.7 video's stills after Launch DCS (offline): Quad Views with its folds closed while DCS "runs" with
    /// Live on (LIVE tags), and the Checks "DCS version" line from a module log written into the demo root only.</summary>
    private static async Task Video07Applied(Func<string, Task> step, Func<string, string?, string, Task> shot, Action<string> log)
    {
        await step("(async()=>{const ui=window.dcsUi;await ui.request('dcsStatus',{simulate:true});await ui.pollDcs();await ui.run('refresh',ui.draft());ui.refreshWorkflow();})()");
        await shot("v07-pages-folds", "quad", CloseFolds() + ScrollTo("setting-quadHideFocusEdge"));
        await step("(async()=>{const ui=window.dcsUi;await ui.request('dcsStatus',{simulate:false});await ui.pollDcs();ui.state.dcsRunning=false;ui.refreshWorkflow();})()");
        if (Environment.GetEnvironmentVariable("DCSVR_SMOKE_DEMO_ROOT") is not { Length: > 0 } demo) return;
        var module = EngineOptimizations.ModuleDirectory(Path.Combine(Path.GetFullPath(demo), @"Saved Games\DCS\Config\options.lua"));
        var moduleLog = Path.Combine(module, "DcsQvCull.log");
        if (!File.Exists(Path.Combine(module, "DcsQvCull.dll"))) { log("Video view v07-checks-dcs-version skipped: the engine module is not installed in the demo root."); return; }
        // The line format the module writes on a DCS build the helpers do not know; the fixture's own log is put back after.
        var before = File.Exists(moduleLog) ? File.ReadAllBytes(moduleLog) : null;
        File.WriteAllLines(moduleLog,["[14:30:02.101] loader: starting payload", "[14:30:02.380] frame start: DCS 2.9.99.1 is not an analysed build; off"]);
        await step("window.dcsUi.run('checkReadiness')");
        await shot("v07-checks-dcs-version", "checks", "(e=>{const r=[...document.querySelectorAll('#checkGroups *')].find(x=>x.children.length===0&&x.textContent.trim()==='DCS version');if(r)r.scrollIntoView({block:'center'});})();");
        if (before is null) File.Delete(moduleLog); else File.WriteAllBytes(moduleLog, before);
    }

    /// <summary>GitHub's release list as the update check sees it, served without network: a newer pre-release (this
    /// version's patch + 1) with its setup and signature, a higher draft and a malformed tag that must be ignored, an older
    /// release. The setup is signed with a throwaway key that replaces the release key for this run only, and its first
    /// download arrives altered (the signature must refuse it). The release notes carry markup that must stay text. This
    /// version's release notes come from a fixture RELEASE_NOTES.md, and the settings record an earlier version, so What's
    /// new opens at start like after an update.</summary>
    private static (Updates Updates, string NotesPath, string Version, UpdateFixtureHandler Handler) UpdateFixture(string root, string stateRoot)
    {
        var current = ReleaseVersion.Parse(ProductInfo.Version) ?? throw new InvalidOperationException("The product version is not a release version.");
        var next = (current with { Patch = current.Patch + 1 }).ToString();
        using var key = System.Security.Cryptography.ECDsa.Create(System.Security.Cryptography.ECCurve.NamedCurves.nistP256);
        var setup = System.Text.Encoding.UTF8.GetBytes("Offline update fixture. Never executed.");
        var signature = Convert.ToBase64String(key.SignData(setup, System.Security.Cryptography.HashAlgorithmName.SHA256, System.Security.Cryptography.DSASignatureFormat.IeeeP1363FixedFieldConcatenation));
        var name = $"DcsControl-{next}-Setup.exe"; var download = $"https://github.com/NIGos/dcs-control/releases/download/v{next}/";
        // The version before this one, with its own signed setup: what Go back downloads when no setup is kept on this PC.
        var previous = WebBridge.OfflinePrevious(); var previousName = $"DcsControl-{previous}-Setup.exe"; var previousDownload = $"https://github.com/NIGos/dcs-control/releases/download/v{previous}/";
        var previousSetup = System.Text.Encoding.UTF8.GetBytes("Offline earlier-version fixture. Never executed.");
        var previousSignature = Convert.ToBase64String(key.SignData(previousSetup, System.Security.Cryptography.HashAlgorithmName.SHA256, System.Security.Cryptography.DSASignatureFormat.IeeeP1363FixedFieldConcatenation));
        const string notes = "**Hostile notes check** <img src=x onerror=\"window.notesInjected=true\"> <script>window.notesInjected=true</script>\n\n- First bullet with `code`\n  - Nested bullet\n- Second bullet\n\nA [link](https://example.invalid/) in a paragraph.";
        object Release(string tag, bool draft, string body, object[] assets) => new { tag_name = tag, draft, prerelease = true, html_url = Updates.ReleasesPage + "/tag/" + tag, body, published_at = "2026-10-11T12:00:00Z", assets };
        var releases = JsonSerializer.Serialize(new[] {
            Release("v99.0.0", true, "A draft is never offered.", []), Release("nightly", false, "Not a version.", []),
            Release("v" + next, false, notes, [new { name, browser_download_url = download + name, size = setup.Length }, new { name = name + ".sig", browser_download_url = download + name + ".sig", size = signature.Length }]),
            Release("v" + previous, false, "The version before.", [new { name = previousName, browser_download_url = previousDownload + previousName, size = previousSetup.Length }, new { name = previousName + ".sig", browser_download_url = previousDownload + previousName + ".sig", size = previousSignature.Length }]),
            Release("v0.4.0-preview", false, "Older.", []) });
        var handler = new UpdateFixtureHandler(new Dictionary<string, byte[]> { [Updates.ReleasesUrl] = System.Text.Encoding.UTF8.GetBytes(releases),
            [download + name] = setup, [download + name + ".sig"] = System.Text.Encoding.ASCII.GetBytes(signature),
            [previousDownload + previousName] = previousSetup, [previousDownload + previousName + ".sig"] = System.Text.Encoding.ASCII.GetBytes(previousSignature) }, download + name);
        var notesPath = Path.Combine(Directory.CreateDirectory(Path.Combine(root, "release-notes")).FullName, "RELEASE_NOTES.md");
        File.WriteAllText(notesPath, $"# {current.Short}{(current.Suffix.Length > 0 ? " " + current.Suffix : "")}\n\n## Added\n\n- **Fixture notes** for this version, <b>not markup</b>.\n\n## Fixed\n\n- Two\n\n# 0.4.0 preview\n\nOlder notes that must not show.\n");
        new AppSettingsStore(stateRoot).Save(new(true, "0.4.0-preview"));
        return (new Updates(stateRoot, handler, publicKeyPem: key.ExportSubjectPublicKeyInfoPem(), downloadRoot: Path.Combine(root, "update-downloads")), notesPath, next, handler);
    }

    /// <summary>The project's notices as the app fetches them, served without network and signed with a throwaway key that
    /// replaces the release key for this run only: an info notice with a link, an important one for this version, a
    /// warning for an old version and an ended notice (neither may show), and one whose body is markup and whose link
    /// leaves the project (shown as text, without the link). The documentation views get no notices (404).</summary>
    private static (Notices Notices, UpdateFixtureHandler Handler) NoticesFixture(string stateRoot, bool serve)
    {
        using var key = System.Security.Cryptography.ECDsa.Create(System.Security.Cryptography.ECCurve.NamedCurves.nistP256);
        var current = ReleaseVersion.Parse(ProductInfo.Version)!.Short;
        var feed = System.Text.Encoding.UTF8.GetBytes(JsonSerializer.Serialize(new
        {
            schema = 1,
            notices = new object[] {
                new { id = "fixture-info", severity = "info", title = "Fixture notice", body = "A short note.\nSecond line.", link = "https://github.com/NIGos/dcs-control/releases" },
                new { id = "fixture-old-app", severity = "warning", title = "Only for old versions", body = "Must not show.", filters = new { app = new { max = "0.1.0" } } },
                new { id = "fixture-ended", severity = "info", title = "Ended", body = "Must not show.", end = "2020-01-01T00:00:00Z" },
                new { id = "fixture-important", severity = "important", title = "Fixture important notice", body = "Stays while it matches.", filters = new { app = new { min = current, max = current } } },
                new { id = "fixture-hostile", severity = "info", title = "Markup <b>stays</b> text", body = "<img src=x onerror=\"window.noticeInjected=true\">", link = "https://example.invalid/" } },
            verifiedDcsBuilds = new[] { new { app = new { min = current, max = current }, builds = new[] { "2.9.32.30490" } } }
        }));
        var signature = System.Text.Encoding.ASCII.GetBytes(Convert.ToBase64String(key.SignData(feed, System.Security.Cryptography.HashAlgorithmName.SHA256, System.Security.Cryptography.DSASignatureFormat.IeeeP1363FixedFieldConcatenation)));
        var handler = new UpdateFixtureHandler(serve ? new Dictionary<string, byte[]> { [Notices.FeedUrl] = feed, [Notices.SignatureUrl] = signature } : new Dictionary<string, byte[]>(), "none");
        return (new Notices(stateRoot, handler, publicKeyPem: key.ExportSubjectPublicKeyInfoPem()), handler);
    }
    /// <summary>Close-ups for a UI text review at 1320 × 920, 100 %: for each entry of the JSON list
    /// ([{name, prepare, target}]) the script <c>prepare</c> runs on the profile (ui is window.dcsUi), then the page holding
    /// the element <c>target</c> is shown with every fold around it open and the element in the middle of the view.
    /// Written as <paramref name="output"/>-focus-name.png.</summary>
    private static async Task FocusViews(CoreWebView2 core, CoreWebView2Controller controller, string output, string listPath, Action<string> log)
    {
        controller.Bounds = new System.Drawing.Rectangle(0, 0, 1320, 920); controller.RasterizationScale = 1;
        using var list = JsonDocument.Parse(File.ReadAllText(listPath));
        foreach (var entry in list.RootElement.EnumerateArray())
        {
            var name = entry.GetProperty("name").GetString()!; var target = JsonSerializer.Serialize(entry.GetProperty("target").GetString());
            var prepare = entry.TryGetProperty("prepare", out var p) ? p.GetString() : "";
            await core.ExecuteScriptAsync("(()=>{const ui=window.dcsUi;" + prepare + ";ui.invalidate();ui.showProfile();})()");
            var found = await core.ExecuteScriptAsync("(()=>{const e=document.getElementById(" + target + ");if(!e)return false;window.dcsUi.navigate((e.closest('.tab-panel')||e.closest('.page')).id.replace(/^(panel|page)-/,''));"
                + "for(let d=e.closest('details');d;d=d.parentElement.closest('details'))d.open=true;document.getElementById('toast').hidden=true;return true;})()");
            if (found != "true") throw new IOException("Focus view target not found: " + target);
            await Task.Delay(150);
            await core.ExecuteScriptAsync("document.getElementById(" + target + ").scrollIntoView({block:'center'});");
            await Task.Delay(200);
            var path = output + "-focus-" + name + ".png"; await using (var stream = File.Create(path)) await core.CapturePreviewAsync(CoreWebView2CapturePreviewImageFormat.Png, stream);
            log("Focus view: " + path);
        }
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
        Task<CoreWebView2Environment> Browser(string folder, string arguments) => CoreWebView2Environment.CreateAsync(null,Path.Combine(fixture,folder),new CoreWebView2EnvironmentOptions(WebHost.BrowserArguments + arguments + " --disable-background-networking --disable-component-update --no-first-run --disable-renderer-backgrounding --disable-background-timer-throttling --disable-features=CalculateNativeWinOcclusion"));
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
            await core.AddScriptToExecuteOnDocumentCreatedAsync("window.offlineFixture="+JsonSerializer.Serialize(new { neuralRuntimePath = neural, invalidRuntimePath = invalidRuntime, pimaxMode = fine ? "Fine" : "Quick", updateVersion = update.Version, notices = demoRoot is null, sofaPath = Path.Combine(sofa, "My ears.sofa"), sofaRejected = Path.Combine(sofa, "broken.sofa") })+";");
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
            // The browser's PDF viewer needs processes of its own: as one process (the software fixture) the browser ends.
            await ManualView(SoftwareOnly ? await Browser("browser-manual", software.Replace(" --in-process-gpu --single-process", "")) : env, source.Handle, output, Log);
            var screenshots = new List<object>(); var index = 0;
            // Every page of the rail, in a fixed order (the first ten as before); a page added to app.js without being
            // listed here fails the run, so no page goes without screenshots.
            string[] shotPages = ["home","engine","boost","helpers","quad","framegen","dlss","dlss5","fsr","color","lights","night","gvision","dof","far","depthboost","eyedist","pupil","audio","keys","panel","live","flight","presets","dcs","addons","help"];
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
                    // The diagnostic panel key recording, with Ctrl+Shift held.
                    await core.ExecuteScriptAsync("(()=>{const ui=window.dcsUi;ui.navigate('keys');const key=document.getElementById('input-diagnosticOverlayKey');key.click();window.dispatchEvent(new KeyboardEvent('keydown',{keyCode:17,ctrlKey:true,shiftKey:true,bubbles:true,cancelable:true}));document.getElementById('setting-diagnosticOverlayKey').scrollIntoView({block:'center'});})()");
                    await Task.Delay(80);
                    var raw = await core.ExecuteScriptAsync("JSON.stringify({overflow:document.documentElement.scrollWidth>innerWidth,footerVisible:document.getElementById('launch').getBoundingClientRect().bottom<=innerHeight,headerVisible:document.querySelector('.top').getBoundingClientRect().top>=0,capturing:document.getElementById('input-diagnosticOverlayKey').classList.contains('capturing'),viewport:[innerWidth,innerHeight]})");
                    using var parsed = JsonDocument.Parse(JsonSerializer.Deserialize<string>(raw)!);
                    if (parsed.RootElement.GetProperty("overflow").GetBoolean() || !parsed.RootElement.GetProperty("capturing").GetBoolean() || !parsed.RootElement.GetProperty("footerVisible").GetBoolean()) throw new IOException("Key capture layout failed.");
                    var shot = index++; var path = output+$"-{shot}.png"; await using (var stream = File.Create(path)) await core.CapturePreviewAsync(CoreWebView2CapturePreviewImageFormat.Png,stream);
                    screenshots.Add(new { index=shot,page="osd-key-capture",width,height,scale,scrolled=false,path,layout=parsed.RootElement.Clone() });
                    await core.ExecuteScriptAsync("window.dispatchEvent(new KeyboardEvent('keydown',{keyCode:27,bubbles:true,cancelable:true}));");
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

/// <summary>The update check's network in the offline verification: fixed answers by URL, every request recorded. The
/// setup's first download arrives with one byte changed.</summary>
internal sealed class UpdateFixtureHandler(IReadOnlyDictionary<string, byte[]> answers, string alteredOnce) : HttpMessageHandler
{
    private int _altered;
    public System.Collections.Concurrent.ConcurrentQueue<string> Requests { get; } = new();
    protected override Task<HttpResponseMessage> SendAsync(HttpRequestMessage request, CancellationToken cancellationToken)
    {
        var url = request.RequestUri!.AbsoluteUri; Requests.Enqueue(url);
        if (!answers.TryGetValue(url, out var bytes)) return Task.FromResult(new HttpResponseMessage(System.Net.HttpStatusCode.NotFound));
        if (url == alteredOnce && Interlocked.Exchange(ref _altered, 1) == 0) { bytes = (byte[])bytes.Clone(); bytes[0] ^= 1; }
        return Task.FromResult(new HttpResponseMessage(System.Net.HttpStatusCode.OK) { Content = new ByteArrayContent(bytes) });
    }
}
