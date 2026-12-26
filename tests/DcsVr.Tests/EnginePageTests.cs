using System.Text;
using DcsVr.Core;

namespace DcsVr.Tests;

/// <summary>What the Engine page and Checks say of the engine module, read from its logs.</summary>
static class EnginePageTests
{
    public static void Register()
    {
        Test("Engine page log reading: a log read again after it grew gives the same lines as a whole read (rewritten, BOM, partial line, CRLF)", () =>
        {
            var path = Path.Combine(root, "grown-log", "DcsQvCull.log"); Directory.CreateDirectory(Path.GetDirectoryName(path)!);
            List<string> Whole() { using var s = new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.ReadWrite); using var r = new StreamReader(s); return [.. r.ReadToEnd().Split('\n').Select(l => l.TrimEnd('\r'))]; }
            void Same(string step) { var a = EngineOptimizations.ReadShared(path)!; var b = Whole(); Require(a.SequenceEqual(b), step + ": " + a.Count + " vs " + b.Count + " lines"); }
            void Append(string text) { using var s = new FileStream(path, FileMode.Append, FileAccess.Write, FileShare.ReadWrite); var bytes = Encoding.UTF8.GetBytes(text); s.Write(bytes); }
            File.WriteAllText(path, "10:00:00.001 DcsQvCull loader started\r\n10:00:00.002 loader: starting payload");
            Same("start, partial last line");
            Append(" active.dll (generation 1)\r\n10:00:01.000 stats: timer=cache\r\n");
            Same("the partial line completed, ends with a line break");
            Append(string.Concat(Enumerable.Range(0, 3000).Select(i => $"10:00:{i % 60:00}.000 stats: n={i} è ü\n")));
            Same("thousands of lines, non-ASCII");
            // Split a two-byte character across two appends.
            var e = Encoding.UTF8.GetBytes("é"); using (var s = new FileStream(path, FileMode.Append, FileAccess.Write, FileShare.ReadWrite)) s.Write(e, 0, 1);
            EngineOptimizations.ReadShared(path);
            using (var s = new FileStream(path, FileMode.Append, FileAccess.Write, FileShare.ReadWrite)) s.Write(e, 1, 1);
            Append("\n");
            Same("a character split across two reads");
            // DCS starts again: the log is written from the start (longer than before, or shorter).
            File.WriteAllText(path, "11:00:00.001 DcsQvCull loader started\n" + string.Concat(Enumerable.Range(0, 4000).Select(i => $"line {i}\n")));
            Same("rewritten, longer");
            File.WriteAllText(path, "12:00:00.001 DcsQvCull loader started\n");
            Same("rewritten, shorter");
            // Written again with the same start and a last line of the same length, then a longer one (the Engine page tests do this).
            var fixture = string.Concat(Enumerable.Range(0, 50).Select(i => $"17:00:{i:00}.000 fixture line {i}\n"));
            File.WriteAllText(path, fixture + "17:05:00.000 water skip status: on\n"); Same("fixture A");
            File.WriteAllText(path, fixture + "17:05:00.000 asub grid status: on\n"); Same("fixture B, same start and length");
            File.WriteAllText(path, fixture + "17:05:00.000 shader fast status: off (unknown build)\n"); Same("fixture C, same start, longer");
            File.WriteAllBytes(path, [0xEF, 0xBB, 0xBF, .. Encoding.UTF8.GetBytes("bom line\nsecond\n")]);
            Same("UTF-8 byte order mark");
            File.WriteAllText(path, "utf16 line\nsecond\n", Encoding.Unicode);
            Same("UTF-16 (read whole, as before)");
            File.WriteAllText(path, "");
            Same("empty");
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
            Require(line is { State: CheckState.Warning } && line.Detail.Contains("Some frame timing helpers are off: they do not support this DCS version.") && line.Detail.Contains("Sharp HUD is off: it does not support this DCS version.")
                && !line.Detail.Contains("command lists") && !line.Detail.Contains("Multi-threaded G-buffer"), "frame generation, Engine Optimizations off: " + line?.Detail);
            // Nothing to say: a profile without the module, or a log without such lines.
            Require(!Readiness.Check(new VrProfile { FrameGen = FrameGeneration.Off, EvenLightsCity = false, EvenLightsStars = false, EvenLightsSun = false }, inventory, service).Checks.Any(c => c.Id == "engine-dcs-version"), "no module, no line");
            File.WriteAllText(log, "21:07:00.000 loader: starting payload active_1.dll (generation 1)\n");
            Require(!Readiness.Check(frameGen, inventory, service).Checks.Any(c => c.Id == "engine-dcs-version"), "a known build, no line");
            // Depth boost's dual camera on a build whose G-buffer pass it does not know: off, said on the Engine page and in Checks.
            File.AppendAllText(log, "21:08:00.000 cockpit ipd: build mismatch (G-buffer pass execute not hooked); off\n");
            Require(EngineOptimizations.Read(options, null, false).VersionWarnings.Single().Contains("Depth boost is off"), "dual camera build mismatch");
            // A safety check that latched in flight is not a DCS version problem: Engine page only, not the Checks line.
            File.AppendAllText(log, "21:09:00.000 shadow recorder: verify mismatch latched; off\n21:09:01.000 frame heap: exception 0xc0000005 contained; off\n");
            var latched = EngineOptimizations.Read(options, null, false);
            Require(latched.VersionWarnings.Count == 1 && latched.Warnings.Any(w => w.StartsWith("Multi-threaded shadows turned itself off: it caught a problem while running and stopped.", StringComparison.Ordinal))
                && latched.Warnings.Any(w => w.StartsWith("Frame memory per thread turned itself off: it caught a problem while running and stopped.", StringComparison.Ordinal)), "latched: " + string.Join(" | ", latched.Warnings));
            Require(Readiness.Check(frameGen, inventory, service).Checks.Single(c => c.Id == "engine-dcs-version") is var dv && !dv.Detail.Contains("shadow recorder") && !dv.Detail.Contains("Frame memory"), "Checks line without the latches");
            // A part whose code bytes do not match the analysed build is one.
            File.AppendAllText(log, "21:09:02.000 model allocator: Visualizer.dll code does not match the analysed build; off\n");
            var build = EngineOptimizations.Read(options, null, false);
            Require(build.VersionWarnings.Count == 2 && build.VersionWarnings.Any(w => w == "Model data allocator is off: it does not support this DCS version. The other optimizations still run."), "build mismatch: " + string.Join(" | ", build.VersionWarnings));
            // HUD after DLSS: the autoexec.cfg of the selected Saved Games folder (an open beta here), not always Saved Games\DCS.
            var hud = Readiness.Check(new VrProfile { NeuralRendering = true }, inventory, service).Checks.Single(c => c.Id == "hud-after-dlss");
            Require(hud.Detail.Contains(Path.Combine("DCS.openbeta", "Config", "autoexec.cfg")) && !hud.Detail.Contains(@"Saved Games\DCS\Config"), hud.Detail);
        });
        Test("An engine part that turned itself off says why, in plain words, when the module's line gives a reason (GitHub #67)", () =>
        {
            // Refusal lines as the module writes them (native/dcsqvcull/src), the reason the status names.
            foreach (var (line, reason) in new (string, string?)[] {
                         ("shadow recorder: shadow batching's leaders still swap [item+0xd4] (slot-5 copy or ShadowMapRenderable code not as analysed); unavailable", "this DCS build isn't recognised"),
                         ("cascade cache: GraphicsCore.dll is not the analysed build (SceneRender slot 1 / parseShadowMap); unavailable", "this DCS build isn't recognised"),
                         ("shadow batching: NGModel vtables do not match this build (ShadowMapRenderable); skipped", "this DCS build isn't recognised"),
                         ("task-queue clock: unexpected bytes at edCore+0x1234; skipped", "this DCS build isn't recognised"),
                         ("off (unknown build: DCS's terrain compute kernels were not identified; they run stock)", "this DCS build isn't recognised"),
                         ("model allocator: unknown patch at NGModel+0x1234; not installed", "another program had already changed DCS's code there"),
                         ("shadow recorder: no memory for the jobs; unavailable", "there wasn't enough memory for it"),
                         ("shadow recorder: disabled for this session (access violation in a probed caster draw)", "it caught a problem while running and stopped"),
                         ("split filter: off for this session (verify mismatch or fault)", "it caught a problem while running and stopped"),
                         ("cascade cache: latched off: its cache textures released", "it caught a problem while running and stopped"),
                         ("off (safety: an exactness check differed from DCS's own grid; DCS's own grid from now on)", "it caught a problem while running and stopped"),
                         ("cascade cache: the SceneRender slot could not be hooked; unavailable", "a check on DCS's code failed"),
                         ("split filter: could not patch the call sites; off", "a check on DCS's code failed"),
                         ("frame heap: could not hook every reset_memory import (2/3); not installed", "a check on DCS's code failed"),
                         ("shadow recorder: RenderGraph::render entry not hooked; unavailable", "a check on DCS's code failed"),
                         ("task-queue clock: could not patch edCore+0x1234 safely", "a check on DCS's code failed"),
                         ("off (safety: not installed, CreateComputeShader slot not found)", "a check on DCS's code failed"),
                         ("shadow recorder: shadow texture skip not installed; unavailable", "a part it needs is off"),
                         // Whole words only (audit 2026-12-12, 02 F7): "default" is not a fault, "exceptional" not an exception.
                         ("texture dedupe: the device kept its default sampler heap; off", null),
                         ("water skip: DefaultRenderTarget is the only target this frame; skipped", null),
                         ("frame heap: the default allocator stays (exceptional sizes above 262144 bytes); off for this session", null),
                         ("billboard spread: could not read the default vertex layout; off", "a check on DCS's code failed"),
                         ("shadow recorder: disabled for this session (2 worker faults in 1843 frames)", "it caught a problem while running and stopped"),
                         ("split filter: off for this session (worker faulted at Visualizer+0x1a2b3c)", "it caught a problem while running and stopped"),
                         ("cascade cache: C++ exception 0xE06D7363 in parseShadowMap; unavailable", "it caught a problem while running and stopped"),
                         ("off (safety: FAULT in its draw hook; DCS draws the trees as usual)", "it caught a problem while running and stopped"),
                         ("state filter: 3 mismatches against DCS's own state in 600 frames; off", "it caught a problem while running and stopped"),
                         // No reason the pilot can use: the generic text.
                         ("shadow batching: the D3D11 device is single-threaded; off for this session", null),
                         ("off (safety: kinds 0x1 identified, no variant usable)", null) })
                Require(EngineOptimizations.RefusalReason(line) == reason, line + " -> " + EngineOptimizations.RefusalReason(line));
            // A line without a reason: a relocation that missed a location in this DCS build says the build; one that found every
            // location (2.9.32, "0 not found") does not.
            string[] single = ["shadow batching: the D3D11 device is single-threaded; off for this session"];
            Require(EngineOptimizations.OffReason(single, single) == EngineOptimizations.SafetyChecksFailed, "no reason, no relocation line");
            Require(EngineOptimizations.OffReason(single, ["reloc: NGModel.dll is not the analysed build (0x6b127c95, analysed 0x6acb85e4): 16 locations, 10 unchanged, 5 relocated, 1 not found", .. single]) == "this DCS build isn't recognised", "a location not found");
            Require(EngineOptimizations.OffReason(single, ["reloc: NGModel.dll is not the analysed build (0x6ae72a12, analysed 0x6acb85e4): 16 locations, 10 unchanged, 6 relocated, 0 not found", .. single]) == EngineOptimizations.SafetyChecksFailed, "every location found");
            // The last line with a reason counts.
            Require(EngineOptimizations.OffReason(["shadow recorder: no memory for the jobs; unavailable", "shadow recorder: disabled for this session (worker fault (see the deferred rec line above))", "shadow batching: the D3D11 device is single-threaded; off for this session"], []) == "it caught a problem while running and stopped", "last reason");
            // On the Engine page: the 2.9.33 shadow recorder line of issue #67, and a status line's safety reason; the generic text stays the fallback.
            var options = Make("refusal-reason/sg/DCS/Config/options.lua", Lua);
            var loader = Make("refusal-reason/sg/DCS/Scripts/DcsQvCull/DcsQvCull.dll", "loader"); Make("refusal-reason/sg/DCS/Scripts/Hooks/DcsQvCull.lua", "-- hook");
            File.SetLastWriteTimeUtc(loader, DateTime.UtcNow.AddMinutes(-5));
            var log = Make("refusal-reason/sg/DCS/Scripts/DcsQvCull/DcsQvCull.log", "21:40:32.000 loader: starting payload active_1.dll (generation 1)\n"
                + "21:40:32.862 reloc: NGModel.dll is not the analysed build (0x6b127c95, analysed 0x6acb85e4): 16 locations, 10 unchanged, 5 relocated, 1 not found\n"
                + "21:43:07.109 shadow recorder: shadow batching's leaders still swap [item+0xd4] (slot-5 copy or ShadowMapRenderable code not as analysed); unavailable\n"
                + "21:43:08.000 asub grid status: off (safety: a fault in its hooks; DCS's own grid from now on)\n"
                + "21:43:09.000 shader fast status: off (safety: kinds 0x1 identified, no variant usable)\n");
            var status = EngineOptimizations.Read(options, null, false);
            Require(status.Warnings.Contains("Multi-threaded shadows turned itself off: this DCS build isn't recognised. The other optimizations still run.")
                && status.Warnings.Contains("Faster object culling turned itself off: it caught a problem while running and stopped. DCS draws that part as usual.")
                && status.Warnings.Contains("Faster terrain and shader paths (shaders) turned itself off: one of its safety checks failed. DCS draws that part as usual."), string.Join(" | ", status.Warnings));
            // Still the Engine page only: not a Checks line.
            Require(!status.VersionWarnings.Any(w => w.Contains("shadow recorder", StringComparison.Ordinal) || w.Contains("object culling", StringComparison.Ordinal)), string.Join(" | ", status.VersionWarnings));
            File.WriteAllText(log, "21:40:32.000 loader: starting payload active_1.dll (generation 1)\n21:43:07.109 shadow batching: the D3D11 device is single-threaded; off for this session\n");
            Require(EngineOptimizations.Read(options, null, false).Warnings.SequenceEqual(["Faster shadow drawing turned itself off: one of its safety checks failed. The other optimizations still run."]), "fallback");
        });
        Test("The Engine page shows each CPU optimization as DcsCpuOpt.log started it, and a DCS build it does not know in Checks", () =>
        {
            // The native init line (native/dcs-cpu-opt/src/lib.rs install_hook): values may hold spaces (a refusal's reason).
            var parts = EngineOptimizations.ParseCpuOptLog([
                "event=init version=0.1.0 sound=on mode=cull60 max_hz=60 cull_div=4 safe_margin_m=2000 log_interval_s=30 pacer=no_monitorx terrain=deferred route=skip(unverified_dcs_build) zlib=disabled",
                "event=stats mode=cull60 dt_s=30.0",
                "event=terrain_init err(guarded patch refused at 0x7ff812345678: thread suspension failed, thread_id=4242, status=0x00000005)"]);
            Require(parts.Count == 4 && parts.All(p => p.Name != "Faster asset decompression"), "disabled parts are left out: " + string.Join(" | ", parts));
            Require(parts.Single(p => p.Name == "Fewer sound updates") is { State: "on", Reason: null }, "sound on");
            Require(parts.Single(p => p.Name == "Low-power frame pacing") is { State: "off", Reason: "needs an AMD CPU" }, "pacer on an Intel CPU");
            Require(parts.Single(p => p.Name == "Faster ground vehicle routes") is { State: "off", UnknownBuild: true }, "route on another DCS build");
            Require(parts.Single(p => p.Name == "Alternative terrain lookup") is { State: "off", UnknownBuild: false } terrain && terrain.Reason!.Contains("another program", StringComparison.Ordinal), "the deferred terrain part, refused later");
            // A refusal reads the same whether the module appends ", thread_id=N, status=0x..." to every reason (older) or only to
            // the thread-related ones (newer): the suffix is dropped, the mapping kept.
            foreach (var (reason, shown) in new[] {
                         ("instruction pointer inside patch", "DCS was running that code at the time. It tries again at the next start."),
                         ("expected bytes changed", "another program has already changed that code"),
                         ("page protection change failed", "Windows did not allow the change"),
                         ("thread suspension failed", "another program kept it from switching on safely (an overlay or a process tool)") })
                foreach (var form in new[] { reason + ", thread_id=4242, status=0x00000005", reason })
                {
                    var refused = EngineOptimizations.ParseCpuOptLog(["event=init version=0.1.0 sound=disabled pacer=disabled terrain=deferred route=disabled zlib=disabled",
                        $"event=terrain_init err(guarded patch refused at 0x7ff812345678: {form})"]).Single();
                    Require(refused is { State: "off" } && refused.Reason == shown, form + " -> " + refused.Reason);
                }
            Require(EngineOptimizations.CpuOptReason("err(guarded patch refused at 0x1: expected bytes changed, thread_id=0, status=0x00000000)") == "err(guarded patch refused at 0x1: expected bytes changed)"
                && EngineOptimizations.CpuOptReason("guarded Visualizer.dll patch refused: thread walk failed, thread_id=7, status=0x0000001f") == "guarded Visualizer.dll patch refused: thread walk failed"
                && EngineOptimizations.CpuOptReason("err(guarded patch refused at 0x1: expected bytes changed)") == "err(guarded patch refused at 0x1: expected bytes changed)", "the suffix is stripped, a reason without it is left as it is");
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
            Require(status.CpuOpt.Count == 2 && status.VersionWarnings.Any(w => w.Contains("CPU optimizations", StringComparison.Ordinal)), string.Join(" | ", status.VersionWarnings));
            File.SetLastWriteTimeUtc(cpuLog, DateTime.UtcNow.AddMinutes(-10));
            Require(EngineOptimizations.Read(options, null, false).CpuOpt.Count == 0, "a log from before the install is not this one's");
        });
        Test("What each feature did in the last flight comes only from the logs of that flight, with the parts that turned off or do not know the DCS version", () =>
        {
            var options = Make("flight-features/sg/DCS/Config/options.lua", Lua);
            var loader = Make("flight-features/sg/DCS/Scripts/DcsQvCull/DcsQvCull.dll", "loader"); Make("flight-features/sg/DCS/Scripts/Hooks/DcsQvCull.lua", "-- hook");
            File.SetLastWriteTimeUtc(loader, DateTime.UtcNow.AddHours(-3));
            const string start = "21:07:00.000 loader: starting payload active_1.dll (generation 1)\n", yet = "21:07:05.000 empty items lever: not there yet: DCS's terrain is not loaded yet; looked for again every 5 s\n",
                classes = "21:09:00.000 empty items lever: not started: DCS's classes are not where this build knows them\n";
            var end = DateTimeOffset.Now.AddMinutes(-1); var flight = new FlightSummary(end.AddMinutes(-30), end, true, 1, null, null, null, null, null, null, Engine: new EngineFlight(17, 17, [], [], false, 0, 1800, false, 0, null, false));
            IReadOnlyDictionary<string, FeatureRan> Ran(string log, DateTimeOffset written, FlightSummary? of = null)
            {
                File.SetLastWriteTimeUtc(Make("flight-features/sg/DCS/Scripts/DcsQvCull/DcsQvCull.log", start + log), written.UtcDateTime);
                return FlightFeatures.Read(of ?? flight, engineStatus: EngineOptimizations.Read(options, null, false));
            }
            Require(Ran(yet, end) is { Count: 1 } fine && fine["engineOptimizations"] == new FeatureRan("ran"), "all on; a menu without a mission is no fault");
            Require(Ran(classes, end)["engineOptimizations"].State == "ran", "the classes line of a module that does not say 'not there yet' may be DCS's menu: nothing is said");
            Require(Ran(yet + classes, end)["engineOptimizations"] is { State: "stopped" } unknown && unknown.Detail!.StartsWith("Leave out empty terrain items is off: it does not support this DCS version.", StringComparison.Ordinal), "an unknown DCS build");
            const string scene = "21:08:00.000 scene: DCSScene at 00000251BBD1B8C0\n", ran = "21:08:30.000 empty items lever: on, move=2 m flight=1 ahead=8 s view=1 build=0000000\n";
            Require(Ran(scene + classes, end)["engineOptimizations"].State == "stopped", "switched on in a flying mission: no 'not there yet' line, and still an unknown DCS build");
            Require(Ran(classes + scene, end)["engineOptimizations"].State == "ran" && Ran(scene + ran + classes, end)["engineOptimizations"].State == "ran", "said before the mission, or by a part that ran before: nothing is said");
            Require(Ran(yet + classes, end.AddHours(-2))["engineOptimizations"].State == "ran", "a log of an earlier DCS start says nothing about this flight");
            Require(Ran("21:09:00.000 cockpit ipd: build mismatch\n", end) is var depth && depth["depthBoost"].State == "stopped" && depth["engineOptimizations"].State == "ran", "Depth boost's line belongs to Depth boost");
            Require(Ran("", end, flight with { Engine = new EngineFlight(16, 17, ["multi-threaded shadows"], [], false, 0, 1800, false, 0, null, false) })["engineOptimizations"] == new FeatureRan("stopped", "multi-threaded shadows"), "the summary line alone");
            Require(Ran("", end, flight with { Engine = null }).Count == 0, "no log of its own: nothing is said");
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
            Require(status.VersionWarnings.Any(w => w == "Cache distant shadows is off: it does not support this DCS version. The other optimizations still run."), "cascade cache: " + string.Join(" | ", status.Warnings));
            Require(status.VersionWarnings.Any(w => w == "Faster terrain and shader paths (terrain) is off: it does not support this DCS version. DCS draws that part as usual.")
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
                // Review 2026-11-28 (L8, L9): a part switched off, and the early shaders' two bits reported apart.
                ("chain fast status: disabled", null, false),
                ("shader fast status: disabled", null, false),
                ("early shaders status: disabled", null, false),
                ("early shaders status: partial (hot-air idle skip on; SSAO water skip off (unknown build: DCS's SSAO shader is not the proven one; it runs stock))", null, false),
                ("water skip status: off (unknown build: DCS's pass execute hook was not found; water draws as usual)", "Skip hidden water is off", true),
                // vb_spread.h StatusText: Faster distant trees.
                ("billboard spread status: on", null, false),
                ("billboard spread status: disabled", null, false),
                ("billboard spread status: partial (a copy differed from DCS's buffer and is not used; those trees draw as usual)", null, false),
                ("billboard spread status: off (safety: a fault in its draw hook; DCS draws the trees as usual)", "Faster distant trees turned itself off", false),
                // bb_pack.h StatusText: Packed distant trees.
                ("billboard pack status: on", null, false),
                ("billboard pack status: disabled", null, false),
                ("billboard pack status: starting (reading DCS's shader cache)", null, false),
                ("billboard pack status: waiting (no tree shaders in DCS's shader cache yet: read again at the next mission; trees draw as usual)", null, false),
                ("billboard pack status: partial (a packed copy differed from DCS's buffer and is not used; those trees draw as usual)", null, false),
                ("billboard pack status: off (safety: an argument check differed from DCS's draw; DCS draws the trees as usual)", "Packed distant trees turned itself off", false),
                ("billboard pack status: off (unknown build: a tree pixel shader in DCS's shader cache reads the primitive id; DCS draws the trees as usual)", "Packed distant trees is off: it does not support this DCS version", true),
                // asub_grid.h StatusText: Faster object culling.
                ("asub grid status: on", null, false),
                ("asub grid status: disabled", null, false),
                ("asub grid status: off (safety: a fault in its hooks; DCS's own grid from now on)", "Faster object culling turned itself off", false),
                ("asub grid status: off (safety: an exactness check differed from DCS's own grid; DCS's own grid from now on)", "Faster object culling turned itself off", false),
                // tree_cull.h LeverStatus and Latch, diag.inc TreeTick: Cull hidden distant trees.
                ("tree cull status: culling", null, false),
                ("tree cull status: waiting: the GPU does not limit", null, false),
                ("tree cull status: NOT CULLING YET: no pair of pixel shader and input layout is proven", null, false),
                ("tree cull status: NOT CULLING: the packing has not settled which shader DCS draws some trees with, DCS draws those itself", null, false),
                ("tree cull status: NOT CULLING: the packing draws with a vertex shader that the cull does not know", null, false),
                ("tree cull: lever off", null, false),
                ("tree cull: OFF for this session, the packed trees go on: a culled batch drew another image than the packed one", "Cull hidden distant trees turned itself off", false),
                ("tree cull status: OFF for this session: a culled batch drew another image than the packed one", "Cull hidden distant trees turned itself off", false),
                ("tree cull status: NOT CULLING: DCS draws the trees in a state that the cull does not expect", "Cull hidden distant trees leaves nothing out", false),
                ("tree cull: a fault: off for this session", "Cull hidden distant trees turned itself off", false),
                ("tree cull: not started: no shader compiler", "Cull hidden distant trees did not start", false),
                // empty_item_lever.h Tick and Off: Leave out empty terrain items. At DCS's menu the terrain is not loaded: normal.
                ("empty items lever: on, move=2 m flight=1 ahead=8 s view=1 build=0000000", null, false),
                ("empty items lever: off", null, false),
                ("empty items lever: off: DCS unloaded the terrain (the mission was left); in again with the next one", null, false),
                // empty_item_lever.h TurnRest: it rests from 10 m/s and in lasting turns, as meant.
                ("empty items lever: off: at rest in fast flight", null, false),
                ("empty items lever: off: at rest in a turn", null, false),
                ("empty items lever: not started: edterrainGraphics41.dll not loaded", null, false),
                ("empty items lever: off: ended for this session (the line KILLED says why)", "Leave out empty terrain items turned itself off", false),
                ("empty items lever: not started: it was ended in this session", "Leave out empty terrain items turned itself off", false),
                ("empty items lever: not started: a material is another class", "Leave out empty terrain items did not start", false),
                // The module says "not there yet" while no mission is loaded; then the classes line means a DCS build it does not
                // know. An earlier module wrote that line at DCS's menu too: without a mission in the log it says nothing (below).
                ("empty items lever: not there yet: DCS's terrain is not loaded yet; looked for again every 5 s", null, false),
                ("empty items lever: not started: DCS's classes are not where this build knows them", "Leave out empty terrain items is off: it does not support this DCS version", true),
                ("empty items lever: not there yet: DCS's terrain is not loaded yet; looked for again every 5 s\n17:05:01.000 empty items lever: not started: DCS's classes are not where this build knows them", "Leave out empty terrain items is off: it does not support this DCS version", true),
                // The last line counts.
                ("empty items lever: not started: a material is another class\n17:05:01.000 empty items lever: on, move=2 m flight=1 ahead=8 s view=1 build=0000000", null, false)];
            foreach (var (line, warning, version) in lines)
            {
                File.WriteAllText(log, fixture + "17:05:00.000 " + line + "\n");
                var s = EngineOptimizations.Read(options, null, false);
                if (warning is null) Require(s.Warnings.Count == 0, line + ": " + string.Join(" | ", s.Warnings));
                else Require(s.Warnings.Count == 1 && s.Warnings[0].StartsWith(warning, StringComparison.Ordinal) && s.VersionWarnings.Count == (version ? 1 : 0),
                    line + ": " + string.Join(" | ", s.Warnings) + " / version " + string.Join(" | ", s.VersionWarnings));
            }
            // The same line in a log without a mission (its scene line taken out).
            File.WriteAllText(log, string.Join('\n', fixture.Split('\n').Where(l => !l.Contains("scene: DCSScene at", StringComparison.Ordinal))) + "17:05:00.000 empty items lever: not started: DCS's classes are not where this build knows them\n");
            Require(fixture.Contains("scene: DCSScene at", StringComparison.Ordinal) && EngineOptimizations.Read(options, null, false).Warnings.Count == 0, "an unknown DCS build said at the menu: " + string.Join(" | ", EngineOptimizations.Read(options, null, false).Warnings));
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
            Require(deferred.Single(p => p.Name == "Alternative terrain lookup").State == "on" && deferred.Single(p => p.Name == "Faster ground vehicle routes").State == "waiting"
                && deferred.Single(p => p.Name == "Faster asset decompression") is { State: "off", UnknownBuild: true } && deferred.Single(p => p.Name == "Low-power frame pacing").Reason == "needs an AMD CPU",
                string.Join(" | ", deferred.Select(p => p.Name + "=" + p.State + " " + p.Reason)));
            var status2 = EngineOptimizations.Read(options, null, false);
            Require(status2.VersionWarnings.Count == 1 && status2.VersionWarnings[0].Contains("CPU optimizations", StringComparison.Ordinal), "an unverified part is the one version warning");
        });
        Test("Engine page: a part that went off early in a long flight is still named hours later, and one that came back is not", () =>
        {
            var dir = Path.Combine(root, "long-flight"); var module = Path.Combine(dir, "Scripts", "DcsQvCull");
            var options = Make("long-flight/Config/options.lua", "options = {}"); Make("long-flight/Scripts/Hooks/DcsQvCull.lua", "-- hook"); Make("long-flight/Scripts/DcsQvCull/DcsQvCull.dll", "MZ");
            var log = Path.Combine(module, "DcsQvCull.log");
            void Append(string text) => File.AppendAllText(log, text);
            // About 1.5 MB of what the module writes all the time: longer than the head and the tail kept.
            string Statistics() => string.Concat(Enumerable.Range(0, 5000).Select(i => $"10:10:{i % 60:00}.000 shadow recorder 30 s: {i} frames, faults contained 0, latched 0; off frames 0; skipped: big 0, late 0, {new string('x', 200)}\n"));
            File.WriteAllText(log, "10:00:00.000 loader: starting payload active.dll (generation 1)\n10:00:01.000 chain fast status: on\n" + Statistics());
            Append("10:20:00.000 water skip status: off (safety: a fault)\n10:20:01.000 early shaders status: off (safety: a fault)\n10:20:02.000 cascade cache: latched after a mismatch\n");
            File.SetLastWriteTimeUtc(Path.Combine(module, "DcsQvCull.dll"), DateTime.UtcNow.AddHours(-5));
            string Warnings() => string.Join(" | ", EngineOptimizations.Read(options, null, true).Warnings);
            var early = Warnings();
            Require(early.Contains("Skip hidden water turned itself off") && early.Contains("Skip unused effects turned itself off") && early.Contains("Cache distant shadows turned itself off"), early);
            Append(Statistics() + "12:00:00.000 early shaders status: on\n"); Require(Warnings() is var later && later.Contains("Skip hidden water") && !later.Contains("Skip unused effects"), later);
            for (var i = 0; i < 3; i++) { Append(Statistics()); Warnings(); }
            Require(Warnings() is var hours && hours.Contains("Skip hidden water turned itself off") && hours.Contains("Cache distant shadows turned itself off") && !hours.Contains("Skip unused effects"), hours);
            Require(EngineOptimizations.CachedLineCount(log) < 7000, "the statistics between are not kept: " + EngineOptimizations.CachedLineCount(log));
            // A log that says it again and again stays bounded.
            for (var i = 0; i < 3; i++) { Append(string.Concat(Enumerable.Range(0, 20000).Select(n => $"13:00:00.000 water skip status: partial ({n})\n"))); Warnings(); }
            Append(Statistics()); Require(!Warnings().Contains("Skip hidden water") && EngineOptimizations.CachedLineCount(log) < 9000, "bounded: " + EngineOptimizations.CachedLineCount(log));
        });
        Test("Engine page log reading: a long log read as it grows gives the head and tail a whole read gives, from a bounded cache", () =>
        {
            var path = Path.Combine(root, "long-log", "DcsQvCull.log"); Directory.CreateDirectory(Path.GetDirectoryName(path)!);
            void Same(string step) { var a = EngineOptimizations.ReadShared(path)!; var b = EngineOptimizations.ReadSharedWhole(path)!; Require(a.SequenceEqual(b), step + ": " + a.Count + " vs " + b.Count + " lines"); }
            void Append(byte[] bytes) { using var s = new FileStream(path, FileMode.Append, FileAccess.Write, FileShare.ReadWrite); s.Write(bytes); }
            void AppendText(string text) => Append(Encoding.UTF8.GetBytes(text));
            var random = new Random(20261214);
            // Statistics lines with two-, three- and four-byte characters, CRLF and LF, some long lines.
            string Line(int i) => $"10:{i / 3600 % 60:00}:{i % 60:00}.{i % 1000:000} stats: n={i} " + (i % 7 == 0 ? "è ü € 𝄞 " : "") + new string('x', random.Next(0, i % 97 == 0 ? 3000 : 120)) + (i % 5 == 0 ? "\r\n" : "\n");
            File.WriteAllText(path, "09:59:59.000 DcsQvCull loader started\r\n");
            var n = 0;
            // Up to the head-and-tail limit and well past it, in reads of every size (the window's start lands in lines, on
            // line breaks and inside characters).
            while (new FileInfo(path).Length < 4 * 1024 * 1024)
            {
                var lines = random.Next(1, 4000);
                AppendText(string.Concat(Enumerable.Range(n, lines).Select(Line))); n += lines;
                Same($"grown to {new FileInfo(path).Length} bytes");
            }
            // A character split across two reads, and a partial last line, past the limit.
            var clef = Encoding.UTF8.GetBytes("𝄞");
            Append(clef[..2]); EngineOptimizations.ReadShared(path); Append([.. clef[2..], .. "\n"u8]);
            Same("a character split across two reads");
            AppendText("10:59:59.000 stats: partial"); Same("partial last line");
            // Every way the window's start can fall: tail start on each of the last bytes of a line with multi-byte characters.
            for (var i = 0; i < 12; i++) { AppendText(i % 3 == 0 ? "é" : i % 3 == 1 ? "\n" : "€\r\n"); Same($"step {i}"); }
            // Bounded: the cache keeps the head's lines and the tail's, not the whole file.
            Require(EngineOptimizations.CachedLineCount(path) is var cached && cached < (256 + 1024) * 1024 / 60, $"{cached} lines cached");
            // Written again (DCS started again): shorter, then another file with the same length, start and end (only its
            // identity tells them apart).
            var text = File.ReadAllText(path);
            File.WriteAllText(path, text[..(text.Length / 2)]); Same("rewritten, shorter");
            EngineOptimizations.ReadShared(path);
            var same = text[..(text.Length / 2)].ToCharArray(); same[Array.IndexOf(same, 'x', same.Length / 2)] = 'y';
            File.Delete(path); File.WriteAllText(path, new string(same));
            Same("another file, same length, start and end");
            // One line longer than the whole tail.
            AppendText(new string('z', 1_500_000) + "\n" + "after\n"); Same("a line longer than the tail");
        });
    }
}
