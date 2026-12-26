using DcsVr.Core;

namespace DcsVr.Tests;

/// <summary>What the app says after a DCS update that changed code the engine module needs, from the module's own lines.</summary>
static class DcsUpdateTests
{
    private const string Build = "2.9.35.40000";

    private static EngineStatus Engine(string name, params string[] lines)
    {
        var options = Make(name + "/sg/DCS/Config/options.lua", "options={}");
        File.SetLastWriteTimeUtc(Make(name + "/sg/DCS/Scripts/DcsQvCull/DcsQvCull.dll", "loader"), DateTime.UtcNow.AddMinutes(-5)); Make(name + "/sg/DCS/Scripts/Hooks/DcsQvCull.lua", "-- hook");
        Make(name + "/sg/DCS/Scripts/DcsQvCull/DcsQvCull.log", string.Join("\n", ["21:40:32.000 loader: starting payload active_1.dll (generation 1)", "21:40:32.100 env: DCS " + Build + " (dcs.log: x)", .. lines]) + "\n");
        return EngineOptimizations.Read(options, null, false);
    }

    public static void Register()
    {
        Test("After a DCS update, each engine part whose code changed is named and counted, from the resolver's own line", () =>
        {
            const string Why = "VIS_x changed: code differs at +0x12 (Visualizer.dll 0x6b200000)";
            var status = Engine("resolver-refusals",
                "21:40:33.000 model allocator: resolve: model allocator slabs off: " + Why + "; not installed",
                "21:40:33.000 triangle counter: resolve: plain triangle counter off: " + Why + "; not installed",
                "21:40:33.000 partition weights: resolve: partition weights (GraphSceneObject) off: " + Why + "; skipped",
                "21:40:33.000 frame heap: resolve: frame heap slabs off: " + Why + "; not installed",
                "21:40:33.000 resolve: task-queue clock off: ED_clock missing (edCore.dll 0x6b200000); skipped",
                "21:40:33.000 resolve: split filter off: " + Why + "; +2 resting on them",
                "21:40:33.000 resolve: cascade cache off: " + Why, "21:40:33.000 cascade cache: GraphicsCore.dll is not the analysed build (x); unavailable",
                // Neither is a part turned off by this DCS version.
                "21:40:33.000 resolve: g-buffer counter off: " + Why, "21:40:33.000 resolve: FX constant buffer skip off: DX_a not loaded (DX11Shader.dll 0x00000000)");
            string[] parts = ["Balance culling by object cost", "Cache distant shadows", "Frame memory per thread", "Lock-free statistics counter", "Model data allocator", "Redundant state filter", "Task queue clock cache"];
            Require(status.VersionWarnings.Order(StringComparer.Ordinal).SequenceEqual(parts.Select(p => p + " is off: it does not support this DCS version. The other optimizations still run.")), string.Join(" | ", status.VersionWarnings));
            Require(status.Warnings.SequenceEqual(status.VersionWarnings), "nothing said twice or with another reason: " + string.Join(" | ", status.Warnings));
            Require(DcsCompatibility.Assess(Build, Build, Build, status, true) is { Count: 7 } line && line.Text.StartsWith("DCS 2.9.35 detected. 7 engine optimizations could not find their code"), "Home counts them");
        });
        Test("After a DCS update, a CPU optimization that no longer finds its code says it is not checked on this DCS version", () =>
        {
            CpuOptPart Part(string value) => EngineOptimizations.ParseCpuOptLog(["event=init version=0.1.0 sound=" + value + " pacer=disabled terrain=disabled route=disabled zlib=disabled"]).Single();
            foreach (var reason in new[] { "snd_process_body_changed", "snd_process_pattern_not_found", "update_source_extent_0x1a0", "lookup_insert_call_moved", "route_constant_changed@0x1234", "ambiguous_snd_process_match",
                         "edCore_imports_missing", "multiple edterrain4.dll lookup matches across sections", "edterrain4.dll lookup function not found", "SND_process export not found", "could not resolve frame_counter (ff 05) from SND_process" })
                Require(Part("skip(" + reason + ")") is { State: "off", UnknownBuild: true, Reason: "not checked on this DCS version" }, reason);
            foreach (var other in new[] { "skip(ed_sound.dll not loaded)", "skip(bad_pe_image)", "skip(iat_not_zlib1(already_hooked?))", "err(iat_write_failed)", "err(VirtualAlloc failed for the trampoline)" })
                Require(Part(other) is { State: "off", UnknownBuild: false }, other);
        });
        Test("A start of DCS that could not load the engine module is not hidden by the log of an earlier start", () =>
        {
            Require(Engine("old-log") is { State: "loaded" }, "the earlier start");
            var options = Make("old-log/sg/DCS/Config/options.lua", "options={}"); var log = Make("old-log/sg/DCS/Scripts/DcsQvCull/DcsQvCull.log", "21:40:32.000 loader: starting payload active_1.dll (generation 1)\n");
            var dcsLog = Make("old-log/sg/DCS/Logs/dcs.log", "2026-10-07 21:00:00.000 ERROR   DcsQvCull (Main): failed to load native module: error loading module\n");
            File.SetLastWriteTimeUtc(dcsLog, File.GetLastWriteTimeUtc(log).AddMinutes(1));
            Require(EngineOptimizations.Read(options, dcsLog, false) is { State: "failed" } failed && failed.Summary.Contains("failed to load native module"), "the later start failed");
            File.SetLastWriteTimeUtc(dcsLog, File.GetLastWriteTimeUtc(log).AddMinutes(-1));
            Require(EngineOptimizations.Read(options, dcsLog, false) is { State: "loaded" }, "the module's log is the newer one");
            File.WriteAllText(dcsLog, "2026-10-07 21:00:00.000 INFO    APP (Main): start\n"); File.SetLastWriteTimeUtc(dcsLog, File.GetLastWriteTimeUtc(log).AddMinutes(1));
            Require(EngineOptimizations.Read(options, dcsLog, false) is { State: "loaded" }, "no failure in dcs.log");
        });
        Test("Why 3D audio is off is still told when the engine log of a long evening passed 8 MB", () =>
        {
            const string Off = "10:01:00.000 audio: off (no HRTF set: default)";
            var filler = string.Concat(Enumerable.Repeat("10:02:00.000 stats: " + new string('x', 200) + "\n", 42000));
            var log = Make("long-audio/DcsQvCull.log", "10:00:00.000 DcsQvCull loader started\n" + Off + "\n" + filler);
            Require(new FileInfo(log).Length > 8L * 1024 * 1024 && Binaural.AudioLogLines(log).Contains(Off), "the line at the start");
        });
        Test("After a DCS update that breaks the module's collect hook, the app says that all engine optimizations are off", () =>
        {
            const string AllOff = "21:40:34.000 engine: the collect hook is not installed; engine optimizations OFF for this session (the other features keep running)";
            foreach (var (name, error) in new[] { ("exports", "ERROR: Scene.dll exports not found (vtable=0000 collect=0000); DCS version changed?"), ("slot", "ERROR: vtable slot 3 is 00007FF8, expected 00007FF9; refusing to patch") })
            {
                var status = Engine("collect-hook/" + name, "21:40:33.000 " + error, AllOff);
                Require(status.Warnings.Single().StartsWith("All engine optimizations are off: they do not support this DCS version.") && status.VersionWarnings.Count == 1, name + ": " + string.Join(" | ", status.Warnings));
                Require(DcsCompatibility.Assess(Build, Build, Build, status, true)?.Text == "DCS 2.9.35 detected. The engine optimizations could not find their code and are off; everything else works.", name + ": Home");
            }
            Require(Engine("collect-hook/other", AllOff) is { VersionWarnings.Count: 0, Warnings: [var other] } && other.StartsWith("All engine optimizations are off: a check"), "without a word on the build");
        });
    }
}
