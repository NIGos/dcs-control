using System.Diagnostics;
using System.Text;
using DcsVr.Core;

namespace DcsVr.Tests;

/// <summary>The engine module and the CPU optimizations: installed files, ini keys, the shader cache.</summary>
static class EngineModuleTests
{
    public static void Register()
    {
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
        Test("Low-power frame pacing greyed out on another CPU can still be switched off while it is on (Node)", () =>
        {
            // The page's rule (the Engine page's field condition, in a <uses-rules> region), run with the page's inputs: AMD CPU or not, on or off.
            var app = PageScript();
            var regions = UsesRulesRegions(app);
            Require(regions.Contains("const amdCpu = ", StringComparison.Ordinal) && regions.Contains("const lowPowerPacerEditable = ", StringComparison.Ordinal) && app.Contains("field('engineCpuOptLowPowerPacer', 'toggle', null, lowPowerPacerEditable,", StringComparison.Ordinal), "the field uses the rule");
            var script = "const engine = p => p.engineOptimizations; let state, profile;\n" + regions + "\n"
                + "const out = []; for (const cpu of [true, false, null]) for (const on of [false, true]) for (const eng of [false, true]) { state = {gpu:{amdCpu:cpu}};"
                + " out.push([cpu, on, eng, lowPowerPacerEditable({engineOptimizations:eng, engineCpuOptLowPowerPacer:on})]); } process.stdout.write(JSON.stringify(out));";
            ProcessStartInfo start = new("node") { UseShellExecute = false, RedirectStandardOutput = true, RedirectStandardError = true, CreateNoWindow = true };
            start.ArgumentList.Add("-e"); start.ArgumentList.Add(script);
            Process node;
            try { node = Process.Start(start)!; }
            catch (System.ComponentModel.Win32Exception) { Skip("node is not on PATH"); return; }
            using (node)
            {
                var output = node.StandardOutput.ReadToEndAsync(); var error = node.StandardError.ReadToEndAsync();
                if (!node.WaitForExit(30000)) { node.Kill(true); throw new Exception("node timed out"); }
                Require(node.ExitCode == 0, "node: " + error.Result);
                foreach (var row in System.Text.Json.JsonDocument.Parse(output.Result).RootElement.EnumerateArray())
                {
                    var cpu = row[0].ValueKind == System.Text.Json.JsonValueKind.Null ? (bool?)null : row[0].GetBoolean();
                    bool on = row[1].GetBoolean(), eng = row[2].GetBoolean(), editable = row[3].GetBoolean();
                    // 0.7.4: no longer tied to Engine Optimizations (the CPU optimizations run without them).
                    Require(editable == (cpu != false || on), $"cpu={cpu} on={on} engine={eng}: editable={editable}");
                }
            }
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
        Test("The CPU optimizations' terrain lookup is off unless chosen (2026-12-10 A/B: slower than DCS's own)", () =>
        {
            Require(!new VrProfile().EngineCpuOptTerrain, "new profile");
            Require(ProfilePresets.All.All(p => !p.EngineCpuOptTerrain), "no preset turns it on");
            var profile = JsonData.Deserialize<VrProfile>("{\"schemaVersion\":1,\"engineOptimizations\":true,\"engineCpuOptInflate\":true,\"engineCpuOptGroundRoutes\":true}");
            Require(!profile.EngineCpuOptTerrain && profile.UsesCpuOpt, "a profile with the other CPU options");
            var ini = ConfigurationWriters.CpuOpt(profile);
            Require(ini.Contains("TerrainLookupOpt=0\n", StringComparison.Ordinal) && ini.Contains("ZlibInflateOpt=1\n", StringComparison.Ordinal), ini);
            Require(ConfigurationWriters.CpuOpt(profile with { EngineCpuOptTerrain = true }).Contains("TerrainLookupOpt=1\n", StringComparison.Ordinal), "still available as an opt-in");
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
            // 0.7.4: without Engine Optimizations too. The module is installed for them alone, in its Perception-only mode (its
            // Lua hook loads cpu-opt\dcs_cpu_opt.dll in both modes); with every option off nothing of the module is installed, and
            // Back to stock removes all of it.
            {
                var noEngine = new VrProfile { Desktop = true, EngineCpuOptInflate = true };
                var moduleDir = Path.Combine(Path.GetDirectoryName(Path.GetDirectoryName(options))!, "Scripts", "DcsQvCull");
                var hook = Path.Combine(Path.GetDirectoryName(Path.GetDirectoryName(options))!, "Scripts", "Hooks", "DcsQvCull.lua");
                var alone = planner.Build(noEngine, inventory, Path.Combine(root, "cpu-opt/managed-noengine"));
                var aloneIni = alone.Files.Single(f => f.Path == Path.Combine(cpuOptDir, "DcsCpuOpt.ini"));
                var moduleIni = Encoding.Unicode.GetString(alone.Files.Single(f => f.Path == Path.Combine(moduleDir, "DcsQvCull.ini")).Content.AsSpan(2)).ReplaceLineEndings("\n");
                Require(noEngine.UsesCpuOpt && noEngine.EngineModuleRequired && Encoding.UTF8.GetString(aloneIni.Content).Contains("ZlibInflateOpt=1\n")
                    && alone.Files.Any(f => f.Path == Path.Combine(cpuOptDir, "dcs_cpu_opt.dll")) && alone.Files.Any(f => f.Path == hook)
                    && alone.Files.Any(f => f.Path == Path.Combine(moduleDir, "DcsQvCull.dll")) && moduleIni.Contains("\nPerceptionOnly=1\n"),
                    "Engine Optimizations off: the CPU optimizations, the module (Perception-only) and its Lua hook are installed");
                var noneOff = planner.Build(noEngine with { EngineCpuOptInflate = false }, inventory, Path.Combine(root, "cpu-opt/managed-noengine"));
                Require(!noneOff.Files.Any(f => f.Path.StartsWith(moduleDir, StringComparison.OrdinalIgnoreCase) || f.Path == hook), "every option off and Engine Optimizations off: nothing of the module");
                var stock = new OriginalsStore(Path.Combine(root, "cpu-opt/originals-noengine"));
                stock.Apply(alone);
                Require(File.Exists(aloneIni.Path) && File.Exists(hook) && stock.RestoreOriginals().Complete && !File.Exists(aloneIni.Path) && !File.Exists(hook)
                    && !File.Exists(Path.Combine(cpuOptDir, "dcs_cpu_opt.dll")), "Back to stock removes the module, its hook and the CPU optimizations installed without Engine Optimizations");
            }
            Make("cpu-opt/saved/DCS/Scripts/Hooks/DcsCpuOpt.lua", "-- standalone mod");
            Throws<InvalidDataException>(() => planner.Build(profile, inventory, managed));
        });
        Test("Unload menu hangar in flight: off by default, in VR alone it installs the hook, the module and an empty scene; on a monitor nothing", () =>
        {
            var exe = Make("hangar/bin/DCS.exe", "fixture");
            var options = Make("hangar/saved/DCS/Config/options.lua", "options = {\n\t[\"graphics\"] = {\n\t},\n\t[\"VR\"] = {\n\t\t[\"enable\"] = true,\n\t},\n}\n");
            var engine = Path.GetDirectoryName(Make("hangar/components/dcsqvcull/DcsQvCull.dll", "loader"))!;
            Make("hangar/runtime.dll", "fixture"); Make("hangar/components/dcsqvcull/DcsQvCullPayload.dll", "payload"); Make("hangar/components/dcsqvcull/DcsQvCull.lua", "-- hook");
            var planner = new DeploymentPlanner(new(null, null, null, EngineDirectory: engine));
            var scripts = Path.Combine(Path.GetDirectoryName(Path.GetDirectoryName(options))!, "Scripts");
            var scene = Path.Combine(scripts, "DcsQvCull", "empty-menu-scene.lua");
            var inventory = new InventorySnapshot { DcsExecutable = exe, OptionsPath = options, PimaxRuntime = Make("hangar/runtime.json", "{\"runtime\":{\"library_path\":\"runtime.dll\"}}") };
            var managed = Path.Combine(root, "hangar/managed");
            var files = (VrProfile p) => planner.Build(p, inventory, managed).Files;
            Require(!new VrProfile().UnloadMenuHangar, "off by default");
            var off = new VrProfile { QuadViews = QuadProvider.None, FrameGen = FrameGeneration.Off };
            Require(!files(off).Any(f => f.Path == scene) && !off.UsesEngineModule, "off: nothing");
            var on = files(off with { UnloadMenuHangar = true });
            var text = Encoding.UTF8.GetString(on.Single(f => f.Path == scene).Content);
            Require(text.Contains("function loadScene(scenePtr)") && text.Contains("function sceneVRUpdate(t, dt)") && text.Contains(":setActive()") && !text.Contains("addModel"), "a camera and no model: " + text);
            Require(on.Any(f => f.Path == Path.Combine(scripts, "Hooks", "DcsQvCull.lua")) && IniFile.Decode(on.Single(f => f.Path.EndsWith("DcsQvCull.ini")).Content).Contains("PerceptionOnly=1"), "the hook, and none of the engine optimizations");
            Require(!files(off with { UnloadMenuHangar = true, Desktop = true }).Any(f => f.Path.StartsWith(scripts, StringComparison.OrdinalIgnoreCase)), "on a monitor: nothing");
            // The hook looks for the file by this name.
            Require(File.ReadAllText(Path.Combine(workspace, "native/dcsqvcull/lua/DcsQvCull.lua")).Contains(@"Scripts\DcsQvCull\empty-menu-scene.lua"), "the hook's name for it");
        });
        Test("Engine Optimizations on with no part on deploys as off and says nothing to run; a part turned on installs the module again (GitHub #34)", () =>
        {
            var exe = Make("engine-none/bin/DCS.exe", "fixture");
            var options = Make("engine-none/saved/DCS/Config/options.lua", "options = {}");
            var engine = Path.GetDirectoryName(Make("engine-none/components/dcsqvcull/DcsQvCull.dll", "loader"))!;
            Make("engine-none/components/dcsqvcull/DcsQvCullPayload.dll", "payload");
            Make("engine-none/components/dcsqvcull/DcsQvCull.lua", "-- hook");
            Make("engine-none/components/dcsqvcull/dcs_cpu_opt.dll", "cpu opt");
            var inventory = new InventorySnapshot { DcsExecutable = exe, OptionsPath = options };
            var planner = new DeploymentPlanner(new(null, null, null, EngineDirectory: engine));
            var managed = Path.Combine(root, "engine-none/managed");
            var scripts = Path.Combine(Path.GetDirectoryName(Path.GetDirectoryName(options))!, "Scripts");
            var moduleIni = Path.Combine(scripts, "DcsQvCull", "DcsQvCull.ini"); var hook = Path.Combine(scripts, "Hooks", "DcsQvCull.lua");
            string[] Files(VrProfile p) => [.. planner.Build(p, inventory, managed).Files.Select(f => f.Path + "|" + Convert.ToHexString(System.Security.Cryptography.SHA256.HashData(f.Content))).Order(StringComparer.Ordinal)];
            string? Ini(VrProfile p) => planner.Build(p, inventory, managed).Files.SingleOrDefault(f => f.Path == moduleIni) is { } ini ? IniFile.Decode(ini.Content).ReplaceLineEndings("\n") : null;
            // Every part a bool Engine* property; these only tune parts, or run without Engine Optimizations (Perception-only).
            var notParts = new HashSet<string> { "EngineOptimizations", "EngineBeeps", "EngineThreeViews", "EngineShaderCachePrewarm",
                "EngineCpuOptInflate", "EngineCpuOptTerrain", "EngineCpuOptGroundRoutes", "EngineCpuOptLowPowerPacer", "EngineCpuOptSoundCull" };
            var parts = typeof(VrProfile).GetProperties().Where(x => x.PropertyType == typeof(bool) && x.CanWrite && x.Name.StartsWith("Engine", StringComparison.Ordinal) && !notParts.Contains(x.Name)).ToArray();
            VrProfile With(VrProfile p, System.Reflection.PropertyInfo? on)
            {
                var copy = JsonData.Deserialize<VrProfile>(JsonData.Serialize(p));
                foreach (var part in parts) part.SetValue(copy, part == on);
                // Developer mode needs its payload and settings file.
                return copy.EngineDevMode ? copy with { EngineDevPayloadPath = Make("engine-none/dev/DcsQvCullPayload.dll", "dev payload"), EngineDevIniPath = Make("engine-none/dev/DcsQvCull.ini", "[General]\n") } : copy;
            }
            var none = With(new VrProfile { Desktop = true, EngineOptimizations = true, BoostPrefetch = PrefetchFix.Off }, null);
            VrProfile one2Of(string part) => With(none, typeof(VrProfile).GetProperty(part));
            Require(none.EngineNothingToRun && !none.EnginePartsOn && !none.ForLaunch().EngineOptimizations && !none.ForLaunch().UsesEngineModule, "no part on: launched as off");
            Require(Files(none).SequenceEqual(Files(none with { EngineOptimizations = false })) && Ini(none) is null && !Files(none).Any(f => f.StartsWith(hook + "|", StringComparison.Ordinal)),
                "no hook, loader, payload or ini: " + string.Join(", ", Files(none)));
            // Each part alone needs the module, with the optimizations running (PerceptionOnly=0); so do the prefetch fix, both modes.
            // One part does something only with others (round 7 M2): written 0 alone, so alone it is nothing to run. Cull hidden
            // distant trees sits on Packed distant trees, which sits on the spread (UsesTreeCull).
            var needs = new Dictionary<string, string[]> { [nameof(VrProfile.EngineBillboardPack)] = [nameof(VrProfile.EngineBillboardSpread)],
                [nameof(VrProfile.EngineTreeCull)] = [nameof(VrProfile.EngineBillboardSpread), nameof(VrProfile.EngineBillboardPack)],
                // Leave out empty terrain items needs Skip duplicate texture requests and Faster terrain and shader paths (UsesEmptyItemSkip).
                [nameof(VrProfile.EngineEmptyItemSkip)] = [nameof(VrProfile.EngineTextureDedupe), nameof(VrProfile.EngineFastShaderPaths)] };
            foreach (var (part, partners) in needs)
            {
                var alone = With(none, typeof(VrProfile).GetProperty(part));
                Require(alone.EngineNothingToRun && !alone.EngineRuns && Ini(alone) is null, part + " alone: nothing to run");
                var both = alone; foreach (var partner in partners) typeof(VrProfile).GetProperty(partner)!.SetValue(both, true);
                Require(both.EngineRuns && Ini(both) is { } bothIni && bothIni.Contains("\nPerceptionOnly=0\n"), part + " with " + string.Join(" and ", partners));
            }
            foreach (var part in parts.Where(x => !needs.ContainsKey(x.Name)))
            {
                var one = With(none, part);
                Require(one.EnginePartsOn && !one.EngineNothingToRun && one.ForLaunch().EngineOptimizations && Ini(one) is { } ini && ini.Contains("\nPerceptionOnly=0\n"), part.Name + " alone installs the module");
            }
            foreach (var mode in new[] { PrefetchFix.Observe, PrefetchFix.Skip })
                Require(Ini(none with { BoostPrefetch = mode }) is { } prefetch && prefetch.Contains("\nPerceptionOnly=0\n") && prefetch.Contains("\nMode=" + mode.ToString().ToLowerInvariant() + "\n"), "the prefetch fix " + mode);
            // The page's lists (page.js ENGINE_PARTS and GPU_SAVINGS) are the same parts, so its "nothing to run" agrees with the launch.
            var app = PageScript();
            var regions = UsesRulesRegions(app);
            var listed = new[] { "ENGINE_PARTS", "GPU_SAVINGS" }.SelectMany(name => System.Text.RegularExpressions.Regex.Matches(
                System.Text.RegularExpressions.Regex.Match(regions, "const " + name + @" = \[([^\]]*)\]").Groups[1].Value, "'([^']+)'").Select(m => m.Groups[1].Value)).ToHashSet();
            var named = parts.Select(x => char.ToLowerInvariant(x.Name[0]) + x.Name[1..]).Except(["engineDiagnosticHooks", "engineDevMode"]).ToHashSet();
            Require(listed.SetEquals(named), "page.js lists: " + string.Join(",", listed.Except(named)) + " / C#: " + string.Join(",", named.Except(listed)));
            // The page takes "nothing to run" and what runs from the backend (ControlService.EngineFacts), not from its own list
            // (round 7 I1, C1): Packed distant trees alone is a GPU saving by the page's count, but nothing to run.
            var facts = ControlService.EngineFacts(none, Path.Combine(root, "engine-none/no-distribution"));
            Require(facts == (false, true, false) && ControlService.EngineFacts(one2Of(nameof(VrProfile.EngineCostWeights)), engine) == (true, false, true)
                && ControlService.EngineFacts(none with { EngineCpuOptInflate = true }, engine) == (false, true, true), "facts: " + facts);
            Require(regions.Contains("const engineFacts = ", StringComparison.Ordinal) && regions.Contains("function engineSummary(p)", StringComparison.Ordinal)
                && app.Contains("return engineSummary(p);", StringComparison.Ordinal), "engineFacts and engineSummary in the page's <uses-rules>, used by featureSummary");
            var script = "let state, profile;\n" + regions + "\n"
                + "const packOnly = {engineOptimizations:true, boostPrefetch:'Off', engineBillboardPack:true}; profile = packOnly; const out = [];"
                + " state = {engine:{runs:false, nothingToRun:true, moduleUsed:false}}; out.push(engineSummary(packOnly), engineRuns(packOnly));"
                + " state = {engine:{runs:true, nothingToRun:false, moduleUsed:true}}; out.push(engineSummary(packOnly), engineRuns(packOnly));"
                + " out.push(engineSummary({engineOptimizations:false})); process.stdout.write(JSON.stringify(out));";
            ProcessStartInfo nodeStart = new("node") { UseShellExecute = false, RedirectStandardOutput = true, RedirectStandardError = true, CreateNoWindow = true };
            nodeStart.ArgumentList.Add("-e"); nodeStart.ArgumentList.Add(script);
            Process? node = null;
            try { node = Process.Start(nodeStart)!; } catch (System.ComponentModel.Win32Exception) { Skip("node is not on PATH, the page's summary is not run (the rest of this test still runs)"); }
            if (node is not null) using (node)
            {
                var output = node.StandardOutput.ReadToEndAsync(); var error = node.StandardError.ReadToEndAsync();
                if (!node.WaitForExit(30000)) { node.Kill(true); throw new Exception("node timed out"); }
                Require(node.ExitCode == 0, "node: " + error.Result);
                Require(output.Result == "[\"No part is on, so nothing runs\",false,\"No CPU part on, 1 GPU saving\",true,\"DCS as shipped\"]", output.Result);
            }
            // The Engine page, its suite button and note, the in-flight key and the recorders' option follow what runs, never the
            // switch alone (the "Launch DCS installs it" note stayed forever with no part on).
            string Body(string name) { var body = app[app.IndexOf(name, StringComparison.Ordinal)..]; return body[..body.IndexOf("\n}\n", StringComparison.Ordinal)]; }
            var engineBody = Body("function renderEngine()");
            Require(!engineBody.Contains("profile.engineOptimizations", StringComparison.Ordinal) && !engineBody.Contains("profile?.engineOptimizations", StringComparison.Ordinal)
                && engineBody.Contains("!engineRuns(profile)", StringComparison.Ordinal), "renderEngine follows what runs, not the switch alone");
            Require(Body("function renderSuiteNote()").Contains("!engineRuns(profile) ?", StringComparison.Ordinal), "the suite note says a part must be on");
            // (The recorders' option keeps the switch: a recorder on is a part on, so it runs; it is a twin of a C# rule.)
            Require(app.Contains("used:p => engineRuns(p),name:'Engine Optimizations'", StringComparison.Ordinal), "the in-flight key");
            // The test suite (round 7 I2): refused for a DCS started with nothing to run or Perception-only, as the module ignores it.
            Require(EngineOptimizations.SuiteRefusal(none) is { } refusedNone && refusedNone.Contains("nothing to run", StringComparison.Ordinal)
                && EngineOptimizations.SuiteRefusal(none with { EngineOptimizations = false, EngineCpuOptInflate = true }) is not null
                && EngineOptimizations.SuiteRefusal(one2Of(nameof(VrProfile.EngineCostWeights))) is null && EngineOptimizations.SuiteRefusal(null) is null, "suite refusal");
            var nativeWorker = File.ReadAllText(Path.Combine(workspace, "native/dcsqvcull/src/main/worker.inc"));
            Require(nativeWorker.Contains("suite: run_suite.flag ignored: Perception-only mode runs no test suite", StringComparison.Ordinal), "the module says it ignores the flag instead of logging a start");
            // Another feature that needs the module (the CPU optimizations here; Depth boost, 3D audio, the DLSS options alike): the
            // module runs Perception-only, exactly as with Engine Optimizations off.
            var cpu = none with { EngineCpuOptInflate = true };
            Require(Ini(cpu) is { } cpuIni && cpuIni.Contains("\nPerceptionOnly=1\n") && Files(cpu).SequenceEqual(Files(cpu with { EngineOptimizations = false })), "with the CPU optimizations: Perception-only, as with them off");
            // Live mode: the engine parts are live only when DCS started with a part on; turning one on waits for the next launch.
            var journal = new TransactionJournal { Id = "t", ProfileId = "p", AppVersion = ProductInfo.Version, Entries = [new() { Path = moduleIni, InstalledSha256 = "x" }] };
            // The last part on waits too: off, the next launch has no module to write it for.
            var one2 = one2Of(nameof(VrProfile.EngineShaderTimeCache)); var two2 = one2 with { EngineCostWeights = true };
            Require(!LiveSettings.AvailableFields(cpu, journal).Contains("engineShaderTimeCache") && LiveSettings.AvailableFields(one2, journal).Contains("engineCostWeights")
                && !LiveSettings.AvailableFields(one2, journal).Contains("engineShaderTimeCache") && LiveSettings.AvailableFields(two2, journal).Contains("engineShaderTimeCache"), "live: not from nothing, still with a part on");
            // The diagnostic table: no "!!" for a module not installed for nothing.
            var row = Diagnostics.ConfiguredVsRan(none, null, null, null, null, null).Single(r => r.Part == "Engine Optimizations");
            Require(row is { Configured: "on, no part on", Ran: "nothing to run (installed as with them off)", Mismatch: false }, row.ToString());
            // Turning a part on redeploys: the plan differs, so Launch DCS applies again.
            Require(!Files(one2).SequenceEqual(Files(none)) && Ini(one2) is not null, "the next Apply or Launch installs the module");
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
        Test("DcsQvCull.ini trim: the module reads the same values as from the old full template", () =>
        {
            // The keys the old template wrote as constants, dropped from the ini (R107 F07), with the default the payload uses for
            // a missing key (ConfigurationWriters.DcsQvCullConstantTable; each checked against its read). Retired keys are not
            // read at all; a missing one is the same as the old constant 0. Developer mode writes them all again.
            var dropped = ConfigurationWriters.DcsQvCullConstants.ToDictionary(c => (c.Section, c.Key), c => c.Value);
            Require(dropped.Count == 167, "195 constant keys (SrvTailTrim is written since W-18) and SwapProbe, less the 29 of removed switches: " + dropped.Count);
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
            // Keys of features newer than the frozen template that are always written (0 when off), so no old file had them:
            // [D3D] BillboardVbSpread (Faster distant trees), [D3D] BillboardPack (Packed distant trees) and [ChainFast]
            // AsubGpuGrid (Faster object culling), after 0.7.4; module default 0 = what the old file meant.
            // [Perception] CockpitTrueIpdOwnshipOneRead (small exact lever R3, module default 0 = what the old file meant), and
            // [D3D] EarlyShaders=3, written for a new profile since Skip unused effects is on by default (small exact levers).
            // Small exact 2: [D3D] PassInfoCache=1, [Color] CheckBoundCache=1 (module default 0) and [Log] Census=0 (module
            // default 1 until 2026-12-08, 0 since; 1 with Diagnostics), written since the second small exact round.
            // GitHub #64: [Perception] SymbologyHelmetOnly=1 with frame generation and Sharp HUD off (module default 0).
            // [D3D] BillboardPrefilterCache with Faster distant trees (GO set 2026-12-10, module default 0).
            var newSinceTrim = new HashSet<(string, string)> { ("D3D", "BillboardVbSpread"), ("D3D", "BillboardPack"), ("ChainFast", "AsubGpuGrid"),
                ("Perception", "CockpitTrueIpdOwnshipOneRead"), ("D3D", "EarlyShaders"), ("D3D", "PassInfoCache"), ("Color", "CheckBoundCache"), ("Log", "Census"),
                ("Perception", "SymbologyHelmetOnly"), ("D3D", "BillboardPrefilterCache"),
                // Packed distant trees by limiter (GO 2026-12-14, module defaults 0).
                ("D3D", "BillboardPinAtCreation"), ("D3D", "TreesByLimit"),
                // On by default since 0.8 (GO 2026-12-22, module defaults 0).
                ("D3D", "TreeCull"), ("D3D", "EmptyItemSkip"), ("D3D", "EmptyItemSkipView"), ("D3D", "EmptyItemSkipFlight"), ("D3D", "PayloadLean"), ("D3D", "CubeOverlap"), ("Water", "SkipHiddenWater"),
                // Even lights, on by default with Quad Views (GOOD 2026-12-24, module defaults 0).
                ("Color", "StarSize"), ("Views", "LampLight"), ("Views", "SunGlare") };
            // Constants whose module default changed on purpose after the trim (old template value, default now): [Model]
            // GBufferRecorderCockpit 0 -> 1 (2026-12-03, GROUND #1: cockpit G-buffer draws recorded, verified exact live).
            // Overhead audit 2026-12-08: [Log] StatsIntervalSec 2 -> 10 and DumpViews 1 -> 0 (the stats line every 10 s; no view dump formatted on the render thread).
            // Keys of the old template the module no longer reads, so neither file writes them: [General] SigScan (S6: the
            // hook_sigs.h signature scan it switched is gone; DCS code is always found by content, the key is retired).
            // 2026-12-25: the closed shadow, thread, timer and D3D11 call experiments and three closed counters, the A/B against the old 24-byte texture table,
            // the closed levers of our own: pass flush, direct and parallel upload, the module's own pacer (the module has retired their switches).
            var goneSinceTrim = new HashSet<(string, string)> { ("General", "SigScan"),
                ("Shadow", "TightCasters"), ("Shadow", "DebugInvert"), ("Scene", "CollectThreadsMax"), ("Scene", "FineTimerResolution"), ("Effects", "SkipSameConstantUpload"), ("D3D", "Filter"),
                ("Bench", "ThreadsB"), ("Suite", "BenchShadow"), ("Suite", "BenchThreads"), ("Suite", "BenchIsolation"), ("Suite", "BenchTimerRes"), ("Suite", "BenchCbUpload"), ("Suite", "BenchFilter"),
                ("Suite", "ForwardRecCount"), ("Suite", "JoinTailCount"), ("Suite", "PeriphCensus"), ("Suite", "BenchTexTable"),
                ("General", "LowPowerPacer"), ("General", "LowPowerPacerTimeoutUs"), ("Model", "ParallelUpload"), ("Model", "DirectUpload"), ("Model", "PassFlush"),
                ("Suite", "BenchPacer"), ("Suite", "BenchParallelUpload"), ("Suite", "DirectUploadCount"), ("Suite", "DirectUploadVerify"), ("Suite", "BenchDirectUpload"),
                ("Suite", "BenchPassFlush"), ("Suite", "BenchPassFlushMask") };
            var changedDefaults = new Dictionary<(string, string), (string Old, string Now)> { [("Model", "GBufferRecorderCockpit")] = ("0", "1"), [("Log", "StatsIntervalSec")] = ("2", "10"), [("Log", "DumpViews")] = ("1", "0") };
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
                    if (goneSinceTrim.Contains((section, key))) { Require(!now.ContainsKey((section, key)), $"{name}: [{section}] {key} is retired but still written"); continue; }
                    if (now.TryGetValue((section, key), out var kept))
                    {
                        var want = changedDefaults.TryGetValue((section, key), out var c0) && value == c0.Old ? c0.Now : value;  // developer mode writes the new default
                        // GitHub #64: a profile-driven change, not the trim's: the symbology layer runs for the helmet with frame generation.
                        if ((section, key) == ("Perception", "SymbologyExport") && profile.UsesHelmetSymbology) want = "1";
                        // W-18 (GO 2026-12-12): [Model] SrvTailTrim is written with State filter, so a profile with it on writes 1.
                        if ((section, key) == ("Model", "SrvTailTrim")) want = now[("D3D", "SplitFilter")];  // the same switch, written the same way
                        Require(kept == want, $"{name}: [{section}] {key}={kept}, was {value}"); continue;
                    }
                    Require(dropped.TryGetValue((section, key), out var dflt), $"{name}: [{section}] {key} dropped but not a default-equal key");
                    if (changedDefaults.TryGetValue((section, key), out var ch)) { Require(value == ch.Old && dflt == ch.Now, $"{name}: [{section}] {key}: intended change {ch.Old} -> {ch.Now}, got {value} -> {dflt}"); continue; }
                    Require(value == dflt, $"{name}: [{section}] {key} was {value}, the module's default is {dflt}");
                }
                Require(now.Keys.All(k => old.ContainsKey(k) || newSinceTrim.Contains(k)), name + ": a key the old template did not write: " + string.Join(", ", now.Keys.Where(k => !old.ContainsKey(k) && !newSinceTrim.Contains(k))));
                if (profile is { EngineOptimizations: true, EngineDevMode: true })
                {
                    // A payload built elsewhere may be older than the vendored defaults: every constant is written, as the defaults.
                    Require(dropped.All(d => now.TryGetValue(d.Key, out var written) && written == d.Value), name + ": constants missing or not the defaults: " + string.Join(", ", dropped.Where(d => now.GetValueOrDefault(d.Key) != d.Value).Select(d => d.Key)));
                    Require(old.Keys.Where(k => !goneSinceTrim.Contains(k)).All(now.ContainsKey), name + ": every key of the old full file still read");
                    continue;
                }
                Require(dropped.Keys.All(k => !now.ContainsKey(k)), name + ": a constant key is still written: " + string.Join(", ", dropped.Keys.Where(now.ContainsKey)));
                // The size of what the trim left: the keys added since are not its work.
                var trimmed = string.Join("\n", newText.ReplaceLineEndings("\n").Split('\n').Where(l => !newSinceTrim.Any(k => l.StartsWith(k.Item2 + "=", StringComparison.Ordinal))));
                Require(trimmed.Length < oldText.Length / 2, $"{name}: {trimmed.Length} of {oldText.Length} characters (without the keys added since)");
            }
        });
        Test("Unload menu hangar is written only when on: an earlier version still loads the other profiles", () =>
        {
            var on = JsonData.Serialize(new VrProfile { UnloadMenuHangar = true });
            Require(on.Contains("\"unloadMenuHangar\"") && JsonData.Deserialize<VrProfile>(on).UnloadMenuHangar && !JsonData.Serialize(new VrProfile()).Contains("MenuHangar", StringComparison.OrdinalIgnoreCase), on);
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
            foreach (var section in new[] { "[Cull]", "[Shadow]", "[Threads]", "[Governor]", "[Bench]", "[Suite]" })
                Require(!ini.Contains(section + "\r\n") && !ini.Contains(section + "\n"), "no constant-only section: " + section);
            // [Log] holds only the collect census switch (small exact 2: Census=0, 1 with Diagnostics), no constant.
            Require(ini.ReplaceLineEndings("\n").Contains("\n[Log]\nCensus=0\n\n"), "[Log]: Census=0 only");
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
                && ConfigurationWriters.DcsQvCull(on with { EngineShaderTimeCache = false }).Contains("TaskQueueClock=1"));
            // GitHub #28: Faster terrain and shader paths ([D3D] ChainFast / ShaderFast, module defaults 7 / 3): on (default)
            // writes nothing, so the ini is unchanged; off writes both keys 0 under [D3D]. Live like its siblings.
            var fastOff = ConfigurationWriters.DcsQvCull(on with { EngineFastShaderPaths = false }).ReplaceLineEndings("\n");
            var d3dSection = fastOff[fastOff.IndexOf("\n[D3D]\n", StringComparison.Ordinal)..];
            d3dSection = d3dSection[..d3dSection.IndexOf("\n[", 1, StringComparison.Ordinal)];
            Require(new VrProfile().EngineFastShaderPaths && !ini.Contains("ChainFast=") && !ini.Contains("ShaderFast")
                && d3dSection.Contains("\nChainFast=0\n") && d3dSection.Contains("\nShaderFast=0"), "ChainFast / ShaderFast off under [D3D] only when the toggle is off");
            Require(LiveSettings.Find("engineFastShaderPaths") is { Kind: LiveSettings.Kind.Engine } && LiveSettings.IsLiveKey(LiveSettings.EngineFile, "D3D.ChainFast", null, "0")
                && LiveSettings.IsLiveKey(LiveSettings.EngineFile, "D3D.ShaderFast", "0", null), "Faster terrain and shader paths is live");
            // Faster distant trees ([D3D] BillboardVbSpread, vb_spread.h): on by default, 256 written under [D3D] with Engine
            // Optimizations on; 0 with the toggle off or Engine Optimizations off (the module then installs nothing). Live; the
            // profile keeps it only when changed (0.7.4 rejects unknown keys).
            static string D3d(string text) { var t = text.ReplaceLineEndings("\n"); var d = t[t.IndexOf("\n[D3D]\n", StringComparison.Ordinal)..]; return d[..d.IndexOf("\n[", 1, StringComparison.Ordinal)]; }
            Require(new VrProfile().EngineBillboardSpread && on.UsesBillboardSpread && D3d(ini).Contains("\nBillboardVbSpread=256")
                && D3d(ConfigurationWriters.DcsQvCull(on with { EngineBillboardSpread = false })).Contains("\nBillboardVbSpread=0")
                && !(on with { EngineOptimizations = false }).UsesBillboardSpread
                && D3d(ConfigurationWriters.DcsQvCull(on with { EngineOptimizations = false })).Contains("\nBillboardVbSpread=0"), "BillboardVbSpread 256 on, 0 off or with Engine Optimizations off");
            Require(LiveSettings.Find("engineBillboardSpread") is { Kind: LiveSettings.Kind.Engine } && LiveSettings.IsLiveKey(LiveSettings.EngineFile, "D3D.BillboardVbSpread", "0", "256")
                && LiveSettings.IsLiveKey(LiveSettings.EngineFile, "D3D.BillboardVbSpread", "256", "0"), "Faster distant trees is live both ways");
            {
                var bbSaved = JsonData.Serialize(new VrProfile());
                var bbOff = new VrProfile() with { EngineBillboardSpread = false };
                Require(!bbSaved.Contains("engineBillboardSpread", StringComparison.Ordinal) && JsonData.Serialize(bbOff).Contains("\"engineBillboardSpread\": false", StringComparison.Ordinal)
                    && JsonData.Deserialize<VrProfile>(JsonData.Serialize(bbOff)) == bbOff && JsonData.ProfileNode(new VrProfile())["engineBillboardSpread"]?.GetValue<bool>() == true,
                    "engineBillboardSpread is written only when off; the interface sees the default");
            }
            // Packed distant trees ([D3D] BillboardPack, bb_pack.h): on by default, ConfigurationWriters.BillboardPackOn (272: K16 in the G-buffer and the flat shadow pass) written under [D3D] with Engine
            // Optimizations and Faster distant trees on; 0 with the toggle off, the spread off or Engine Optimizations off (the
            // module applies it only with the spread on anyway). Live; the profile keeps it only when changed.
            Require(new VrProfile().EngineBillboardPack && on.UsesBillboardPack && D3d(ini).Contains("\nBillboardPack=" + ConfigurationWriters.BillboardPackOn)
                && D3d(ConfigurationWriters.DcsQvCull(on with { EngineBillboardPack = false })).Contains("\nBillboardPack=0")
                && !(on with { EngineBillboardSpread = false }).UsesBillboardPack
                && D3d(ConfigurationWriters.DcsQvCull(on with { EngineBillboardSpread = false })).Contains("\nBillboardPack=0")
                && D3d(ConfigurationWriters.DcsQvCull(on with { EngineBillboardSpread = false })).Contains("\nBillboardVbSpread=0")
                && !(on with { EngineOptimizations = false }).UsesBillboardPack
                && D3d(ConfigurationWriters.DcsQvCull(on with { EngineOptimizations = false })).Contains("\nBillboardPack=0"), "BillboardPack on, 0 off, with the spread off or with Engine Optimizations off");
            Require(LiveSettings.Find("engineBillboardPack") is { Kind: LiveSettings.Kind.Engine } && LiveSettings.IsLiveKey(LiveSettings.EngineFile, "D3D.BillboardPack", "0", "272")
                && LiveSettings.IsLiveKey(LiveSettings.EngineFile, "D3D.BillboardPack", "272", "0"), "Packed distant trees is live both ways");
            {
                var bpSaved = JsonData.Serialize(new VrProfile());
                var bpOff = new VrProfile() with { EngineBillboardPack = false };
                Require(!bpSaved.Contains("engineBillboardPack", StringComparison.Ordinal) && JsonData.Serialize(bpOff).Contains("\"engineBillboardPack\": false", StringComparison.Ordinal)
                    && JsonData.Deserialize<VrProfile>(JsonData.Serialize(bpOff)) == bpOff && JsonData.ProfileNode(new VrProfile())["engineBillboardPack"]?.GetValue<bool>() == true,
                    "engineBillboardPack is written only when off; the interface sees the default");
            }
            // Faster object culling ([ChainFast] AsubGpuGrid, asub_grid.h): on by default, 1 written under [ChainFast] with Engine
            // Optimizations on; 0 with the toggle off or Engine Optimizations off (the module then installs nothing). Live; the
            // profile keeps it only when changed (0.7.4 rejects unknown keys).
            static string Cf(string text) { var t = text.ReplaceLineEndings("\n"); var i = t.IndexOf("\n[ChainFast]\n", StringComparison.Ordinal); if (i < 0) return ""; var d = t[i..]; var e = d.IndexOf("\n[", 1, StringComparison.Ordinal); return e < 0 ? d : d[..e]; }
            Require(new VrProfile().EngineAsubGpuGrid && on.UsesAsubGpuGrid && Cf(ini).Contains("\nAsubGpuGrid=1")
                && Cf(ConfigurationWriters.DcsQvCull(on with { EngineAsubGpuGrid = false })).Contains("\nAsubGpuGrid=0")
                && !(on with { EngineOptimizations = false }).UsesAsubGpuGrid
                && Cf(ConfigurationWriters.DcsQvCull(on with { EngineOptimizations = false })).Contains("\nAsubGpuGrid=0")
                && !D3d(ini).Contains("AsubGpuGrid"), "AsubGpuGrid 1 on, 0 off or with Engine Optimizations off, under [ChainFast]");
            Require(LiveSettings.Find("engineAsubGpuGrid") is { Kind: LiveSettings.Kind.Engine } && LiveSettings.IsLiveKey(LiveSettings.EngineFile, "ChainFast.AsubGpuGrid", "0", "1")
                && LiveSettings.IsLiveKey(LiveSettings.EngineFile, "ChainFast.AsubGpuGrid", "1", "0"), "Faster object culling is live both ways");
            {
                var agSaved = JsonData.Serialize(new VrProfile());
                var agOff = new VrProfile() with { EngineAsubGpuGrid = false };
                Require(!agSaved.Contains("engineAsubGpuGrid", StringComparison.Ordinal) && JsonData.Serialize(agOff).Contains("\"engineAsubGpuGrid\": false", StringComparison.Ordinal)
                    && JsonData.Deserialize<VrProfile>(JsonData.Serialize(agOff)) == agOff && JsonData.ProfileNode(new VrProfile())["engineAsubGpuGrid"]?.GetValue<bool>() == true,
                    "engineAsubGpuGrid is written only when off; the interface sees the default");
            }
            // Developer mode: [Dev] paths only while it is on; full paths to existing files, otherwise refused or flagged.
            Require(ini.Contains("PayloadPath=\r\n") || ini.Contains("PayloadPath=\n"));
            var devPayload = Make("engine/dev/build/DcsQvCullPayload.dll", "dev"); var devIni = Make("engine/dev/DcsQvCull.dev.ini", "[Timing]");
            var dev = on with { EngineDevMode = true, EngineDevPayloadPath = devPayload, EngineDevIniPath = devIni };
            var devText = ConfigurationWriters.DcsQvCull(dev);
            Require(devText.ReplaceLineEndings("\n").Contains("\n[Governor]\nEnabled=1\n") && devText.Contains("SaccadeHoldFrames=6") && !ini.Contains("SaccadeHoldFrames") && !devText.Contains("SigScan") && !ini.Contains("[Governor]"), "developer mode writes the constants explicitly, the normal ini does not");
            Require(devText.Contains("PayloadPath=" + devPayload) && devText.Contains("IniPath=" + devIni) && !ConfigurationWriters.DcsQvCull(dev with { EngineDevMode = false }).Contains(devPayload));
            Require(!ProfileValidation.Validate(dev).Any(i => i.Code.StartsWith("engine-dev")));
            Require(ProfileValidation.Validate(dev with { EngineDevIniPath = null }).Any(i => i.Code == "engine-dev" && i.Severity == IssueSeverity.Error));
            Require(ProfileValidation.Validate(dev with { EngineDevPayloadPath = "relative.dll" }).Any(i => i.Code == "engine-dev"));
            Require(ProfileValidation.Validate(dev with { EngineDevPayloadPath = devPayload + "\nx.dll" }).Any(i => i.Code == "engine-dev"));
            Require(ProfileValidation.Validate(dev with { EngineDevPayloadPath = Path.Combine(root, "engine/none.dll") }).Any(i => i.Code == "engine-dev-missing" && i.Severity == IssueSeverity.Warning));
            Require(ProfileValidation.Validate(on with { NeuralRendering = true, QuadViews = QuadProvider.QuadViewsFoveated, EngineToggleKey = NeuralHotkeys.Default }).Any(i => i.Code == "hotkey-conflict"));
            Require(!ProfileValidation.Validate(on with { EngineOptimizations = false, NeuralRendering = true, QuadViews = QuadProvider.QuadViewsFoveated, EngineToggleKey = NeuralHotkeys.Default }).Any(i => i.Code == "hotkey-conflict"));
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
            // What the module writes while DCS runs: after that dcs.log, which was ahead of the clock only for the check above.
            File.SetLastWriteTimeUtc(dcsLog, DateTime.UtcNow);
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
            Require(EngineOptimizations.Read(options, dcsLog, dcsRunning: true).Warnings.Any(w => w == "Own aircraft at true depth is off: it does not support this DCS version. Depth boost still runs."), "Ownship matching off is reported");
            // A DCS build the timing helpers were not analysed for (a future DCS): one plain line, once, whichever helpers said so.
            Require(!EngineOptimizations.Read(options, dcsLog, dcsRunning: true).Warnings.Any(w => w.Contains("not been checked", StringComparison.Ordinal)), "no unknown-build line before the module says so");
            File.AppendAllText(log, "\n21:07:40.000   frame start: Visualizer.dll is not an analysed build; OpenXR calls not timed\n21:07:41.000   view profile: Visualizer.dll is not an analysed build; pacer wait not read");
            Require(EngineOptimizations.Read(options, dcsLog, dcsRunning: true).Warnings.Count(w => w == "Some frame timing helpers are off: they do not support this DCS version. Everything else runs.") == 1, "an unknown DCS build is reported once");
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
        Test("Engine page: the shader cache is listed again only when its folder's write time changes", () =>
        {
            var cache = Path.Combine(root, "shader-cache-stats/g"); Directory.CreateDirectory(cache);
            File.WriteAllText(Path.Combine(cache, "a.qvc"), "one"); File.WriteAllText(Path.Combine(cache, "b.qvc"), "two");
            var written = Directory.GetLastWriteTimeUtc(cache);
            Require(EngineShaderCache.CachedStats(cache) == (2, 6L), "first reading lists the folder");
            // An entry that grows in place (never done by the module) leaves the folder's write time as it was: not listed again.
            File.AppendAllText(Path.Combine(cache, "a.qvc"), "-grown"); Directory.SetLastWriteTimeUtc(cache, written);
            Require(EngineShaderCache.CachedStats(cache) == (2, 6L), "same write time: the last listing, the folder is not read");
            // A new entry (the module writes a temporary file, then renames it) changes the write time: listed again.
            File.WriteAllText(Path.Combine(cache, "c.qvc.7.tmp"), "three"); File.Move(Path.Combine(cache, "c.qvc.7.tmp"), Path.Combine(cache, "c.qvc"));
            Directory.SetLastWriteTimeUtc(cache, written.AddSeconds(5));
            Require(EngineShaderCache.CachedStats(cache) == (3, (long)"one-grown".Length + "two".Length + "three".Length), "a new entry: listed again");
            Require(EngineShaderCache.Clear(cache).Files == 3 && EngineShaderCache.CachedStats(cache) == (0, 0L) && EngineShaderCache.CachedStats(null) == (0, 0L), "cleared or no folder: 0 variants");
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
            Require(!ProfileValidation.Validate(on).Any(i => i.Message.Contains("emulated", StringComparison.OrdinalIgnoreCase) || i.Message.Contains("Multi-threading without driver support", StringComparison.Ordinal) || i.Message.Contains("EXPERIMENTAL", StringComparison.Ordinal)), "no warning for it");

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
            Require(!EngineOptimizations.Read(options, null, false).Warnings.Any(w => w.Contains("run without driver support, with a smaller gain", StringComparison.Ordinal)), "driver command lists: no emulated-lists note");
            // The recorders ran on emulated lists on a PC with an NVIDIA card (DCS on the iGPU here): the page says what gives the full gain.
            File.WriteAllText(log, "loader: starting payload\nenv: GPU Intel(R) UHD Graphics 770 (DCS's device, vendor 0x8086), driver 31.0; DriverCommandLists=0 (recorders on emulated lists)\n"
                + "gbuffer recorder: no driver command lists; RecordersEmulatedLists on (ini key or flag file): recording on the runtime's emulated lists\n");
            File.SetLastWriteTimeUtc(log, DateTime.UtcNow.AddMinutes(3));
            var emulatedStatus = EngineOptimizations.Read(options, null, false);
            Require(emulatedStatus.NoDriverCommandLists && emulatedStatus.Warnings.Count(w => w.Contains("run without driver support, with a smaller gain", StringComparison.Ordinal)) == 1
                && emulatedStatus.Warnings.Any(w => w.Contains("DCS runs on Intel(R) UHD Graphics 770, not on the NVIDIA card", StringComparison.Ordinal)), "NVIDIA PC on emulated lists: why, and the fix");
            var adapters = GpuInfo.Adapters;
            try
            {
                GpuInfo.Adapters = () => [radeon];
                Require(!EngineOptimizations.Read(options, null, false).Warnings.Any(w => w.Contains("run without driver support, with a smaller gain", StringComparison.Ordinal)), "AMD only on emulated lists: nothing to fix, no note");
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
    }
}
