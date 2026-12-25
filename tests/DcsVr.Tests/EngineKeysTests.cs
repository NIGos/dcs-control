using DcsVr.Core;

namespace DcsVr.Tests;

/// <summary>Every option on the Engine page against the exact ini keys it writes, on and off (and each value of a choice):
/// DcsQvCull.ini for the engine module's parts, DcsCpuOpt.ini for the CPU optimizations. The expected values are literals,
/// not read from the writer, so a renamed key, a moved section or a flipped default fails offline. Each state is the
/// default profile with Engine Optimizations on (as the other engine tests build it) and only that option changed; a key
/// the option does not list must not change between its states. A guard compares the table with the options the Engine
/// page defines (src/DcsVr.App/ui/app.js, the engineControls card), so a new option without a row fails.</summary>
static class EngineKeysTests
{
    /// <summary>"Section.Key" -> the value written, or null: the key must be absent.</summary>
    sealed record State(string Label, Func<VrProfile, VrProfile> Set, Dictionary<string, string?> Expected, bool EmulatedListsMatter = false);
    enum IniKind { DcsQvCull, CpuOpt }
    /// <summary><paramref name="DevConstants"/>: the module constants Developer mode writes may change between the states too.</summary>
    sealed record Row(string Option, IniKind File, State[] States, bool DevConstants = false);

    static Dictionary<string, string?> K(params (string Key, string? Value)[] keys) => keys.ToDictionary(k => k.Key, k => k.Value, StringComparer.OrdinalIgnoreCase);
    static State S(string label, Func<VrProfile, VrProfile> set, params (string, string?)[] keys) => new(label, set, K(keys));
    /// <summary>A bool option: one key set with it on, one with it off.</summary>
    static Row Bool(string option, IniKind file, Func<VrProfile, bool, VrProfile> set, (string, string?)[] on, (string, string?)[] off) =>
        new(option, file, [S("on", p => set(p, true), on), S("off", p => set(p, false), off)]);
    static Row Bool(string option, Func<VrProfile, bool, VrProfile> set, (string, string?)[] on, (string, string?)[] off) => Bool(option, IniKind.DcsQvCull, set, on, off);

    const string DevPayload = @"D:\dev\payload.dll", DevIni = @"D:\dev\dev.ini";

    static readonly Row[] Rows =
    [
        // The master switch: off, the module runs Perception-only; the GPU savings that need it and the prefetch fix go to 0 / off.
        Bool("engineOptimizations", (p, v) => p with { EngineOptimizations = v },
            [("General.PerceptionOnly", "0"), ("D3D.BillboardVbSpread", "256"), ("D3D.BillboardPrefilterCache", "1"), ("D3D.BillboardPack", "272"), ("D3D.BillboardPinAtCreation", "1"), ("D3D.TreesByLimit", "3"), ("D3D.TreeCull", "2"), ("ChainFast.AsubGpuGrid", "1"), ("D3D.PayloadLean", "3"), ("D3D.CubeOverlap", "1"), ("Water.SkipHiddenWater", null), .. EmptyItems("1", "1", "1"), ("D3D.EarlyShaders", "3"), ("Prefetch.Mode", "skip")],
            [("General.PerceptionOnly", "1"), ("D3D.BillboardVbSpread", "0"), ("D3D.BillboardPrefilterCache", "0"), ("D3D.BillboardPack", "0"), ("D3D.BillboardPinAtCreation", "0"), ("D3D.TreesByLimit", "0"), ("D3D.TreeCull", null), ("ChainFast.AsubGpuGrid", "0"), ("D3D.PayloadLean", null), ("D3D.CubeOverlap", null), ("Water.SkipHiddenWater", null), .. EmptyItems(null, null, null), ("D3D.EarlyShaders", null), ("Prefetch.Mode", "off")]),
        // Written only where it can matter (no driver command lists) and only with a recorder on; null = automatic, off on NVIDIA.
        new("engineRecordersEmulatedLists", IniKind.DcsQvCull,
        [
            new("on, emulated lists matter", p => p with { EngineRecordersEmulatedLists = true }, K(("Model.RecordersEmulatedLists", "1")), true),
            new("off, emulated lists matter", p => p with { EngineRecordersEmulatedLists = false }, K(("Model.RecordersEmulatedLists", null)), true),
            new("automatic on NVIDIA, emulated lists matter", p => p with { EngineRecordersEmulatedLists = null }, K(("Model.RecordersEmulatedLists", null)), true),
            new("on, driver command lists", p => p with { EngineRecordersEmulatedLists = true }, K(("Model.RecordersEmulatedLists", null))),
            new("on, both recorders off", p => p with { EngineRecordersEmulatedLists = true, EngineShadowRecorder = false, EngineGBufferRecorder = false },
                K(("Model.RecordersEmulatedLists", null), ("Model.ShadowRecorder", "0"), ("Model.GBufferRecorder", "0"), ("D3D.PayloadLean", null)), true),
        ]),
        // Individual optimizations.
        Bool("engineGBufferRecorder", (p, v) => p with { EngineGBufferRecorder = v }, [("Model.GBufferRecorder", "1"), ("D3D.PayloadLean", "3")], [("Model.GBufferRecorder", "0"), ("D3D.PayloadLean", null)]),
        Bool("engineModelAllocator", (p, v) => p with { EngineModelAllocator = v }, [("Model.AllocSlabs", "1")], [("Model.AllocSlabs", "0")]),
        // The task-queue clock does not need the streaming timer cache: the module keeps the cached time for either.
        Bool("engineShaderTimeCache", (p, v) => p with { EngineShaderTimeCache = v },
            [("Timing.ShaderTimeCache", "1"), ("Timing.TaskQueueClock", "1"), ("Timing.CacheUs", "1000")],
            [("Timing.ShaderTimeCache", "0"), ("Timing.TaskQueueClock", "1"), ("Timing.CacheUs", "1000")]),
        new("engineTaskQueueClock", IniKind.DcsQvCull,
        [
            S("on", p => p with { EngineTaskQueueClock = true }, ("Timing.TaskQueueClock", "1"), ("Timing.ShaderTimeCache", "1")),
            S("off", p => p with { EngineTaskQueueClock = false }, ("Timing.TaskQueueClock", "0"), ("Timing.ShaderTimeCache", "1")),
            S("on, streaming timer cache off", p => p with { EngineTaskQueueClock = true, EngineShaderTimeCache = false }, ("Timing.TaskQueueClock", "1"), ("Timing.ShaderTimeCache", "0")),
        ]),
        new("boostPrefetch", IniKind.DcsQvCull,
        [
            S("Skip (default)", p => p with { BoostPrefetch = PrefetchFix.Skip }, ("Prefetch.Mode", "skip")),
            S("Observe", p => p with { BoostPrefetch = PrefetchFix.Observe }, ("Prefetch.Mode", "observe")),
            S("Off", p => p with { BoostPrefetch = PrefetchFix.Off }, ("Prefetch.Mode", "off")),
        ]),
        Bool("engineShadowRecorder", (p, v) => p with { EngineShadowRecorder = v }, [("Model.ShadowRecorder", "1")], [("Model.ShadowRecorder", "0")]),
        Bool("engineShadowInstancing", (p, v) => p with { EngineShadowInstancing = v },
            [("Model.BigModelPages", "1"), ("Model.ShadowInstancing", "1"), ("Model.ShadowBatching", "1"), ("Model.ShadowPlanAsync", "1"), ("Model.ShadowTextureSkip", "1")],
            [("Model.BigModelPages", "0"), ("Model.ShadowInstancing", "0"), ("Model.ShadowBatching", "0"), ("Model.ShadowPlanAsync", "0"), ("Model.ShadowTextureSkip", "0")]),
        Bool("engineCostWeights", (p, v) => p with { EngineCostWeights = v }, [("Scene.CostWeights", "1")], [("Scene.CostWeights", "0")]),
        Bool("enginePartitionBoost", (p, v) => p with { EnginePartitionBoost = v }, [("Scene.PartitionBoost", "1")], [("Scene.PartitionBoost", "0")]),
        Bool("engineTextureDedupe", (p, v) => p with { EngineTextureDedupe = v }, 
            [("Texture.StreamDedupe", "1"), .. EmptyItems("1", "1", "1")], [("Texture.StreamDedupe", "0"), .. EmptyItems(null, null, null)]),
        Bool("engineEffectBufferSkip", (p, v) => p with { EngineEffectBufferSkip = v }, [("Effects.SkipSameConstantBuffer", "1")], [("Effects.SkipSameConstantBuffer", "0")]),
        Bool("enginePlainCounter", (p, v) => p with { EnginePlainCounter = v }, [("Model.PlainTriangleCounter", "1")], [("Model.PlainTriangleCounter", "0")]),
        Bool("engineFrameHeap", (p, v) => p with { EngineFrameHeap = v }, [("Model.FrameHeapSlabs", "1")], [("Model.FrameHeapSlabs", "0")]),
        Bool("engineStateFilter", (p, v) => p with { EngineStateFilter = v }, [("D3D.SplitFilter", "1"), ("Model.SrvTailTrim", "1")], [("D3D.SplitFilter", "0"), ("Model.SrvTailTrim", "0")]),
        Bool("engineBeeps", (p, v) => p with { EngineBeeps = v }, [("General.Beeps", "1")], [("General.Beeps", "0")]),
        // CPU optimizations: their own file, with or without Engine Optimizations.
        Bool("engineCpuOptInflate", IniKind.CpuOpt, (p, v) => p with { EngineCpuOptInflate = v }, [("DcsCpuOpt.Enabled", "1"), ("DcsCpuOpt.ZlibInflateOpt", "1")], [("DcsCpuOpt.Enabled", "1"), ("DcsCpuOpt.ZlibInflateOpt", "0")]),
        Bool("engineCpuOptTerrain", IniKind.CpuOpt, (p, v) => p with { EngineCpuOptTerrain = v }, [("DcsCpuOpt.TerrainLookupOpt", "1")], [("DcsCpuOpt.TerrainLookupOpt", "0")]),
        Bool("engineCpuOptGroundRoutes", IniKind.CpuOpt, (p, v) => p with { EngineCpuOptGroundRoutes = v }, [("DcsCpuOpt.TransportRouteOpt", "1")], [("DcsCpuOpt.TransportRouteOpt", "0")]),
        Bool("engineCpuOptLowPowerPacer", IniKind.CpuOpt, (p, v) => p with { EngineCpuOptLowPowerPacer = v }, [("DcsCpuOpt.LowPowerPacer", "1")], [("DcsCpuOpt.LowPowerPacer", "0")]),
        // 3D headphone audio takes priority over the sound cull.
        new("engineCpuOptSoundCull", IniKind.CpuOpt,
        [
            S("on", p => p with { EngineCpuOptSoundCull = true }, ("DcsCpuOpt.SoundCull", "1")),
            S("off", p => p with { EngineCpuOptSoundCull = false }, ("DcsCpuOpt.SoundCull", "0")),
            S("on with 3D headphone audio", p => p with { EngineCpuOptSoundCull = true, BinauralAudio = true }, ("DcsCpuOpt.SoundCull", "0")),
        ]),
        // GPU savings.
        Bool("engineShadowCache", (p, v) => p with { EngineShadowCache = v }, [("Shadows.CascadeCache", "1")], [("Shadows.CascadeCache", "0")]),
        Bool("engineWaterSkip", (p, v) => p with { EngineWaterSkip = v }, [("Water.SkipHiddenWater", "3")], [("Water.SkipHiddenWater", null)]),
        // On (default) writes nothing for the paths themselves (the module's defaults 7 / 3), and Cockpit cube overlap; Leave
        // out empty terrain items needs it.
        Bool("engineFastShaderPaths", (p, v) => p with { EngineFastShaderPaths = v }, [("D3D.ChainFast", null), ("D3D.ShaderFast", null), ("D3D.CubeOverlap", "1"), .. EmptyItems("1", "1", "1")],
            [("D3D.ChainFast", "0"), ("D3D.ShaderFast", "0"), ("D3D.CubeOverlap", null), .. EmptyItems(null, null, null)]),
        // Packed distant trees rides on Faster distant trees.
        Bool("engineBillboardSpread", (p, v) => p with { EngineBillboardSpread = v },
            [("D3D.BillboardVbSpread", "256"), ("D3D.BillboardPrefilterCache", "1"), ("D3D.BillboardPack", "272"), ("D3D.BillboardPinAtCreation", "1"), ("D3D.TreesByLimit", "3"), ("D3D.TreeCull", "2")],
            [("D3D.BillboardVbSpread", "0"), ("D3D.BillboardPrefilterCache", "0"), ("D3D.BillboardPack", "0"), ("D3D.BillboardPinAtCreation", "0"), ("D3D.TreesByLimit", "0"), ("D3D.TreeCull", null)]),
        new("engineBillboardPack", IniKind.DcsQvCull,
        [
            S("on", p => p with { EngineBillboardPack = true }, ("D3D.BillboardPack", "272"), ("D3D.BillboardPinAtCreation", "1"), ("D3D.TreesByLimit", "3"), ("D3D.TreeCull", "2"), ("D3D.BillboardVbSpread", "256")),
            S("off", p => p with { EngineBillboardPack = false }, ("D3D.BillboardPack", "0"), ("D3D.BillboardPinAtCreation", "0"), ("D3D.TreesByLimit", "0"), ("D3D.TreeCull", null), ("D3D.BillboardVbSpread", "256")),
            S("on, Faster distant trees off", p => p with { EngineBillboardPack = true, EngineBillboardSpread = false },
                ("D3D.BillboardPack", "0"), ("D3D.BillboardPinAtCreation", "0"), ("D3D.TreesByLimit", "0"), ("D3D.TreeCull", null), ("D3D.BillboardVbSpread", "0"), ("D3D.BillboardPrefilterCache", "0")),
        ]),
        // Cull hidden distant trees rides on Packed distant trees and is written with its TreesByLimit=3; off writes nothing.
        new("engineTreeCull", IniKind.DcsQvCull,
        [
            S("on", p => p with { EngineTreeCull = true }, ("D3D.TreeCull", "2"), ("D3D.TreesByLimit", "3"), ("D3D.BillboardPack", "272"), ("D3D.BillboardPinAtCreation", "1"), ("D3D.BillboardVbSpread", "256"), ("D3D.BillboardPrefilterCache", "1")),
            S("off", p => p with { EngineTreeCull = false }, ("D3D.TreeCull", null), ("D3D.TreesByLimit", "3"), ("D3D.BillboardPack", "272"), ("D3D.BillboardPinAtCreation", "1"), ("D3D.BillboardVbSpread", "256"), ("D3D.BillboardPrefilterCache", "1")),
            S("on, Packed distant trees off", p => p with { EngineTreeCull = true, EngineBillboardPack = false },
                ("D3D.TreeCull", null), ("D3D.TreesByLimit", "0"), ("D3D.BillboardPack", "0"), ("D3D.BillboardPinAtCreation", "0"), ("D3D.BillboardVbSpread", "256"), ("D3D.BillboardPrefilterCache", "1")),
            S("on, Faster distant trees off", p => p with { EngineTreeCull = true, EngineBillboardSpread = false },
                ("D3D.TreeCull", null), ("D3D.TreesByLimit", "0"), ("D3D.BillboardPack", "0"), ("D3D.BillboardPinAtCreation", "0"), ("D3D.BillboardVbSpread", "0"), ("D3D.BillboardPrefilterCache", "0")),
        ]),
        // Leave out empty terrain items: written only with Skip duplicate texture requests and Faster terrain and shader paths; off writes nothing.
        new("engineEmptyItemSkip", IniKind.DcsQvCull,
        [
            S("on", p => p with { EngineEmptyItemSkip = true }, [.. EmptyItems("1", "1", "1"), ("Texture.StreamDedupe", "1"), ("D3D.ShaderFast", null)]),
            S("off", p => p with { EngineEmptyItemSkip = false }, EmptyItems(null, null, null)),
            S("on, Skip duplicate texture requests off", p => p with { EngineEmptyItemSkip = true, EngineTextureDedupe = false }, [.. EmptyItems(null, null, null), ("Texture.StreamDedupe", "0")]),
            S("on, Faster terrain and shader paths off", p => p with { EngineEmptyItemSkip = true, EngineFastShaderPaths = false }, [.. EmptyItems(null, null, null), ("D3D.ShaderFast", "0"), ("D3D.ChainFast", "0"), ("D3D.CubeOverlap", null)]),
        ]),
        // Leave out tiny terrain triangles: with Quad Views in the headset and State filter. Automatic (null) by the card's memory: the
        // test of the levers of 0.8 (EngineLeverTests.cs).
        new("engineComputeCull", IniKind.DcsQvCull,
        [
            S("on", p => p with { QuadViews = QuadProvider.QuadViewsFoveated, EngineComputeCull = true }, ("D3D.ComputeCull", "2"), ("D3D.SplitFilter", "1"), ("Model.SrvTailTrim", "1")),
            S("off", p => p with { QuadViews = QuadProvider.QuadViewsFoveated, EngineComputeCull = false }, ("D3D.ComputeCull", null)),
            S("on, State filter off", p => p with { QuadViews = QuadProvider.QuadViewsFoveated, EngineComputeCull = true, EngineStateFilter = false }, ("D3D.ComputeCull", null), ("D3D.SplitFilter", "0")),
        ]),
        Bool("engineAsubGpuGrid", (p, v) => p with { EngineAsubGpuGrid = v }, [("ChainFast.AsubGpuGrid", "1")], [("ChainFast.AsubGpuGrid", "0")]),
        Bool("engineIdleEffectSkip", (p, v) => p with { EngineIdleEffectSkip = v }, [("D3D.EarlyShaders", "3")], [("D3D.EarlyShaders", null)]),
        // Advanced: written only when they differ from the module's defaults (1 and 0 = automatic).
        Bool("engineShaderCachePrewarm", (p, v) => p with { EngineShaderCachePrewarm = v }, [("Model.ShaderCachePrewarm", null)], [("Model.ShaderCachePrewarm", "0")]),
        new("engineShaderCompileWorkers", IniKind.DcsQvCull,
        [
            S("Auto (0)", p => p with { EngineShaderCompileWorkers = 0 }, ("Model.ShaderCompileWorkers", null)),
            S("2", p => p with { EngineShaderCompileWorkers = 2 }, ("Model.ShaderCompileWorkers", "2")),
            S("4", p => p with { EngineShaderCompileWorkers = 4 }, ("Model.ShaderCompileWorkers", "4")),
            S("6", p => p with { EngineShaderCompileWorkers = 6 }, ("Model.ShaderCompileWorkers", "6")),
        ]),
        // Developer options.
        new("engineTimerRefreshUs", IniKind.DcsQvCull,
        [
            S("1000 (default)", p => p with { EngineTimerRefreshUs = 1000 }, ("Timing.CacheUs", "1000")),
            S("500", p => p with { EngineTimerRefreshUs = 500 }, ("Timing.CacheUs", "500")),
            S("100, clamped", p => p with { EngineTimerRefreshUs = 100 }, ("Timing.CacheUs", "250")),
            S("5000, clamped", p => p with { EngineTimerRefreshUs = 5000 }, ("Timing.CacheUs", "2000")),
        ]),
        // On: the paths, and every module constant written explicitly (a few checked here; the trim test checks them all).
        new("engineDevMode", IniKind.DcsQvCull,
        [
            S("on", p => p with { EngineDevMode = true, EngineDevPayloadPath = DevPayload, EngineDevIniPath = DevIni },
                [("Dev.PayloadPath", DevPayload), ("Dev.IniPath", DevIni), ("General.LowPowerPacer", "0"), ("Hotkeys.DeveloperKeys", "0"), ("Cull.Enabled", "0"),
                ("D3D.ChainFast", "7"), ("D3D.ShaderFast", "3"), ("D3D.CubeOverlap", "1"), .. EmptyItems("1", "1", "1"), ("Governor.Enabled", "1"), ("Suite.Quick", "1")]),
            // Faster terrain and shader paths off in developer mode: the profile's 0 is the only value (it was written after the constant).
            S("on, fast paths off", p => p with { EngineDevMode = true, EngineDevPayloadPath = DevPayload, EngineDevIniPath = DevIni, EngineFastShaderPaths = false },
                [("D3D.ChainFast", "0"), ("D3D.ShaderFast", "0"), ("D3D.CubeOverlap", null), .. EmptyItems(null, null, null)]),
            S("off, paths set", p => p with { EngineDevMode = false, EngineDevPayloadPath = DevPayload, EngineDevIniPath = DevIni },
                ("Dev.PayloadPath", ""), ("Dev.IniPath", ""), ("General.LowPowerPacer", null), ("Hotkeys.DeveloperKeys", null), ("Cull.Enabled", null),
                ("D3D.ChainFast", null), ("D3D.ShaderFast", null), ("Governor.Enabled", null), ("Suite.Quick", null)),
            S("on, Engine Optimizations off", p => p with { EngineOptimizations = false, EngineDevMode = true, EngineDevPayloadPath = DevPayload, EngineDevIniPath = DevIni },
                ("General.PerceptionOnly", "1"), ("D3D.PayloadLean", null), ("Water.SkipHiddenWater", null), ("Dev.PayloadPath", ""), ("Dev.IniPath", ""), ("Cull.Enabled", null), ("D3D.ChainFast", null),
                ("D3D.BillboardVbSpread", "0"), ("D3D.BillboardPrefilterCache", "0"), ("D3D.BillboardPack", "0"), ("D3D.BillboardPinAtCreation", "0"), ("D3D.TreesByLimit", "0"), ("D3D.TreeCull", null), ("ChainFast.AsubGpuGrid", "0"), ("D3D.EarlyShaders", null), ("Prefetch.Mode", "off")),
        ], DevConstants: true),
        new("engineDevPayloadPath", IniKind.DcsQvCull,
        [
            S("set", p => p with { EngineDevMode = true, EngineDevPayloadPath = "  " + DevPayload + " " }, ("Dev.PayloadPath", DevPayload)),
            S("empty", p => p with { EngineDevMode = true, EngineDevPayloadPath = null }, ("Dev.PayloadPath", "")),
        ]),
        new("engineDevIniPath", IniKind.DcsQvCull,
        [
            S("set", p => p with { EngineDevMode = true, EngineDevIniPath = DevIni }, ("Dev.IniPath", DevIni)),
            S("empty", p => p with { EngineDevMode = true, EngineDevIniPath = null }, ("Dev.IniPath", "")),
        ]),
        Bool("engineDiagnosticHooks", (p, v) => p with { EngineDiagnosticHooks = v }, [("General.Diagnostics", "1"), ("Log.Census", "1")], [("General.Diagnostics", "0"), ("Log.Census", "0")]),
    ];

    /// <summary>The keys Leave out empty terrain items writes together.</summary>
    static (string, string?)[] EmptyItems(string? on, string? view, string? flight) => [("D3D.EmptyItemSkip", on), ("D3D.EmptyItemSkipView", view), ("D3D.EmptyItemSkipFlight", flight)];

    /// <summary>The ini as GetPrivateProfile* reads it: keys "Section.Key". A section or a key written twice fails (the
    /// reader would take only the first, so the second would be silently ignored).</summary>
    static Dictionary<string, string> Parse(string ini, Action<bool, string> require, string context)
    {
        var keys = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase); var sections = new HashSet<string>(StringComparer.OrdinalIgnoreCase); var section = "";
        foreach (var raw in ini.ReplaceLineEndings("\n").Split('\n'))
        {
            var line = raw.Trim();
            if (line.Length == 0 || line[0] is ';' or '#') continue;
            if (line[0] == '[') { section = line[1..line.IndexOf(']')].Trim(); require(sections.Add(section), $"{context}: section [{section}] written twice"); continue; }
            var eq = line.IndexOf('='); require(eq > 0, $"{context}: not a key: {line}");
            require(keys.TryAdd(section + "." + line[..eq].Trim(), line[(eq + 1)..].Trim()), $"{context}: [{section}] {line[..eq]} written twice");
        }
        return keys;
    }

    static string Write(IniKind file, VrProfile p, bool emulatedListsMatter) =>
        file == IniKind.CpuOpt ? ConfigurationWriters.CpuOpt(p) : ConfigurationWriters.DcsQvCull(p, null, emulatedListsMatter);

    /// <summary>The options of the Engine Optimizations tab in the interface's catalogue (catalog.js, groups.engine).</summary>
    static List<string> PageOptions(string workspace)
    {
        var js = File.ReadAllText(Path.Combine(workspace, "src/DcsVr.App/ui/catalog.js"));
        var start = js.IndexOf("    engine: {name:", StringComparison.Ordinal);
        var end = start < 0 ? -1 : js.IndexOf("    boost: {name:", start + 1, StringComparison.Ordinal);
        if (start < 0 || end < 0) throw new Exception("catalog.js: the engine group was not found");
        return [.. System.Text.RegularExpressions.Regex.Matches(js[start..end], @"\b(?:main|adv|dev):\[([^\]]*)\]").SelectMany(m => System.Text.RegularExpressions.Regex.Matches(m.Groups[1].Value, @"'(\w+)'")).Select(m => m.Groups[1].Value)];
    }

    public static void Register(Action<string, Action> test, Action<bool, string> require, string workspace)
    {
        void Require(bool value, string message = "Assertion failed") => require(value, message);
        var baseProfile = new VrProfile { EngineOptimizations = true };

        test("Engine page keys: every option on the Engine page has a row, and every row is an Engine page option", () =>
        {
            var page = PageOptions(workspace);
            Require(page.Count >= 30, "the engineControls card was parsed: " + page.Count + " fields");
            Require(page.Count == page.Distinct().Count(), "an option twice on the page: " + string.Join(", ", page.GroupBy(o => o).Where(g => g.Count() > 1).Select(g => g.Key)));
            var rows = Rows.Select(r => r.Option).ToList();
            Require(rows.Count == rows.Distinct().Count(), "a row twice: " + string.Join(", ", rows.GroupBy(o => o).Where(g => g.Count() > 1).Select(g => g.Key)));
            var missing = page.Except(rows).ToList(); var extra = rows.Except(page).ToList();
            Require(missing.Count == 0, "Engine page options without a row in EngineKeysTests: " + string.Join(", ", missing));
            Require(extra.Count == 0, "rows for options not on the Engine page: " + string.Join(", ", extra));
        });

        foreach (var row in Rows)
            test("Engine page keys: " + row.Option + " (" + (row.File == IniKind.CpuOpt ? "DcsCpuOpt.ini" : "DcsQvCull.ini") + ")", () =>
            {
                Require(row.States.Length >= 2, row.Option + ": at least two states");
                var listed = row.States.SelectMany(s => s.Expected.Keys).ToHashSet(StringComparer.OrdinalIgnoreCase);
                if (row.DevConstants) listed.UnionWith(ConfigurationWriters.DcsQvCullConstants.Select(c => c.Section + "." + c.Key));
                var parsed = new List<(State State, Dictionary<string, string> Keys)>();
                foreach (var state in row.States)
                {
                    var context = $"{row.Option} {state.Label}";
                    var keys = Parse(Write(row.File, state.Set(baseProfile), state.EmulatedListsMatter), require, context);
                    foreach (var (key, want) in state.Expected)
                    {
                        var has = keys.TryGetValue(key, out var got);
                        if (want is null) Require(!has, $"{context}: {key} must be absent, is {got}");
                        else Require(has && got == want, $"{context}: {key}={want} expected, got {(has ? got : "(absent)")}");
                    }
                    parsed.Add((state, keys));
                }
                // No key outside the row's list changes between its states (a hidden side effect of the option).
                var first = parsed[0].Keys;
                foreach (var (state, keys) in parsed.Skip(1))
                {
                    var changed = first.Keys.Union(keys.Keys, StringComparer.OrdinalIgnoreCase)
                        .Where(k => !listed.Contains(k) && (!first.TryGetValue(k, out var a) | !keys.TryGetValue(k, out var b) || a != b)).ToList();
                    Require(changed.Count == 0, $"{row.Option} {state.Label}: keys not in the row change against {parsed[0].State.Label}: {string.Join(", ", changed)}");
                }
            });
    }
}
