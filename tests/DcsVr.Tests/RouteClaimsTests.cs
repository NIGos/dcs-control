using System.Diagnostics;
using System.Reflection;
using System.Text.Json;
using DcsVr.Core;

namespace DcsVr.Tests;

static partial class SettingsMatrixTests
{
    /// <summary>What the page says of one setting for one profile (fields.js, buildFields), read in Node.</summary>
    sealed record Shown(string Path, string Prop, string Group, bool Hidden, bool Inactive, string? Why, string? Need, string? DeadEnd, bool InFlight)
    {
        public bool Offered => !Hidden && !Inactive;
    }

    static readonly (string Name, Func<VrProfile, VrProfile> Apply)[] ClaimRoutes =
    [
        ("Pimax, Quad Views", p => p with { Runtime = RuntimeKind.Pimax, QuadViews = QuadProvider.QuadViewsFoveated, Gaze = GazeMode.EyeTracked }),
        ("Pimax, Quad Views, DLSS 5", p => p with { Runtime = RuntimeKind.Pimax, QuadViews = QuadProvider.QuadViewsFoveated, Gaze = GazeMode.EyeTracked, NeuralRendering = true }),
        ("Pimax, Quad Views, fixed focus", p => p with { Runtime = RuntimeKind.Pimax, QuadViews = QuadProvider.QuadViewsFoveated, Gaze = GazeMode.Fixed }),
        ("Pimax, no Quad Views", p => p with { Runtime = RuntimeKind.Pimax, QuadViews = QuadProvider.None, Gaze = GazeMode.EyeTracked }),
        ("Pimax, no Quad Views, DLSS 5", p => p with { Runtime = RuntimeKind.Pimax, QuadViews = QuadProvider.None, Gaze = GazeMode.EyeTracked, NeuralRendering = true, FoveatedDlss = true }),
        ("Pimax, Pimax's own Quad Views", p => p with { Runtime = RuntimeKind.Pimax, QuadViews = QuadProvider.PimaxNative, Gaze = GazeMode.EyeTracked }),
        ("Pimax, Pimax's own Quad Views, fixed focus", p => p with { Runtime = RuntimeKind.Pimax, QuadViews = QuadProvider.PimaxNative, Gaze = GazeMode.Fixed }),
        ("SteamVR, Quad Views", p => p with { Runtime = RuntimeKind.SboysSteamVr, QuadViews = QuadProvider.QuadViewsFoveated, Gaze = GazeMode.EyeTracked }),
        ("SteamVR, no Quad Views", p => p with { Runtime = RuntimeKind.SboysSteamVr, QuadViews = QuadProvider.None, Gaze = GazeMode.Fixed }),
        ("Quest 3, Quad Views", p => HeadsetRoute.WithQuest3Focus(p with { Runtime = RuntimeKind.VirtualDesktop, QuadViews = QuadProvider.QuadViewsFoveated })),
        ("Quest 3, no Quad Views", p => HeadsetRoute.WithQuest3Focus(p with { Runtime = RuntimeKind.VirtualDesktop, QuadViews = QuadProvider.None })),
        ("Quest Pro, Quad Views", p => HeadsetRoute.WithQuestProFocus(p with { Runtime = RuntimeKind.VirtualDesktop, QuestPro = true, HeadsetRefreshHz = 90, QuadViews = QuadProvider.QuadViewsFoveated })),
        ("Quest Pro, Quad Views, fixed focus", p => HeadsetRoute.WithQuestProFocus(p with { Runtime = RuntimeKind.VirtualDesktop, QuestPro = true, HeadsetRefreshHz = 90, QuadViews = QuadProvider.QuadViewsFoveated }) with { Gaze = GazeMode.Fixed }),
        ("Quest Pro, no Quad Views", p => HeadsetRoute.WithQuestProFocus(p with { Runtime = RuntimeKind.VirtualDesktop, QuestPro = true, HeadsetRefreshHz = 90, QuadViews = QuadProvider.None })),
        ("SteamVR headset, Quad Views", p => HeadsetRoute.WithSteamVrHeadsetFocus(p with { Runtime = RuntimeKind.SboysSteamVr, QuadViews = QuadProvider.QuadViewsFoveated })),
        ("SteamVR headset, Quad Views, eye tracked", p => HeadsetRoute.WithSteamVrHeadsetFocus(p with { Runtime = RuntimeKind.SboysSteamVr, QuadViews = QuadProvider.QuadViewsFoveated }) with { Gaze = GazeMode.EyeTracked }),
        ("SteamVR headset, no Quad Views", p => HeadsetRoute.WithSteamVrHeadsetFocus(p with { Runtime = RuntimeKind.SboysSteamVr, QuadViews = QuadProvider.None })),
        ("PICO Connect, Quad Views", p => HeadsetRoute.WithPicoConnectFocus(p with { Runtime = RuntimeKind.SboysSteamVr, QuadViews = QuadProvider.QuadViewsFoveated })),
        ("Meta Link, Quad Views", p => HeadsetRoute.WithMetaLinkFocus(p with { Runtime = RuntimeKind.VirtualDesktop, HeadsetRefreshHz = 90, QuadViews = QuadProvider.QuadViewsFoveated })),
        ("Meta Link, Quad Views, eye tracked", p => HeadsetRoute.WithMetaLinkFocus(p with { Runtime = RuntimeKind.VirtualDesktop, HeadsetRefreshHz = 90, QuadViews = QuadProvider.QuadViewsFoveated }) with { Gaze = GazeMode.EyeTracked }),
        ("Meta Link, no Quad Views", p => HeadsetRoute.WithMetaLinkFocus(p with { Runtime = RuntimeKind.VirtualDesktop, HeadsetRefreshHz = 90, QuadViews = QuadProvider.None })),
        ("Optimizations only", p => p with { Desktop = true }),
    ];
    static readonly (string Name, Func<VrProfile, VrProfile> Apply)[] ClaimSets =
    [
        ("as new", p => p),
        ("all on, NVIDIA", Everything),
        // One of these per route, in turn.
        ("all on, FidelityFX, Engine Optimizations off", p => Everything(p) with { FrameGen = FrameGeneration.FidelityFx, EngineOptimizations = false }),
        ("audio and own eye distance only", p => p with { BinauralAudio = true, EyeDistance = EyeDistanceSource.Manual, EngineOptimizations = false, FrameGen = FrameGeneration.Off }),
        ("Pupil shift, DCS's own eye distance", p => p with { PupilShift = true, EyeDistance = EyeDistanceSource.DcsCustom, EngineOptimizations = true, FrameGen = FrameGeneration.Nvidia, FrameGenFactor = 2 }),
        ("DLSS presets, frame generation off", p => p with { PeripheryDlssPreset = PeripheryDlssPreset.K, FocusDlssPreset = 11, DepthBoost = true, HeadsetPanel = true, FrameGen = FrameGeneration.Off, EyeDistance = EyeDistanceSource.DcsCustom }),
    ];
    static VrProfile Everything(VrProfile p) => AllOn(p) with
    {
        DeveloperOptions = false, QuestPro = false, SteamVrHeadset = false, PicoConnect = false, MetaLink = false, NeuralRendering = p.NeuralRendering, FoveatedDlss = p.FoveatedDlss, FrameGen = FrameGeneration.Nvidia, ColorMode = ColorMode.Enhanced, EyeDistance = EyeDistanceSource.Manual, GVisionMode = GVisionMode.Full,
        QuadFocusFadeIn = 1, QuadBandMatch = .5, QuadGazeGlideMs = 20, FoveaSource = FoveaSource.Profile, FpsLimit = FpsLimitMode.Custom, RefreshFromHeadset = false, EngineDevMode = false, EngineDiagnosticHooks = false, EngineCpuOptLowPowerPacer = false, EngineShadowCache = false, FrameGenParallelEyes = false, BidirectionalFlow = false, KeepVectorXrHeadRotation = false,
    };

    const string PageHarness = """
        const fs = require('fs'), vm = require('vm');
        const [, , uiPath, casesPath, partsPath, questionPath] = process.argv;
        // The page without a browser: every element, and every value read from one, is an object that answers anything.
        const lists = ['forEach','map','filter','find','some','every','flatMap'];
        const node = () => { const own = {}; return new Proxy(function () {}, {
          get: (t, k) => k in own ? own[k] : k === Symbol.toPrimitive ? () => '' : k === Symbol.iterator ? function* () {} : k === 'then' ? undefined : lists.includes(k) ? (...a) => [][k](...a) : k === 'length' ? 0 : (own[k] = node()),
          set: (t, k, v) => { own[k] = v; return true; }, apply: () => node(), has: () => true }); };
        const observer = class { observe() {} }, window = {addEventListener() {}, matchMedia: () => node()};
        const page = vm.createContext({window, document:node(), localStorage:{getItem:() => null, setItem() {}}, MutationObserver:observer, ResizeObserver:observer, IntersectionObserver:observer,
          setTimeout:() => 0, clearTimeout() {}, setInterval:() => 0, matchMedia:() => node(), Event:class {}, addEventListener() {}, requestAnimationFrame() {}, console});
        vm.runInContext(fs.readFileSync(partsPath, 'utf8'), page); vm.runInContext(fs.readFileSync(uiPath + '/catalog.js', 'utf8'), page);
        page.cases = JSON.parse(fs.readFileSync(casesPath, 'utf8'));
        // One after the other, as the browser loads them: a script that uses a later one's name while it loads fails here too.
        for (const f of [...fs.readFileSync(uiPath + '/index.html', 'utf8').matchAll(/<script src="([^"]+)" defer>/g)].map(m => m[1]).filter(f => !['catalog.js','setup.js','snow.js'].includes(f)))
          vm.runInContext(fs.readFileSync(uiPath + '/' + f, 'utf8'), page, f);
        vm.runInContext(`globalThis.result = (async () => { ${fs.readFileSync(questionPath, 'utf8')} })();`, page);
        page.result.then(answer => fs.writeFileSync(casesPath + '.out', JSON.stringify(answer)), error => { console.error(error); process.exitCode = 1; });
        """;

    /// <summary>The answer of the page's own scripts to <paramref name="question"/> (a function body; <c>cases</c> is
    /// <paramref name="cases"/>), or null without Node.</summary>
    static string? Ask(string workspace, string dir, string cases, string question)
    {
        Directory.CreateDirectory(dir);
        string Put(string name, string text) { var path = Path.Combine(dir, name); File.WriteAllText(path, text); return path; }
        var file = Put("cases.json", cases);
        ProcessStartInfo start = new("node") { UseShellExecute = false, RedirectStandardError = true, CreateNoWindow = true };
        foreach (var argument in new[] { Put("page.js", PageHarness), Path.Combine(workspace, "src/DcsVr.App/ui"), file, Put("parts.js", PageCatalog.Script), Put("question.js", question) }) start.ArgumentList.Add(argument);
        Process node;
        try { node = Process.Start(start)!; } catch (System.ComponentModel.Win32Exception) { return null; }
        using (node)
        {
            var error = node.StandardError.ReadToEndAsync();
            if (!node.WaitForExit(120000)) { node.Kill(true); throw new Exception("node timed out"); }
            if (node.ExitCode != 0) throw new Exception("the page's scripts do not run in Node: " + error.Result);
        }
        return File.ReadAllText(file + ".out");
    }

    /// <summary>Every setting's state on the page for each profile, or null without Node.</summary>
    static Shown[][]? Page(string workspace, string dir, IReadOnlyList<VrProfile> profiles, object state) =>
        Ask(workspace, dir, "[" + string.Join(",", profiles.Select(p => "{\"profile\":" + JsonData.ProfileNode(p).ToJsonString() + ",\"state\":" + JsonSerializer.Serialize(state) + "}")) + "]", """
            const hidden = f => groupHidden(f.group, profile) || Boolean(f.hide ? f.hide(profile) : f.level === 'dev' && devHidden(profile)), inactive = f => Boolean(f.condition && !f.condition(profile));
            // A reason that cannot be followed: "Turn on X first" for an X that is greyed out, not there, or on already.
            const deadEnd = why => { const to = why?.[1] && fields.find(f => f.path === why[1]);
              return why?.[1] && (!to || hidden(to) || inactive(to) || /^(Turn on|Works while) /.test(why[0]) && (to.type === 'toggle' ? profile[to.prop] === true : !['Off','None'].includes(profile[to.prop]))) ? why.join(' ') : null; };
            return cases.map(c => { state = c.state; profile = c.profile; return fields.map(f => {
              const why = inactive(f) ? whyOf(f, profile) : null, need = groupNeed(f.group, profile);
              return {path:f.path, prop:f.prop, group:f.group, hidden:hidden(f), inactive:inactive(f), why:why?.[0] ?? null, need:need?.[0] ?? null, deadEnd:deadEnd(why) ?? deadEnd(need),
                inFlight:liveTabs().some(id => liveSettings(id).includes(f.path))}; }); });
            """) is { } answer ? JsonSerializer.Deserialize<Shown[][]>(answer, new JsonSerializerOptions { PropertyNameCaseInsensitive = true }) : null;

    /// <summary>In flight, a change the app says waits stays listed for the next launch after it was sent: before, the tray
    /// counted it as "live in DCS" and In flight listed nothing. By the app's answer, not the tag, and also when it failed.</summary>
    static void TrayInFlight(Action<bool, string> require, Action<string> skip, string workspace, string root)
    {
        var start = new VrProfile { FrameGen = FrameGeneration.Off };
        var answer = Ask(workspace, Path.Combine(root, "route-tray"), JsonData.ProfileNode(start).ToJsonString(), """
            const names = () => waitingChanges().map(c => c.key).sort().join(), out = [];
            updateWorkflow = () => {}; let reply; request = async () => { if (!reply) throw new Error('no answer'); return reply; };
            state = {dcsRunning:true, launchReady:true, appliedDraft:clone(cases), liveFields:['engineBeeps','gVision','quadSharpening']}; profile = clone(cases);
            profile.engineBeeps = !profile.engineBeeps; profile.quadTurbo = !profile.quadTurbo; out.push(names());                    // before it is sent: by the tags
            reply = {applied:['engineBeeps'], waiting:['quadTurbo'], written:[]}; await applyLive(); out.push(names());                 // sent: by the answer
            profile.gVision = !profile.gVision; reply = {applied:['engineBeeps'], waiting:['quadTurbo','gVision'], written:[]}; await applyLive(); out.push(names());
            profile.quadTurbo = cases.quadTurbo; reply = {applied:['engineBeeps'], waiting:['gVision'], written:[]}; await applyLive(); out.push(names());  // set back
            reply = null; profile.quadSharpening = .77; await applyLive(); out.push(names());                                          // refused: nothing of it is in DCS
            state.dcsRunning = false; out.push(names());
            return out;
            """);
        if (answer is null) { skip("node is not on PATH"); return; }
        var said = JsonSerializer.Deserialize<string[]>(answer)!;
        require(said.SequenceEqual(["quadTurbo", "quadTurbo", "gVision,quadTurbo", "gVision", "gVision,quadSharpening", "engineBeeps,gVision,quadSharpening"]), string.Join(" | ", said));
    }

    /// <summary>The setting at another value the page accepts, or null.</summary>
    static VrProfile? OtherValue(VrProfile p, PropertyInfo prop) => prop.Name switch
    {
        nameof(VrProfile.EngineShaderCompileWorkers) => p with { EngineShaderCompileWorkers = p.EngineShaderCompileWorkers == 4 ? 2 : 4 },
        nameof(VrProfile.FoveatedDlssCenterPreset) => p with { FoveatedDlssCenterPreset = p.FoveatedDlssCenterPreset == 11 ? 12 : 11 },
        nameof(VrProfile.FoveatedDlssPeripheryPreset) => p with { FoveatedDlssPeripheryPreset = p.FoveatedDlssPeripheryPreset == 11 ? 12 : 11 },
        nameof(VrProfile.GazeDofPupilMm) => p with { GazeDofPupilMm = p.GazeDofPupilMm == 4 ? 3 : 4 },
        // Another letter, or on: a preset turned off waits (the guide's live table), the tag speaks for the letters.
        nameof(VrProfile.PeripheryDlssPreset) => p with { PeripheryDlssPreset = p.PeripheryDlssPreset == PeripheryDlssPreset.M ? PeripheryDlssPreset.E : PeripheryDlssPreset.M },
        nameof(VrProfile.HeadsetRefreshHz) => p with { HeadsetRefreshHz = p.HeadsetRefreshHz == 72 ? 90 : 72 },
        nameof(VrProfile.NeuralFocusArea) => p with { NeuralFocusArea = p.NeuralFocusArea == 80 ? 70 : 80 },
        nameof(VrProfile.EngineRecordersEmulatedLists) => p with { EngineRecordersEmulatedLists = !(p.EngineRecordersEmulatedLists ?? false) },
        // Recommended is often as fine as the focus area: a size of its own always differs.
        nameof(VrProfile.HeadsetPicture) => p with { HeadsetPicture = HeadsetPictureSize.Custom, HeadsetPictureScale = .7 },
        _ => LiveChange(p, prop),
    };

    static Dictionary<string, string> Parts(ApplyPlan plan)
    {
        var all = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase);
        foreach (var file in plan.Files)
        {
            var name = Path.GetFileName(file.Path);
            if (name.Equals("profile.json", StringComparison.OrdinalIgnoreCase)) continue;
            all["file " + name] = "";
            if (file.LuaChanges is { } lua) foreach (var c in lua) all["options " + c.Path] = c.InstalledRaw ?? "";
            else if (name.EndsWith(".ini", StringComparison.OrdinalIgnoreCase) || name.EndsWith(".cfg", StringComparison.OrdinalIgnoreCase)) foreach (var (k, v) in IniFile.Parse(IniFile.Decode(file.Content))) all[name + " " + k] = v;
            else all["bytes " + name] = Convert.ToHexString(System.Security.Cryptography.SHA256.HashData(file.Content));
        }
        foreach (var (k, v) in plan.LaunchEnvironment) all["env " + k] = v ?? "";
        return all;
    }

    /// <summary>Settings the app or its helper carries out itself: no installed file or DCS setting holds them.</summary>
    static readonly HashSet<string> NoFile = new(StringComparer.Ordinal)
    {
        "cpuBoost", "boostDcsPriority", "boostElevated", "boostMoveBackgroundApps", "boostMoveVrRuntime", "boostBackgroundApps",
        "freeVram", "freeVramApps", "freeVramForce", "freeVramReopen", "pauseTobiiDesktop", "lowerMonitor", "flightDisplayMode",
        "headsetRefreshHz", "refreshFromHeadset", "keepDcsLauncher", "keepOtherDxgi",
        // On without what they need, these stay usable to be turned off; Checks names the need (foveated-fg-needs, periphery-preset-needs).
        "frameGenFoveated", "peripheryDlssPreset", "focusDlssPreset",
    };

    sealed record Claim(string Route, string Set, VrProfile P, Shown[] Page) { public string Name => Route + " / " + Set; }

    /// <summary>Every route (of a part: every <paramref name="parts"/>th from <paramref name="part"/>) with a new profile,
    /// with everything on, and with one of the other sets in turn.</summary>
    static List<Claim>? Claims(string workspace, string root, string neural, string folder, int part = 0, int parts = 1)
    {
        var list = new List<Claim>();
        for (var r = part; r < ClaimRoutes.Length; r += parts)
            foreach (var (set, change) in ClaimSets.Where((_, i) => i < 2 || i == 2 + r % (ClaimSets.Length - 2)))
                list.Add(new(ClaimRoutes[r].Name, set, ProfileValidation.ResolveFeatures(ClaimRoutes[r].Apply(change(new VrProfile { Id = "claims", NeuralRuntimePath = neural, RefreshFromHeadset = false }))), []));
        var state = new { gpu = new { nvidiaRtx = true, vramGb = 24 }, savedRuntime = new { version = "310.9.0.0" }, inventory = new { dcsSettings = new Dictionary<string, string> { ["graphics.Upscaling"] = "DLSS", ["difficulty.geffect"] = "none" } } };
        return Page(workspace, Path.Combine(root, folder, "page"), list.Select(c => c.P).ToArray(), state) is { } pages ? [.. list.Select((c, i) => c with { Page = pages[i] })] : null;
    }

    static string Report(IEnumerable<(string Setting, string Case)> wrong) => string.Join("\n", wrong.GroupBy(w => w.Setting).OrderBy(g => g.Key, StringComparer.Ordinal).Select(g => "  " + g.Key + ": " + string.Join(" | ", g.Select(w => w.Case).Distinct().Order(StringComparer.Ordinal))));
    static PropertyInfo? Property(Shown shown) => typeof(VrProfile).GetProperty(char.ToUpperInvariant(shown.Prop[0]) + shown.Prop[1..]);
    static string[] Changed(Dictionary<string, string> a, Dictionary<string, string> b) => [.. a.Keys.Union(b.Keys).Where(k => a.GetValueOrDefault(k) != b.GetValueOrDefault(k)).Order(StringComparer.Ordinal)];

    /// <summary>On every route: a greyed-out setting says why, and a usable one changes what is installed or its tab says
    /// what it needs. This is the check that would have found DLSS 5's Match brightness without Quad Views.</summary>
    static void RoutesOffer(Action<bool, string> require, Action<string> skip, string workspace, string root)
    {
        var pc = MakePc(workspace, Path.Combine(root, "route-offers"), "pc", live: true);
        // DCS uses DLSS, as the page is told in Claims: DLSS 5 is then loaded while it is off, and its key does something.
        pc = pc with { Inventory = pc.Inventory with { DcsSettings = new Dictionary<string, string>(pc.Inventory.DcsSettings) { ["graphics.Upscaling"] = "DLSS" } } };
        if (Claims(workspace, root, pc.NeuralDll, "route-offers") is not { } claims) { skip("node is not on PATH"); return; }
        // DLSS 5 runs DCS Control's build of Cheeky with Quad Views and without: its key and Match brightness are in both.
        var dlss5 = claims.Where(c => c.P.NeuralRendering).ToArray();
        require(dlss5.Any(c => c.P.UsesQuadFocus) && dlss5.Any(c => !c.P.UsesQuadFocus), "DLSS 5 with Quad Views and without");
        foreach (var c in dlss5) require(c.Page.Count(s => s.Path is "neuralToggleKey" or "neuralBrightnessMatch" && s.Offered) == 2, c.Name + ": the DLSS 5 key and Match brightness are offered");
        var wrong = new System.Collections.Concurrent.ConcurrentBag<(string, string)>(); var checkedSettings = 0;
        Parallel.ForEach(claims, new ParallelOptions { MaxDegreeOfParallelism = 3 }, c =>
        {
            var before = Parts(pc.Service.Preview(c.P, pc.Inventory));
            // The In flight page borrows rows from the other pages: only of pages this route has.
            foreach (var shown in c.Page.Where(s => s.InFlight && c.P.Desktop && s.Hidden)) wrong.Add((shown.Path + " on the In flight page, its own page is hidden", c.Name));
            require(c.Page.Any(s => s.InFlight && s.Offered), c.Name + ": nothing on the In flight page");
            foreach (var shown in c.Page.Where(s => !s.Hidden))
            {
                if (shown.DeadEnd is not null) wrong.Add(($"{shown.Path}: \"{shown.DeadEnd}\" cannot be done", c.Name));
                if (shown.Inactive) { if (string.IsNullOrWhiteSpace(shown.Why)) wrong.Add((shown.Path + " greyed out without a reason", c.Name)); continue; }
                // With Pimax's own Quad Views the page says that Pimax Play moves the focus area (catalog.js, withPimaxNative).
                if (shown.Path == "gaze" && c.P.QuadViews == QuadProvider.PimaxNative) continue;
                if (shown.Need is not null || NoFile.Contains(shown.Path) || Property(shown) is not { } prop || OtherValue(c.P, prop) is not { } other) continue;
                Interlocked.Increment(ref checkedSettings);
                if (Changed(before, Parts(pc.Service.Preview(ProfileValidation.ResolveFeatures(other), pc.Inventory))).Length == 0) wrong.Add((shown.Path + " usable, changes nothing", c.Name));
            }
        });
        require(checkedSettings > 1000, "only " + checkedSettings + " settings compared");
        require(wrong.IsEmpty, "The page and the routes disagree:\n" + Report(wrong));
    }

    const int LiveParts = 3;

    /// <summary>On every route, for each setting the page offers: tagged Live means that Live mode writes it and says so
    /// (the tray counts a tagged change as "live in DCS"), and one that was written live in full is tagged. Generated
    /// frames are left out: their tag also depends on DCS's frame limit (LiveSettings.AvailableFields).
    /// In <see cref="LiveParts"/> tests that run side by side: it was one of two minutes, and the whole run waited for it.</summary>
    static void RoutesLive(Action<bool, string> require, Action<string> skip, string workspace, string root, int part)
    {
        var folder = "route-live-" + (part + 1); var neural = MakePc(workspace, Path.Combine(root, folder), "plans", live: true).NeuralDll;
        if (Claims(workspace, root, neural, folder, part, LiveParts) is not { } claims) { skip("node is not on PATH"); return; }
        var wrong = new System.Collections.Concurrent.ConcurrentBag<(string, string)>(); var tagged = 0; var compared = 0; var numbers = 0;
        Parallel.ForEach(claims, new ParallelOptions { MaxDegreeOfParallelism = 3 }, c =>
        {
            var pc = MakePc(workspace, Path.Combine(root, folder), "live" + Interlocked.Increment(ref numbers), live: true); var p = c.P with { NeuralRuntimePath = pc.NeuralDll };
            var before = Parts(pc.Service.Preview(p, pc.Inventory));
            require(pc.Service.SyncApplied(p, pc.Inventory).Kind == LaunchSyncKind.Applied, c.Name + ": not applied");
            var applied = pc.Service.ReadAppliedProfile()!; var live = LiveSettings.AvailableFields(applied.Profile, applied.Journal, pc.Inventory.DcsSettings).ToHashSet();
            require(!c.P.NeuralRendering || live.IsSupersetOf(["neuralIntensity", "neuralBrightnessMatch", "neuralModel"]), c.Name + ": DLSS 5 changes while DCS runs");
            foreach (var shown in c.Page.Where(s => s.Offered && s.Prop != "frameGenFactor" && LiveSettings.Find(s.Prop) is not null))
            {
                if (Property(shown) is not { } prop || OtherValue(p, prop) is not { } other) continue;
                var draft = ProfileValidation.ResolveFeatures(other);
                pc.Service.ApplyLive(p, pc.Inventory);
                var result = pc.Service.ApplyLive(draft, pc.Inventory); var tag = live.Contains(shown.Prop);
                Interlocked.Increment(ref compared); if (tag) Interlocked.Increment(ref tagged);
                if (tag && (!result.Applied.Contains(shown.Prop) || result.Waiting.Contains(shown.Prop))) wrong.Add((shown.Path + " tagged Live, waits", c.Name));
                else if (tag && result.Written.Count == 0) wrong.Add((shown.Path + " tagged Live, nothing written", c.Name));
                // A part of a feature that cannot run here ("Needs eye tracking."): written or not, the page claims nothing.
                if (tag || result.Written.Count == 0 || shown.Need is not null) continue;
                var written = result.Written.Select(w => Path.GetFileName(w) + " ").ToArray();
                if (Changed(before, Parts(pc.Service.Preview(draft, pc.Inventory))).All(k => written.Any(w => k.StartsWith(w, StringComparison.OrdinalIgnoreCase)))) wrong.Add((shown.Path + " in effect at once, said to wait", c.Name));
            }
            pc.Service.RestoreOriginals();
        });
        Console.WriteLine($"Route claims Live: {compared} settings on {claims.Count} profiles in part {part + 1} of {LiveParts}, {tagged} of them tagged");
        require(tagged * LiveParts > 1000, "only " + tagged + " tagged settings compared in this part");
        require(wrong.IsEmpty, "The Live tags and Live mode disagree:\n" + Report(wrong));
    }
}
