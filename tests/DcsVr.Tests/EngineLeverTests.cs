using DcsVr.Core;

namespace DcsVr.Tests;

/// <summary>The engine module's options since 0.7: defaults, profiles they apply to, and the exact lines written.</summary>
static class EngineLeverTests
{
    public static void Register()
    {
        Test("GO levers shipped: Prefilter size cache with Faster distant trees, Cheeky transport worker with DLSS 5 (new profiles and presets 1, off 0)", () =>
        {
            // [D3D] BillboardPrefilterCache (run 20261209-1644 PASS, run 20261210-1328 cum_ramp GO) rides on Faster distant trees:
            // it acts only inside the spread's draw hook. Cheeky DcsTransportWorker (run 20261209-1528 a1live GO, cum_ramp GO) is
            // written 1 only with DLSS 5 in Quad Views, the route it was measured on. The DLL defaults stay 0.
            static string Key(string ini, string section, string key)
            {
                var current = "";
                foreach (var raw in ini.ReplaceLineEndings("\n").Split('\n'))
                {
                    var line = raw.Trim();
                    if (line.StartsWith('[') && line.EndsWith(']')) { current = line[1..^1]; continue; }
                    if (current == section && line.StartsWith(key + "=", StringComparison.Ordinal)) return line[(key.Length + 1)..];
                }
                return "missing";
            }
            string Prefilter(VrProfile p) => Key(ConfigurationWriters.DcsQvCull(p), "D3D", "BillboardPrefilterCache");
            string Worker(VrProfile p) => Key(ConfigurationWriters.Cheeky(p), "CheekyFoveatedDLSS", "DcsTransportWorker");
            var fresh = new VrProfile();
            Require(fresh.EngineBillboardSpread && fresh.NeuralTransportWorker, "both on by default");
            Require(Prefilter(fresh with { EngineOptimizations = true }) == "1", "new profile with Engine Optimizations: BillboardPrefilterCache=1");
            Require(Prefilter(fresh with { EngineOptimizations = true, EngineBillboardSpread = false }) == "0", "Faster distant trees off: 0");
            Require(Prefilter(fresh) == "0" && Prefilter(fresh with { DepthBoost = true }) == "0", "Engine Optimizations off (Perception only or nothing): 0");
            var quad = ProfileValidation.ResolveFeatures(fresh with { NeuralRendering = true, QuadViews = QuadProvider.QuadViewsFoveated });
            Require(Worker(quad) == "1", "new profile with DLSS 5 and Quad Views: DcsTransportWorker=1");
            Require(Worker(quad with { NeuralTransportWorker = false }) == "0", "worker off: 0");
            Require(Worker(fresh with { QuadViews = QuadProvider.None, FoveatedDlss = true }) == "0", "Foveated Super Resolution without DLSS 5: 0");
            Require(Worker(fresh with { QuadViews = QuadProvider.None, NeuralRendering = true }) == "0", "DLSS 5 without Quad Views: 0");
            foreach (var preset in ProfilePresets.All)
            {
                Require(Prefilter(preset with { EngineOptimizations = true }) == "1", preset.Id + ": BillboardPrefilterCache=1 with Engine Optimizations");
                if (preset.UsesCheeky) Require(Worker(preset) == (preset.NeuralRendering && preset.UsesQuadFocus ? "1" : "0"), preset.Id + ": DcsTransportWorker follows DLSS 5 in Quad Views");
            }
            // The presets without Quad Views never had it: their Cheeky was the release's, which has no worker.
            Require(ProfilePresets.All.Any(p => p.UsesQuadFocus && Worker(p) == "1") && ProfilePresets.All.Any(p => p.NeuralRendering && !p.UsesQuadFocus && Worker(p) == "0"), "both kinds of DLSS 5 presets are covered");
            // The profile keeps the switch only when it is off (0.7.4 rejects unknown keys), and reads it back.
            var saved = JsonData.Serialize(fresh); var workerOff = fresh with { NeuralTransportWorker = false };
            Require(!saved.Contains("neuralTransportWorker", StringComparison.Ordinal) && JsonData.Serialize(workerOff).Contains("\"neuralTransportWorker\": false", StringComparison.Ordinal)
                && JsonData.Deserialize<VrProfile>(JsonData.Serialize(workerOff)) == workerOff, "neuralTransportWorker written only when off, and round-trips");
            // Live: the prefilter cache follows Faster distant trees in flight (the module's worker swaps its table within a second).
            Require(LiveSettings.IsLiveKey(LiveSettings.EngineFile, "D3D.BillboardPrefilterCache", "0", "1") && LiveSettings.IsLiveKey(LiveSettings.EngineFile, "D3D.BillboardPrefilterCache", "1", "0"),
                "BillboardPrefilterCache is live both ways");
            // Packed distant trees (GO 2026-12-14) writes BillboardPinAtCreation=1 and TreesByLimit=3 with the packing; without it
            // (Engine Optimizations, the packing or Faster distant trees off) both are 0.
            static string PinAndLimit(VrProfile p) { var ini = ConfigurationWriters.DcsQvCull(p); return Key(ini, "D3D", "BillboardPinAtCreation") + "," + Key(ini, "D3D", "TreesByLimit"); }
            foreach (var p in ProfilePresets.All.Select(x => x with { EngineOptimizations = true, EngineBillboardSpread = true, EngineBillboardPack = true }))
            {
                Require(PinAndLimit(p) == "1,3", p.Id + ", packing on: BillboardPinAtCreation,TreesByLimit=" + PinAndLimit(p));
                foreach (var (name, off) in new[] { ("packing off", p with { EngineBillboardPack = false }), ("Faster distant trees off", p with { EngineBillboardSpread = false }), ("Engine Optimizations off", p with { EngineOptimizations = false }) })
                    Require(PinAndLimit(off) == "0,0", $"{p.Id}, {name}: BillboardPinAtCreation,TreesByLimit={PinAndLimit(off)}");
            }
            foreach (var p in ProfilePresets.All.Select(x => x with { EngineOptimizations = true })) Require(PinAndLimit(p) == "1,3", p.Id + " as shipped, with Engine Optimizations: " + PinAndLimit(p));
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
                typeof(VrProfile).GetProperty(nameof(VrProfile.EngineComputeCull))!.SetValue(o, on);
                return (VrProfile)o;
            }
            // [Model] ShadowRecorderHelpers follows this PC's processor count: the fixture holds the value for more than 8. Written as on a PC
            // without driver command lists (AMD), so [Model] RecordersEmulatedLists is in the all-on fixture, and with a pixel
            // density of its own in DCS.
            static string Fixture(VrProfile p) => System.Text.RegularExpressions.Regex.Replace(ConfigurationWriters.DcsQvCull(p, emulatedListsMatter: true, dcsPixelDensity: 0.9).ReplaceLineEndings("\n"), @"(?m)^ShadowRecorderHelpers=\d+$", "ShadowRecorderHelpers=3");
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
            // Skip unused effects is on by default since the small exact levers round (2026-12-03), Skip hidden water off.
            Require(new VrProfile().EngineIdleEffectSkip && !new VrProfile().EngineWaterSkip, "Skip unused effects on, Skip hidden water off by default");
            Require(ConfigurationWriters.DcsQvCull(new VrProfile { EngineOptimizations = true }).ReplaceLineEndings("\n") is var fresh && fresh.Contains("\nEarlyShaders=3\n") && !fresh.Contains("SkipHiddenWater"), "A new profile writes only Skip unused effects");
            var engine = new VrProfile { EngineOptimizations = true, FrameGen = FrameGeneration.Off, QuadViews = QuadProvider.QuadViewsFoveated, EngineIdleEffectSkip = false, EngineWaterSkip = false };
            var off = ConfigurationWriters.DcsQvCull(engine).ReplaceLineEndings("\n");
            Require(!off.Contains("ThreeViews") && !off.Contains("SkipHiddenWater") && !off.Contains("[Water]") && !off.Contains("EarlyShaders"), "Off: the file is as before");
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
        Test("Cull hidden distant trees (Q66): on by default since 0.8, saved only when off, TreeCull=2 only on Packed distant trees with its TreesByLimit=3, live", () =>
        {
            Require(new VrProfile().EngineTreeCull && new VrProfile { EngineOptimizations = true }.UsesTreeCull && ProfilePresets.All.All(p => p.EngineTreeCull), "On by default, also in the built-in presets");
            var engine = new VrProfile { EngineOptimizations = true };
            Require(!ConfigurationWriters.DcsQvCull(engine with { EngineTreeCull = false }).Contains("TreeCull"), "Off writes nothing (the module's default is off)");
            var on = ConfigurationWriters.DcsQvCull(engine).ReplaceLineEndings("\n");
            var d3d = on[on.IndexOf("[D3D]\n", StringComparison.Ordinal)..on.IndexOf("[ChainFast]", StringComparison.Ordinal)];
            Require(d3d.Contains("\nTreeCull=2\n") && d3d.Contains("\nTreesByLimit=3\n") && d3d.Contains("\nBillboardPack=272\n") && on.Split('\n').Count(l => l.StartsWith("TreeCull=", StringComparison.Ordinal)) == 1,
                "On: mode 2 (behind the GPU gate) in [D3D], next to Packed distant trees' TreesByLimit=3, once");
            foreach (var (label, p) in new[] { ("Packed distant trees off", engine with { EngineBillboardPack = false }), ("Faster distant trees off", engine with { EngineBillboardSpread = false }),
                         ("Engine Optimizations off", engine with { EngineOptimizations = false }) })
                Require(!p.UsesTreeCull && !ConfigurationWriters.DcsQvCull(p).Contains("TreeCull"), label + ": not written (no packed trees, nothing to cull)");
            var saved = System.Text.Json.Nodes.JsonNode.Parse(JsonData.Serialize(new VrProfile()))!.AsObject();
            Require(!saved.ContainsKey("engineTreeCull") && !saved.ContainsKey("usesTreeCull"), "Saved only when changed; the derived value never (earlier versions refuse unknown keys)");
            Require(JsonData.Deserialize<VrProfile>(JsonData.Serialize(engine)) is { EngineTreeCull: true } && !JsonData.Serialize(engine).Contains("engineTreeCull", StringComparison.Ordinal), "On is the default: not saved");
            var off = JsonData.Serialize(engine with { EngineTreeCull = false });
            Require(off.Contains("\"engineTreeCull\": false", StringComparison.Ordinal) && JsonData.Deserialize<VrProfile>(off) is { EngineTreeCull: false, UsesTreeCull: false }, "Off is saved and stays off");
            Require(LiveSettings.Find("engineTreeCull") is not null && LiveSettings.IsLiveKey(LiveSettings.EngineFile, "D3D.TreeCull", null, "2") && LiveSettings.IsLiveKey(LiveSettings.EngineFile, "D3D.TreeCull", "2", null),
                "Live like the other tree levers");
        });
        Test("Leave out empty terrain items: on by default since 0.8, saved only when off, its three keys only with its two partners, live", () =>
        {
            Require(new VrProfile().EngineEmptyItemSkip && new VrProfile { EngineOptimizations = true }.UsesEmptyItemSkip, "On by default");
            var engine = new VrProfile { EngineOptimizations = true };
            Require(!ConfigurationWriters.DcsQvCull(engine with { EngineEmptyItemSkip = false }).Contains("EmptyItemSkip"), "Off writes nothing (the module's default is off)");
            var on = ConfigurationWriters.DcsQvCull(engine).ReplaceLineEndings("\n");
            var d3d = on[on.IndexOf("[D3D]\n", StringComparison.Ordinal)..on.IndexOf("[ChainFast]", StringComparison.Ordinal)];
            Require(d3d.Contains($"\nEmptyItemSkip=1\nEmptyItemSkipView=1\nEmptyItemSkipFlight={ConfigurationWriters.EmptyItemSkipFlight}\n") && on.Split('\n').Count(l => l.StartsWith("EmptyItemSkip", StringComparison.Ordinal)) == 3 && on.Contains("\nStreamDedupe=1\n") && !d3d.Contains("ShaderFast=0"),
                "On: in [D3D], once, with StreamDedupe=1 and the fast paths on");
            foreach (var (label, p) in new[] { ("Skip duplicate texture requests off", engine with { EngineTextureDedupe = false }), ("Faster terrain and shader paths off", engine with { EngineFastShaderPaths = false }),
                         ("Engine Optimizations off", engine with { EngineOptimizations = false }) })
                Require(!p.UsesEmptyItemSkip && !ConfigurationWriters.DcsQvCull(p).Contains("EmptyItemSkip"), label + ": not written (the module would refuse it)");
            var saved = System.Text.Json.Nodes.JsonNode.Parse(JsonData.Serialize(new VrProfile()))!.AsObject();
            Require(!saved.ContainsKey("engineEmptyItemSkip") && !saved.ContainsKey("usesEmptyItemSkip"), "Saved only when changed; the derived value never (earlier versions refuse unknown keys)");
            Require(JsonData.Deserialize<VrProfile>(JsonData.Serialize(engine with { EngineEmptyItemSkip = false })) is { EngineEmptyItemSkip: false }, "Off is saved and read back");
            Require(LiveSettings.Find("engineEmptyItemSkip") is not null && new[] { "D3D.EmptyItemSkip", "D3D.EmptyItemSkipView", "D3D.EmptyItemSkipFlight" }.All(k =>
                LiveSettings.IsLiveKey(LiveSettings.EngineFile, k, null, "1") && LiveSettings.IsLiveKey(LiveSettings.EngineFile, k, "1", null)), "Live: the module's worker starts it or takes it out within a second");
        });
        Test("The levers of 0.8 per kind of profile: optimizations only, 2D, Quad Views, frame generation on NVIDIA and FidelityFX, Engine Optimizations off", () =>
        {
            string[] Of(string ini, params string[] keys) => [.. ini.ReplaceLineEndings("\n").Split('\n').Where(l => keys.Any(k => l.StartsWith(k + "=", StringComparison.Ordinal)))];
            string[] Engine(VrProfile p) => Of(ConfigurationWriters.DcsQvCull(p.ForLaunch()), "EmptyItemSkip", "PayloadLean", "CubeOverlap", "SkipHiddenWater", "ComputeCull");
            string[] everywhere = ["EmptyItemSkip=1", "PayloadLean=3", "CubeOverlap=1"];
            var on = new VrProfile { EngineOptimizations = true, QuadViews = QuadProvider.None };
            var quad = on with { QuadViews = QuadProvider.QuadViewsFoveated, EngineComputeCull = true };
            foreach (var (name, p, want) in new (string, VrProfile, string[])[]
            {
                ("optimizations only, VR", on, everywhere), ("2D", quad with { Desktop = true }, everywhere), ("Quad Views", quad, [everywhere[0], "ComputeCull=2", .. everywhere[1..]]),
                ("Engine Optimizations off", quad with { EngineOptimizations = false }, []), ("stock", new VrProfile { EngineOptimizations = false }, []),
            })
                Require(Engine(p).SequenceEqual(want), name + ": " + string.Join(" ", Engine(p)));
            foreach (var key in new[] { "D3D.PayloadLean", "D3D.CubeOverlap" })
                Require(LiveSettings.IsLiveKey(LiveSettings.EngineFile, key, null, "1") && LiveSettings.IsLiveKey(LiveSettings.EngineFile, key, "1", null), key + " is live");

            // OFXR's: with frame generation only, by backend; one texture per slot and a flow fence per eye with Foveated frame generation; the option only when on.
            string[] Fg(VrProfile p) => Of(ConfigurationWriters.Ofxr(p.ForLaunch()), "release_offset_unfit", "cold_busy_wait_us", "prime_busy_wait_us", "flow_input_fill", "flow_input_srgb", "private_ring_textures", "flow_fence_per_eye", "composed_ring_textures", "triple_depth_keep");
            var fg = on with { FrameGen = FrameGeneration.Nvidia, FrameGenLowMemory = false };
            var foveated = fg with { QuadViews = QuadProvider.QuadViewsFoveated, FrameGenFoveated = true };
            Require(foveated.UsesFoveatedFrameGen, "the foveated fixture");
            foreach (var (name, p, want) in new (string, VrProfile, string[])[]
            {
                ("no frame generation", on with { FrameGenTripleDepthKeep = true }, []), ("2D", foveated with { Desktop = true }, []),
                ("NVIDIA", fg, ["release_offset_unfit=1", "cold_busy_wait_us=10000", "prime_busy_wait_us=10000", "flow_input_fill=1"]),
                ("FidelityFX", foveated with { FrameGen = FrameGeneration.FidelityFx }, ["release_offset_unfit=1", "cold_busy_wait_us=10000", "prime_busy_wait_us=10000", "flow_input_srgb=1"]),
                ("foveated", foveated, ["private_ring_textures=1", "flow_fence_per_eye=1", "release_offset_unfit=1", "cold_busy_wait_us=10000", "prime_busy_wait_us=10000", "flow_input_fill=1"]),
                ("low-memory", fg with { FrameGenLowMemory = true }, ["composed_ring_textures=1", "release_offset_unfit=1", "cold_busy_wait_us=10000", "prime_busy_wait_us=10000", "flow_input_fill=1"]),
                ("low-memory with FidelityFX", fg with { FrameGenLowMemory = true, FrameGen = FrameGeneration.FidelityFx }, ["composed_ring_textures=1", "release_offset_unfit=1", "cold_busy_wait_us=10000", "prime_busy_wait_us=10000", "flow_input_srgb=1"]),
                ("low-memory does nothing with foveated", foveated with { FrameGenLowMemory = true }, Fg(foveated)), ("nor without frame generation", on with { FrameGenLowMemory = true }, []), ("nor on a monitor", fg with { FrameGenLowMemory = true, Desktop = true }, []),
                ("the 3X option", fg with { FrameGenTripleDepthKeep = true }, ["release_offset_unfit=1", "cold_busy_wait_us=10000", "prime_busy_wait_us=10000", "flow_input_fill=1", "triple_depth_keep=1"]),
            })
                Require(Fg(p).SequenceEqual(want), name + ": " + string.Join(" ", Fg(p)));
            // Changing 2X / 3X live changes no key of these, so it never waits for them.
            Require(Fg(fg with { FrameGenTripleDepthKeep = true, FrameGenFactor = 2 }).SequenceEqual(Fg(fg with { FrameGenTripleDepthKeep = true, FrameGenFactor = 3 })), "2X and 3X: the same keys");
        });
        Test("Leave out tiny terrain triangles: automatic by the card's memory and what the profile puts there, a choice wins and is saved, on only from DCS's start", () =>
        {
            var adapters = GpuInfo.Adapters;
            try
            {
                var quad = new VrProfile { EngineOptimizations = true, QuadViews = QuadProvider.QuadViewsFoveated };
                bool Written(VrProfile p) => ConfigurationWriters.DcsQvCull(p.ForLaunch()).Contains("ComputeCull=2", StringComparison.Ordinal);
                foreach (var (gb, plain, heavy) in new (double?, bool, bool)[] { (null, false, false), (8, false, false), (12, false, false), (15.99, true, false), (16, true, false), (20, true, true), (24, true, true), (32, true, true) })
                {
                    GpuInfo.Adapters = () => [new("Card", "AMD", null, gb is { } g ? (long)(g * 1024 * 1024 * 1024) : null)];
                    Require(Written(quad) == plain && Written(quad with { FrameGen = FrameGeneration.Nvidia }) == heavy && Written(quad with { NeuralRendering = true }) == heavy, $"automatic with {gb?.ToString() ?? "unknown"} GB");
                    Require(Written(quad with { EngineComputeCull = true, FrameGen = FrameGeneration.Nvidia }) && !Written(quad with { EngineComputeCull = false }), $"the choice wins with {gb} GB");
                }
                Require(!Written(quad with { QuadViews = QuadProvider.None }) && !Written(quad with { Desktop = true }) && !Written(quad with { EngineOptimizations = false }), "never without Quad Views, in 2D or without the engine");
            }
            finally { GpuInfo.Adapters = adapters; }
            var saved = JsonData.Serialize(new VrProfile());
            Require(!saved.Contains("omputeCull", StringComparison.Ordinal) && JsonData.Deserialize<VrProfile>(saved).EngineComputeCull is null, "automatic is not saved");
            foreach (var choice in new[] { true, false })
                Require(JsonData.Deserialize<VrProfile>(JsonData.Serialize(new VrProfile { EngineComputeCull = choice })).EngineComputeCull == choice, "the choice is saved");
            bool Live(string? value, string? atStart) => LiveSettings.IsLiveKey(LiveSettings.EngineFile, "D3D.ComputeCull", value, atStart);
            Require(Live(null, "2") && Live("2", "2") && !Live("2", null), "off is live, and back on; on for the first time waits for DCS's start");
        });
        Test("Small exact levers 2: PassInfoCache and Census=0 always, CheckBoundCache with a tone-map user; live; the census back with Diagnostics", () =>
        {
            // SMALL_EXACT2.md: exact render-thread savings, on by default through the app's ini (module defaults: 0, 0, Census 0 since 2026-12-08).
            string Ini(VrProfile p) => ConfigurationWriters.DcsQvCull(p).ReplaceLineEndings("\n");
            string Section(string ini, string name)
            {
                var a = ini.IndexOf("\n[" + name + "]\n", StringComparison.Ordinal);
                Require(a >= 0, "no [" + name + "]");
                var b = ini.IndexOf("\n[", a + 2, StringComparison.Ordinal);
                return (b < 0 ? ini[a..] : ini[a..b]) + "\n";
            }
            var qv = new VrProfile { QuadViews = QuadProvider.PimaxNative, Gaze = GazeMode.EyeTracked };
            foreach (var p in new[] { new VrProfile { EngineOptimizations = true }, qv with { EngineOptimizations = true }, qv with { DepthBoost = true },
                qv with { EngineOptimizations = true, EngineDevMode = true, EngineDevPayloadPath = @"D:\dev\payload.dll" } })
            {
                var ini = Ini(p);
                Require(Section(ini, "D3D").Contains("\nPassInfoCache=1\n"), "PassInfoCache=1 in [D3D]");
                Require(Section(ini, "Log").Contains("\nCensus=0\n"), "Census=0 in [Log]");
                Require(ini.Split('\n').Count(l => l == "[Log]") == 1 && ini.Split('\n').Count(l => l == "[D3D]") == 1, "one [Log] and one [D3D]");
                Require(!Section(ini, "Color").Contains("CheckBoundCache"), "no tone-map user: no CheckBoundCache");
            }
            var diag = Ini(new VrProfile { EngineOptimizations = true, EngineDiagnosticHooks = true, DiagnosticReloadFrameTimes = true });
            Require(Section(diag, "Log").Contains("\nCensus=1\nReloadFrameTimes=1\n"), "Diagnostics keeps the collect census lines; ReloadFrameTimes in the same [Log]");
            Require(Section(Ini(qv with { ColorMode = ColorMode.Enhanced }), "Color").Contains("\nCheckBoundCache=1\n"), "a colour mode: CheckBoundCache=1");
            Require(Section(Ini(qv with { DepthBoost = true, FrameGen = FrameGeneration.Nvidia, FrameGenHudSymbology = true }), "Color").Contains("\nCheckBoundCache=1\n"),
                "Sharp HUD (its tone-map stage): CheckBoundCache=1");
            Require(LiveSettings.IsLiveKey(LiveSettings.EngineFile, "D3D.PassInfoCache", "0", "1") && LiveSettings.IsLiveKey(LiveSettings.EngineFile, "Color.CheckBoundCache", "0", "1")
                && LiveSettings.IsLiveKey(LiveSettings.EngineFile, "Log.Census", "1", "0"), "live (the worker applies them within a second)");
        });
    }
}
