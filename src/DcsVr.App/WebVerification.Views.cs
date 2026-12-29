using System.IO;
using System.Text.Json;
using DcsVr.Core;
using Microsoft.Web.WebView2.Core;

namespace DcsVr.App;

internal static partial class WebVerification
{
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
        await core.ExecuteScriptAsync("document.getElementById('routeButton').click();"); await Shot("p-headset-menu", null, ""); await core.ExecuteScriptAsync("document.getElementById('routeButton').click();");
        // What SetupDetection reports with Pimax Play running, in its own words (nothing is read from this PC here).
        await core.ExecuteScriptAsync("""
            document.getElementById('detectActive').textContent='Pimax Play is running and SteamVR is not.';
            document.getElementById('detectList').innerHTML=[['Headset','Pimax headset','Pimax Play is running'],['Focus movement','Eye tracked','Pimax eye-tracking service is running'],
              ['Focus area source','Pimax Play (read again at every launch)','Pimax Play'],['Horizontal FOV','33%','Pimax Play Quick mode'],['Vertical FOV','33%','Pimax Play Quick mode']]
              .map(([l,v,s])=>`<div class="detect-row"><b>${l}</b><span>${v}</span><small>${s}</small></div>`).join('');
            document.getElementById('confirmDetect').disabled=false;document.getElementById('detectDialog').showModal();
            """); await Shot("p-detect", null, ""); await core.ExecuteScriptAsync("document.getElementById('detectDialog').close();");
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
        await Edits("edit('keepVectorXrHeadRotation',true);"); await Shot("p-vectorxr", "addons"); await Edits("edit('keepVectorXrHeadRotation',false);");
        await Step("(()=>{const ui=window.dcsUi,d=ui.draft();ui.adoptDraft({profile:{...(d.profile??d),frameGenModeKey:'joy:1234:5678:5'}});})()"); await Shot("p-keys-stick", "keys"); await Features("Pimax", string.Join(",", order));
        await Edits("edit('freeVram',true);edit('freeVramApps','browser\\nmusic player\\nscreen recorder');"); await Shot("p-boost", "boost");
        await Edits("edit('freeVram',false);");
        // As while DCS flies: the test suite's buttons available (no DCS runs here).
        await Shot("p-engine-suite", "engine", "document.getElementById('engineSuiteNote').hidden=true;document.querySelectorAll('#engineSuiteNote ~ * button, #engineSuiteNote ~ button').forEach(b=>b.disabled=false);");
        await Features("VirtualDesktop", "engine:true,boost:true,quad:true,framegen:true"); await Shot("p-quest-home", "home"); await Shot("p-quest-quad", "quad", CloseFolds() + "document.getElementById('scrollArea').scrollTop=0;"); await Edits("edit('quadViews','None');edit('foveatedDlss',true);"); await Shot("p-quest-fsr", "fsr");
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
}
