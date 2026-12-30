using System.Text;
using DcsVr.Core;

namespace DcsVr.Tests;

/// <summary>What a flight's logs say: Last flight and Configured vs ran.</summary>
static class FlightLogTests
{
    public static void Register()
    {
        Test("Last flight: the parsed-file cache stays small when new Pimax logs keep appearing", () =>
        {
            // Review 12: every pvr_srv_log_<time>.txt is a new path; the cache keeps at most CacheLimit entries.
            var folder = Path.Combine(root, "lastflight-cache-cap"); Directory.CreateDirectory(folder);
            LastFlight.ClearCache();
            var parses = 0;
            for (var i = 0; i < LastFlight.CacheLimit * 3; i++)
            {
                var path = Path.Combine(folder, $"pvr_srv_log_26-12-11-10-{i / 60:00}-{i % 60:00}.txt"); File.WriteAllText(path, "rendering fps: 90\n");
                Require(LastFlight.Cached(path, () => { parses++; return new List<string> { "x" }; }) is [ "x" ], "value returned");
                Require(LastFlight.CacheCount <= LastFlight.CacheLimit, "cache count " + LastFlight.CacheCount);
            }
            Require(parses == LastFlight.CacheLimit * 3, "each new file parsed once: " + parses);
            // An unchanged file is still a hit, also right after the cache started over.
            var last = Directory.GetFiles(folder).Max()!;
            Require(LastFlight.Cached(last, () => { parses++; return new List<string>(); }) is [ "x" ] && parses == LastFlight.CacheLimit * 3, "unchanged file served from the cache");
            LastFlight.ClearCache();
        });
        Test("Last flight: dcs.log session, Pimax frames, OFXR modes and frame time, DLSS 5, CPU Boost and the engine prefetch fix", () =>
        {
            var start = new DateTimeOffset(2026, 10, 5, 17, 37, 28, TimeSpan.Zero);
            var invariant = System.Globalization.CultureInfo.InvariantCulture;
            string L(DateTimeOffset t, string format) => t.ToLocalTime().ToString(format, invariant);
            var session = LastFlight.ParseDcsSession("=== Log opened UTC 2026-10-05 17:37:28\n2026-10-05 17:37:30.358 INFO    APP (Main): Command line: \"DCS.exe\"\n",
                "2026-10-05 17:43:12.879 INFO    DX11BACKEND (31660): total_size: 0\n2026-10-05 17:43:12.892 INFO    VISUALIZER (31660): render thread has stopped\n=== Log closed.\n", start.AddHours(1));
            Require(session is { Closed: true } s1 && s1.Start == start && s1.End == new DateTimeOffset(2026, 10, 5, 17, 43, 12, 892, TimeSpan.Zero));
            Require(LastFlight.ParseDcsSession("no header", "", start) is null);
            var crashed = LastFlight.ParseDcsSession("=== Log opened UTC 2026-10-05 17:37:28\n", "2026-10-05 17:40:00.000 INFO x\n", start.AddHours(1));
            Require(crashed is { Closed: false } c1 && c1.End == start.AddSeconds(152));
            // R148 (DCS 2.9.31, as 2.9.30): a clean exit no longer writes "=== Log closed."; its last line is the render thread
            // stopping (trimmed from the flight's dcs.log). Lines after it are something else (still running, or a crash).
            const string r148Head = "=== Log opened UTC 2026-10-28 17:44:41\n2026-10-28 17:44:41.459 WARNING EDCORE (Main): hypervisor is active\n";
            const string r148Tail = "2026-10-28 17:55:36.269 WARNING SCENE (25812): Scene was removed with 405 alive lights\n2026-10-28 17:55:37.472 INFO    DX11BACKEND (25812): DX11Renderer::shutdown()\n"
                + "2026-10-28 17:55:38.942 INFO    DX11BACKEND (25812): total_size: 0\n2026-10-28 17:55:38.957 INFO    VISUALIZER (25812): render thread has stopped\n";
            Require(LastFlight.ParseDcsSession(r148Head, r148Tail, start.AddDays(30)) is { Closed: true } r148 && r148.End == new DateTimeOffset(2026, 10, 28, 17, 55, 38, 957, TimeSpan.Zero), "R148 clean exit");
            Require(LastFlight.ParseDcsSession(r148Head, r148Tail.Replace("\n", "\r\n"), start.AddDays(30)) is { Closed: true }, "CRLF");
            Require(LastFlight.ParseDcsSession(r148Head, r148Tail + "2026-10-28 17:55:39.100 ERROR   EDCORE (Main): something after the render thread\n", start.AddDays(30)) is { Closed: false }, "not the last line");
            // OFXR's close record (patch 0065), trimmed from R148's flight log: the first instance (a probe) closes and a reopen
            // marker follows; the log is closed only when a close record is the last logger record.
            string[] ofxrHead = ["seq=1 ms=0.758 tid=37692 phase=I op=logger result=401 dur_us=0 a=256 b=0 c=34896", "seq=9 ms=6.566 tid=37692 phase=I op=logger result=0 dur_us=0 a=0 b=0 c=0",
                "seq=10 ms=7.798 tid=37692 phase=I op=logger result=0 dur_us=0 a=2 b=34896 c=5", "seq=561071 ms=314356.829 tid=25812 phase=I op=latency_status result=12 dur_us=0 a=13624 b=45 c=0"];
            Require(!LastFlight.OfxrClosed(ofxrHead) && !LastFlight.OfxrClosed(null) && !LastFlight.OfxrClosed([]), "reopened, still running");
            Require(LastFlight.OfxrClosed([.. ofxrHead, "seq=1426297 ms=633504.271 tid=25812 phase=I op=logger result=0 dur_us=0 a=0 b=0 c=0\r"]), "closed at exit");
            Require(LastFlight.OfxrClosed([.. ofxrHead, "seq=1426297 ms=633504.271 tid=25812 phase=I op=logger result=0 dur_us=0 a=0 b=0 c=0", "seq=1426298 ms=633504.3 tid=1 phase=I op=latency_status result=12 dur_us=0 a=1 b=0 c=0"]), "lines after the close record");
            Require(!LastFlight.OfxrClosed([.. ofxrHead, "seq=1426297 ms=633504.271 tid=25812 phase=I op=logger result=0 dur_us=0 a=0 b=0 c=4"]), "a count record is not the close record");
            // Pimax: the DCS process's lines inside the session; loading seconds (under 1 FPS) and other processes are skipped.
            string P(DateTimeOffset t, int pid, double a, double c, int missed, int discard) =>
                $"[{L(t, "yy-MM-dd HH:mm:ss.fff")}][26424][info][PSRV] {pid} Warning rendering fps:(a:{a.ToString(invariant)},c:{c.ToString(invariant)}) Missed:(a:{missed},c:0,bl:0) Stale:(a:0) Discard:(a:{discard}) GPU: 65% CPU: 97%";
            var pimax = new[] { P(start.AddSeconds(-30), 0, 90, 90, 0, 0), P(start.AddSeconds(10), 24208, .04437, 88.99, 87, 0), P(start.AddSeconds(60), 24208, 90.013079, 89.995608, 28, 28),
                P(start.AddSeconds(61), 24208, 75.637003, 89.999387, 28, 13), P(start.AddSeconds(62), 999, 30, 90, 60, 0), "[26-10-05 19:57:29.656][32656][info][PSRV] hmd: 493.147220 FPS" };
            var frames = LastFlight.ParsePimax(pimax, start, start.AddMinutes(5), 24208)!;
            Require(frames.Seconds == 2 && Math.Abs(frames.AverageFps - 82.825041) < 1e-4 && frames.Missed == 56 && frames.Discarded == 41 && frames.AtRefreshShare == .5);
            Require(LastFlight.ParsePimax(pimax, start, start.AddMinutes(5), null)!.Seconds == 3, "any non-zero process without a PID");
            // OFXR: once-a-second latency_status (multiplier + 10 adaptive, a = p90 frame cost in µs) and adaptive switches.
            var ofxr = LastFlight.ParseOfxr([
                "seq=14 ms=51876.732 tid=31660 phase=I op=adaptive_switch result=5 dur_us=0 a=0 b=2 c=0",
                "seq=84 ms=100545.118 tid=31660 phase=I op=latency_status result=12 dur_us=0 a=0 b=0 c=0",
                "seq=2321 ms=119052.254 tid=31660 phase=I op=adaptive_switch result=2 dur_us=0 a=2 b=3 c=24581",
                "seq=230013 ms=306904.592 tid=31660 phase=I op=latency_status result=13 dur_us=0 a=27409 b=31 c=44444",
                "seq=232125 ms=307905.616 tid=31660 phase=I op=latency_status result=13 dur_us=0 a=28206 b=30 c=44444",
                "seq=232126 ms=308905.616 tid=31660 phase=I op=latency_status result=12 dur_us=0 a=20000 b=30 c=44444",
                "seq=9345 ms=123974.375 tid=31660 phase=I op=adaptive_switch result=1 dur_us=0 a=3 b=2 c=6752",
                "seq=429 ms=112503.069 tid=26532 phase=I op=submission_timing result=1 dur_us=0 a=196610 b=131072 c=19036828363629029"])!;
            Require(ofxr.Share is { Seconds2x: 2, Seconds3x: 2, Switches: 2, Adaptive: true, Cadence: false } && ofxr.Times is { P50Ms: 27.4, P90Ms: 28.2, Seconds: 3 });
            Require(LastFlight.ParseOfxr(["seq=1 ms=0.000 tid=27164 phase=I op=logger result=401 dur_us=0 a=128 b=0 c=24208"]) is null);
            // Adaptive cadence: 11 is 1X (full rate, generation paused); 8 enters 1X and 9-12 leave it; 13 turns cadence on.
            var cadence = LastFlight.ParseOfxr(["seq=1 ms=0 tid=1 phase=I op=adaptive_switch result=13 dur_us=0 a=0 b=2 c=0",
                "seq=2 ms=1000 tid=1 phase=I op=latency_status result=12 dur_us=0 a=20000 b=0 c=0", "seq=3 ms=1500 tid=1 phase=I op=adaptive_switch result=8 dur_us=0 a=2 b=1 c=7000",
                "seq=4 ms=2000 tid=1 phase=I op=latency_status result=11 dur_us=0 a=8000 b=0 c=0", "seq=5 ms=3000 tid=1 phase=I op=latency_status result=11 dur_us=0 a=8100 b=0 c=0",
                "seq=6 ms=3500 tid=1 phase=I op=adaptive_switch result=11 dur_us=0 a=1 b=2 c=0"])!;
            Require(cadence.Share is { Seconds1x: 2, Seconds2x: 1, Seconds3x: 0, Switches: 2, Adaptive: true, Cadence: true }, "1X seconds and switches in and out of it");
            // 14 and 15 (told-time offset moves, blocked moves) and anything newer are not frame-generation switches.
            var moves = LastFlight.ParseOfxr(["seq=1 ms=0 tid=1 phase=I op=latency_status result=12 dur_us=0 a=20000 b=0 c=0",
                "seq=2 ms=100 tid=1 phase=I op=adaptive_switch result=14 dur_us=0 a=2 b=3 c=0", "seq=3 ms=200 tid=1 phase=I op=adaptive_switch result=15 dur_us=0 a=3 b=2 c=0",
                "seq=4 ms=300 tid=1 phase=I op=adaptive_switch result=16 dur_us=0 a=2 b=1 c=0", "seq=5 ms=400 tid=1 phase=I op=adaptive_switch result=2 dur_us=0 a=2 b=3 c=0"])!;
            Require(moves.Share is { Switches: 1, Seconds1x: 0, Cadence: true }, "Offset and blocked moves are not counted as switches; they show cadence ran");
            // Audit 2026-12-12: the pilot's own mode change in flight is not a switch of adaptive control. A flight on Auto with
            // Only when needed, resting at 1X; the pilot picks 3X under Frame generation: OFXR turns adaptive control off
            // (5), stops cadence (12: 1X left, nothing decided; then 13 off) and switches by hand (4, a=2 b=3). Back to Auto
            // later (5 on, 13 on), then two switches adaptive control made itself (8 into 1X, 2 up to 3X).
            var liveSwitch = LastFlight.ParseOfxr([
                "seq=881204 ms=1184211.402 tid=31660 phase=I op=adaptive_switch result=13 dur_us=0 a=0 b=2 c=1",
                "seq=881377 ms=1185012.118 tid=31660 phase=I op=latency_status result=12 dur_us=0 a=10742 b=30 c=13888",
                "seq=883910 ms=1190233.871 tid=31660 phase=I op=adaptive_switch result=8 dur_us=0 a=2 b=1 c=7321",
                "seq=884102 ms=1191012.530 tid=31660 phase=I op=latency_status result=11 dur_us=0 a=8217 b=30 c=13888",
                "seq=902416 ms=1247519.006 tid=31660 phase=I op=adaptive_switch result=5 dur_us=0 a=2 b=0 c=0",
                "seq=902417 ms=1247519.011 tid=31660 phase=I op=adaptive_switch result=12 dur_us=0 a=1 b=2 c=0",
                "seq=902418 ms=1247519.014 tid=31660 phase=I op=adaptive_switch result=13 dur_us=0 a=2 b=0 c=0",
                "seq=902533 ms=1247771.340 tid=31660 phase=I op=presenter_transition result=700 dur_us=0 a=3 b=0 c=2",
                "seq=902534 ms=1247771.343 tid=31660 phase=I op=adaptive_switch result=4 dur_us=0 a=2 b=3 c=0",
                "seq=902811 ms=1248013.224 tid=31660 phase=I op=latency_status result=3 dur_us=0 a=27409 b=30 c=13888",
                "seq=1010377 ms=1489044.917 tid=31660 phase=I op=adaptive_switch result=5 dur_us=0 a=0 b=3 c=0",
                "seq=1010378 ms=1489044.921 tid=31660 phase=I op=adaptive_switch result=13 dur_us=0 a=0 b=2 c=1",
                "seq=1010702 ms=1490013.650 tid=31660 phase=I op=latency_status result=13 dur_us=0 a=26104 b=30 c=13888",
                "seq=1023551 ms=1502870.233 tid=31660 phase=I op=adaptive_switch result=1 dur_us=0 a=3 b=2 c=4294974017"])!;
            Require(liveSwitch.Share is { Switches: 2, LiveChanges: 1, Seconds1x: 1, Seconds2x: 1, Seconds3x: 2, Adaptive: true, Cadence: true },
                "the pilot's live switch (4) and the cadence stop (12) are not adaptive switches: " + liveSwitch.Share);
            // Without the pilot's records the same flight has the same count: only 8 and 1 were decisions.
            Require(LastFlight.ParseOfxr(["seq=1 ms=0 tid=1 phase=I op=latency_status result=3 dur_us=0 a=27409 b=30 c=13888",
                "seq=2 ms=250 tid=1 phase=I op=adaptive_switch result=4 dur_us=0 a=3 b=2 c=0", "seq=3 ms=1000 tid=1 phase=I op=latency_status result=2 dur_us=0 a=14012 b=30 c=13888"])!.Share
                is { Switches: 0, LiveChanges: 1, Seconds2x: 1, Seconds3x: 1, Adaptive: false, Cadence: false }, "a fixed 3X switched to a fixed 2X by the pilot: no adaptive switch");
            // A fixed 2X switched to 3X writes the live transition alone (700 c=2, no adaptive_switch): one change in flight; the
            // session's own 700 at its start (c=0) is none, and an adaptive decision's 700 is followed by its adaptive_switch.
            Require(LastFlight.ParseOfxr(["seq=1 ms=0 tid=1 phase=I op=presenter_transition result=700 dur_us=0 a=2 b=0 c=0",
                "seq=2 ms=1000 tid=1 phase=I op=latency_status result=2 dur_us=0 a=14012 b=30 c=13888",
                "seq=3 ms=1500 tid=1 phase=I op=presenter_transition result=700 dur_us=0 a=3 b=1 c=2",
                "seq=4 ms=2000 tid=1 phase=I op=latency_status result=3 dur_us=0 a=27409 b=30 c=13888",
                "seq=5 ms=2500 tid=1 phase=I op=presenter_transition result=700 dur_us=0 a=2 b=0 c=2"])!.Share
                is { Switches: 0, LiveChanges: 2, Seconds2x: 1, Seconds3x: 1 }, "fixed to fixed in flight: counted from the live transitions");
            Require(LastFlight.ParseOfxr(["seq=1 ms=0 tid=1 phase=I op=latency_status result=12 dur_us=0 a=14012 b=30 c=13888",
                "seq=2 ms=500 tid=1 phase=I op=presenter_transition result=700 dur_us=0 a=3 b=1 c=2",
                "seq=3 ms=500 tid=1 phase=I op=adaptive_switch result=1 dur_us=0 a=2 b=3 c=17000"])!.Share
                is { Switches: 1, LiveChanges: 0 }, "an adaptive decision's transition is not a change in flight");
            Require(LastFlight.ParseOfxr(["seq=1 ms=0 tid=1 phase=I op=presenter_transition result=700 dur_us=0 a=3 b=1 c=2",
                "seq=2 ms=0 tid=2 phase=I op=latency_status result=12 dur_us=0 a=14012 b=30 c=13888",
                "seq=3 ms=1 tid=1 phase=I op=adaptive_switch result=1 dur_us=0 a=2 b=3 c=17000"])!.Share
                is { Switches: 1, LiveChanges: 0 }, "a once-a-second record from another thread between the 700 and its adaptive_switch");
            Require(LastFlight.ParseOfxr(["seq=1 ms=0 tid=1 phase=I op=adaptive_switch result=228 dur_us=0 a=1 b=2 c=1",
                "seq=2 ms=1000 tid=1 phase=I op=latency_status result=2 dur_us=0 a=14012 b=30 c=13888"])!.Share
                is { LiveChanges: 1, Cadence: false, Switches: 0 }, "the frame generation key (0228, result 228) is the pilot's change, not cadence");
            Require(LastFlight.ParseOfxr(["seq=1 ms=0 tid=1 phase=I op=adaptive_switch result=228 dur_us=0 a=3 b=2 c=1",
                "seq=2 ms=10 tid=1 phase=I op=presenter_transition result=700 dur_us=0 a=2 b=1 c=2",
                "seq=3 ms=1000 tid=1 phase=I op=latency_status result=3 dur_us=0 a=14012 b=30 c=13888"])!.Share
                is { LiveChanges: 1 }, "a key press and the transition it causes count once");
            // Audit 2026-12-13: the log reader keeps the fixed 2X <-> 3X transition (it was filtered out before ParseOfxr saw it);
            // the frame contract's result 41 (dev key) is not adaptive cadence; a .next log (failed rename at rotation) is found.
            Require(LastFlight.OfxrKeep("seq=9 ms=1 tid=1 phase=I op=presenter_transition result=700 dur_us=0 a=2 b=3 c=2") && !LastFlight.OfxrKeep("seq=9 ms=1 tid=1 phase=I op=presenter_transition result=701 dur_us=0 a=2 b=3 c=2"),
                "700 transitions reach the parser");
            Require(LastFlight.ParseOfxr(["seq=1 ms=0 tid=1 phase=I op=adaptive_switch result=41 dur_us=0 a=0 b=0 c=0",
                "seq=2 ms=1000 tid=1 phase=I op=latency_status result=3 dur_us=0 a=14012 b=30 c=13888"])?.Share is not { Cadence: true }, "result 41 is not adaptive cadence");
            Require(LastFlight.ParseOfxr(["seq=1 ms=0 tid=1 phase=I op=adaptive_switch result=13 dur_us=0 a=0 b=2 c=0", "seq=2 ms=1000 tid=1 phase=I op=latency_status result=12 dur_us=0 a=20000 b=0 c=0"])!.Share is { Seconds1x: 0, Cadence: true }, "Cadence on without 1X time");
            // Issue #17: why Only when needed kept generating. adaptive_throughput 6 carries the GPU time per frame at 1X (b's
            // high 32 bits, us) for each second; the seconds at 2 or 3 give the median, a second at 1X and other results do not count.
            var held = LastFlight.ParseOfxr(["seq=1 ms=0 tid=1 phase=I op=adaptive_switch result=13 dur_us=0 a=0 b=2 c=0",
                "seq=2 ms=1000 tid=1 phase=I op=latency_status result=12 dur_us=0 a=12000 b=0 c=0", "seq=3 ms=1000 tid=1 phase=I op=adaptive_throughput result=6 dur_us=0 a=2949120 b=44667659890400 c=0",
                "seq=4 ms=2000 tid=1 phase=I op=latency_status result=12 dur_us=0 a=12100 b=0 c=0", "seq=5 ms=2000 tid=1 phase=I op=adaptive_throughput result=6 dur_us=0 a=2949120 b=45526653349700 c=0",
                "seq=6 ms=2500 tid=1 phase=I op=adaptive_throughput result=6 dur_us=0 a=90 b=8589934595000 c=0", "seq=7 ms=2600 tid=1 phase=I op=adaptive_throughput result=4 dur_us=0 a=2 b=3 c=0"])!;
            // The seconds come from the same records (the frames each multiplier showed): two at 2X and the one at 1X.
            Require(held.Share is { Seconds2x: 2, Seconds1x: 1, Switches: 0, Cadence: true, GpuAt1xMs: 10.4 }, "GPU time at 1X while frames were generated");
            // GitHub #60 (audit 2026-12-08): latency_status said 2X (result 12) the whole flight while every frame was shown at
            // 3X (adaptive_throughput 6: 24-25 frames a second at 3X on a 72 Hz headset; the module's "capped 24.0 fps = 72/3").
            // The summary said "2x 257 s, 3x 0 s"; the excerpt of that flight log (12 s) now reads as 3X.
            var issue60 = File.ReadAllLines(Path.Combine(workspace, "tests/DcsVr.Tests/fixtures/issue60/ofxr-flight-excerpt.txt")).Where(l => !l.StartsWith('#')).ToArray();
            var at3 = LastFlight.ParseOfxr(issue60)!.Share!;
            Require(at3 is { Seconds1x: 0, Seconds2x: 0, Seconds3x: 12, Cadence: true, Adaptive: true }, $"#60: {at3}");
            Require(LastFlight.ParseOfxr(issue60.Where(l => !l.Contains("op=adaptive_throughput", StringComparison.Ordinal)))!.Share is { Seconds2x: 12, Seconds3x: 0 }, "without the throughput records: latency_status's multiplier, as before");
            // A second shared between multipliers: 20 frames at 2X and 10 at 3X take 40 and 30 of 70 refreshes.
            var mixed = LastFlight.ParseOfxr([$"seq=1 ms=0 tid=1 phase=I op=adaptive_throughput result=6 dur_us=0 a={(20UL << 16) | (10UL << 32)} b=0 c=0",
                $"seq=2 ms=1000 tid=1 phase=I op=adaptive_throughput result=6 dur_us=0 a={(20UL << 16) | (10UL << 32)} b=0 c=0"])!.Share!;
            Require(mixed is { Seconds2x: 1, Seconds3x: 1 }, mixed.ToString());
            // A flight at a fixed 2X (no adaptive control, no record 6) switched to Only when needed later (round 7 M5): its five
            // seconds at 2X still count, beside #60's twelve shown at 3X.
            string[] fixedFirst = [.. Enumerable.Range(0, 5).Select(i => $"seq={i + 1} ms={200000 + i * 1000}.000 tid=1 phase=I op=latency_status result=2 dur_us=0 a=12000 b=24 c=13888"), .. issue60];
            Require(LastFlight.ParseOfxr(fixedFirst)!.Share is { Seconds2x: 5, Seconds3x: 12, Seconds1x: 0 }, "fixed 2X, then cadence: " + LastFlight.ParseOfxr(fixedFirst)!.Share);
            Require(FramegenShare.PassThroughLimitMs(90) == 8.9 && FramegenShare.PassThroughLimitMs(72) == 11.1 && FramegenShare.PassThroughLimitMs(0) == 0 && held.Share!.GpuAt1xMs > FramegenShare.PassThroughLimitMs(90), "1X needs CPU and GPU under 80% of a refresh period");
            Require(LastFlight.ParseOfxr(["seq=1 ms=1000 tid=1 phase=I op=latency_status result=2 dur_us=0 a=20000 b=0 c=0"])!.Share is { GpuAt1xMs: null, Cadence: false }, "No estimate without cadence");
            // GitHub #68: DCS's CPU frame time while frames were generated (adaptive_throughput 1's a, us, right after its
            // second's latency_status), beside the CPU limit for 1X (0.95 of a refresh with Balanced, 0075; Steady 0.80). A second
            // at 1X (latency_status 11) does not count, nor a record 1 without its latency_status.
            string[] cpuLog = ["seq=1 ms=0 tid=1 phase=I op=adaptive_switch result=13 dur_us=0 a=0 b=2 c=1",
                "seq=2 ms=1000 tid=1 phase=I op=latency_status result=12 dur_us=0 a=15800 b=0 c=0", "seq=3 ms=1000 tid=1 phase=I op=adaptive_throughput result=1 dur_us=0 a=15600 b=9100 c=0",
                "seq=4 ms=2000 tid=1 phase=I op=latency_status result=13 dur_us=0 a=16000 b=0 c=0", "seq=5 ms=2000 tid=1 phase=I op=adaptive_throughput result=1 dur_us=0 a=15900 b=9300 c=0",
                "seq=6 ms=3000 tid=1 phase=I op=latency_status result=12 dur_us=0 a=15000 b=0 c=0", "seq=7 ms=3000 tid=1 phase=I op=adaptive_throughput result=1 dur_us=0 a=14800 b=9000 c=0",
                "seq=8 ms=4000 tid=1 phase=I op=latency_status result=11 dur_us=0 a=9000 b=0 c=0", "seq=9 ms=4000 tid=1 phase=I op=adaptive_throughput result=1 dur_us=0 a=5000 b=8000 c=0",
                "seq=10 ms=4500 tid=1 phase=I op=adaptive_throughput result=1 dur_us=0 a=99000 b=8000 c=0"];
            var cpuShare = LastFlight.ParseOfxr(cpuLog)!.Share!;
            Require(cpuShare is { CpuGeneratingMs: 15.6, Preference: PassThroughPreference.Balanced, CpuPassThroughShare: 0.95 } && FramegenShare.CpuPassThroughShareOf(PassThroughPreference.Steady) == 0.80
                && FramegenShare.CpuPassThroughShareOf(PassThroughPreference.PreferRefresh) == 0.95, cpuShare.ToString());
            Require(cpuShare.CpuNote(72) == "DCS's CPU frame time 15.6 ms (needs ≤ 13.2 ms for 1X)", cpuShare.CpuNote(72) ?? "null");
            Require(cpuShare.CpuNote(60) == "DCS's CPU frame time 15.6 ms is within its 15.8 ms, so late frames kept it generating", cpuShare.CpuNote(60) ?? "null");
            Require((cpuShare with { Preference = PassThroughPreference.Steady }).CpuNote(90) == "DCS's CPU frame time 15.6 ms (needs ≤ 8.9 ms for 1X)" && cpuShare.CpuNote(0) is null
                && (cpuShare with { Cadence = false }).CpuNote(72) is null && (cpuShare with { CpuGeneratingMs = null }).CpuNote(72) is null, "no note without what it needs");
            Require(LastFlight.ParseOfxr(cpuLog.Where(l => !l.Contains("result=1 ", StringComparison.Ordinal) || !l.Contains("adaptive_throughput", StringComparison.Ordinal)))!.Share is { CpuGeneratingMs: null }, "an older log: no CPU time");
            // The flight's refresh rate: the headset's compositor rate (rounded), else the module's.
            var cpuFlight = new FlightSummary(DateTimeOffset.UnixEpoch, DateTimeOffset.UnixEpoch.AddMinutes(5), true, 1, new HeadsetFrames(36, 72.0002, 0.5, 0, 0, 300), cpuShare, null, null, null, null);
            Require(cpuFlight.FramegenCpuNote == "DCS's CPU frame time 15.6 ms (needs ≤ 13.2 ms for 1X)" && (cpuFlight with { Headset = null, Cap = new FrameCap(36, 72, 1, 1) }).FramegenCpuNote == cpuFlight.FramegenCpuNote
                && (cpuFlight with { Headset = null }).FramegenCpuNote is null && JsonData.Serialize(cpuFlight).Contains("\"framegenCpuNote\"", StringComparison.Ordinal), "the summary's note");
            // Cheeky: the runtime came up, the hotkey toggled it twice; a failure is reported as such.
            var nr = LastFlight.ParseCheeky(["19:41:40.836 [T31660] DLSS-NR runtime search path=E:\\DCS\\bin\\CheekyFoveatedDLSS\\nvngx_dlssnr.dll error=0", "19:41:40.836 [T31660] DLSS-NR 310.8 feature-18 runtime initialized"],
                ["19:42:56.971 DLSS-NR hotkey toggled enabled=no", "19:43:00.551 DLSS-NR hotkey toggled enabled=yes"]);
            Require(nr is { State: "ran", Version: "310.8", Toggles: 2, OnAtExit: true, Error: null });
            Require(LastFlight.ParseCheeky(["19:41:40.836 [T31660] DLSS-NR feature creation failed error=-1160773628"], []) is { State: "failed", Error: { } e1 } && e1.StartsWith("DLSS-NR"));
            Require(LastFlight.ParseCheeky(["19:41:41.217 [T31660] DLSS-NR history view=1 calls=1 compensationFailures=0"], []).State == "not-started");
            // A one-frame skip (cache busy on a resize) and a runtime search miss in the first folder do not fail the flight.
            var busy = LastFlight.ParseCheeky(["19:41:40.836 [T31660] DLSS-NR runtime search path=E:\\DCS\\bin\\CheekyFoveatedDLSS\\nvngx_dlssnr.dll error=126",
                "19:41:40.840 [T31660] DLSS-NR 310.8 feature-18 runtime initialized",
                "19:41:41.000 [T9576] DLSS-NR active route=focus view=2 region=1520x1480@0,0 working=1520x1480 evaluations=1",
                "19:45:02.100 [T9576] DLSS-NR rejected view=2 state=NR input preparation failed; using original color reason=NR feature cache busy result=0x0 failures=1"], []);
            Require(busy is { State: "ran", Version: "310.8", Error: null, Rejected: 1 }, busy.ToString());
            // No folder had the runtime: Cheeky then logs only rejected frames, and the last search miss is the failure.
            var missing = LastFlight.ParseCheeky(["19:41:40.836 [T31660] DLSS-NR runtime search path=E:\\DCS\\bin\\CheekyFoveatedDLSS\\nvngx_dlssnr.dll error=126",
                "19:41:40.837 [T31660] DLSS-NR runtime search path=E:\\DCS\\bin\\nvngx_dlssnr.dll error=126",
                "19:45:02.100 [T9576] DLSS-NR rejected view=2 state=nvngx_dlssnr.dll could not load beside the processing DLL reason=runtime missing result=0x0 failures=1",
                "19:45:02.111 [T9576] DLSS-NR rejected view=3 state=nvngx_dlssnr.dll could not load beside the processing DLL reason=runtime missing result=0x0 failures=2"], []);
            Require(missing is { State: "failed", Version: null, Error: { } searchError } && searchError.StartsWith("DLSS-NR runtime search path=E:\\DCS\\bin\\nvngx_dlssnr.dll error=126"), missing.ToString());
            // The runtime started but every frame failed setup and none was evaluated: failed, not ran.
            var neverActive = LastFlight.ParseCheeky(["19:41:40.840 [T31660] DLSS-NR 310.8 feature-18 runtime initialized",
                "19:41:41.000 [T9576] DLSS-NR GPU setup failed stage=unsupported output hr=0x80070057",
                "19:41:41.001 [T9576] DLSS-NR rejected view=2 state=GPU setup failed result=0x80070057 failures=1",
                "19:41:41.011 [T9576] DLSS-NR GPU setup failed stage=unsupported output hr=0x80070057"], []);
            Require(neverActive is { State: "failed", Error: { } setupError } && setupError.StartsWith("DLSS-NR GPU setup failed stage=unsupported output"), neverActive.ToString());
            // The same failure once, then frames evaluated: ran.
            Require(LastFlight.ParseCheeky(["19:41:40.840 [T31660] DLSS-NR 310.8 feature-18 runtime initialized",
                "19:41:41.000 [T9576] DLSS-NR GPU setup failed stage=unsupported output hr=0x80070057",
                "19:41:41.100 [T9576] DLSS-NR active route=focus view=2 region=1520x1480@0,0 working=1520x1480 evaluations=1"], []) is { State: "ran", Error: null });
            Require(LastFlight.ParseCheeky(["19:41:40.836 [T31660] DLSS-NR runtime search path=E:\\DCS\\bin\\CheekyFoveatedDLSS\\nvngx_dlssnr.dll error=126",
                "19:41:40.840 [T31660] DLSS-NR 310.8 feature-18 runtime initialized"], []) is { State: "ran", Error: null, Rejected: 0 }, "A search miss followed by the start");
            // The runtime that never starts is still a failure; a key press after the session latch leaves DLSS 5 off.
            Require(LastFlight.ParseCheeky(["19:41:40.836 [T31660] DLSS-NR Init_Ext failed result=0xBAD00002"], []) is { State: "failed", Error: { } initError } && initError.StartsWith("DLSS-NR Init_Ext failed"));
            Require(LastFlight.ParseCheeky(["19:41:40.840 [T31660] DLSS-NR 310.8 feature-18 runtime initialized"], ["19:42:00.000 DLSS-NR hotkey toggled enabled=yes",
                "19:43:00.000 DLSS-NR hotkey ignored: DLSS 5 stopped for this session after repeated failures"]) is { Toggles: 1, OnAtExit: false });
            // Both Cheeky logs are appended to by every session with the time of day only (as in DCS's bin\CheekyFoveatedDLSS):
            // only the lines after the last startup marker belong to the last flight.
            var sessions = LastFlight.ParseCheeky([
                "18:02:11.100 [T1200] Cheeky 0.5.3 Standalone initializing; runtime remains resident until game exit",
                "18:02:40.836 [T1200] DLSS-NR 310.8 feature-18 runtime initialized",
                "19:37:24.334 [T26404] Cheeky 0.5.4 Standalone initializing; runtime remains resident until game exit",
                "19:41:40.836 [T31660] DLSS-NR feature creation failed error=-1160773628"],
                ["18:02:11.000 Initializing standalone host", "18:05:00.000 DLSS-NR hotkey toggled enabled=no", "18:06:00.000 DLSS-NR hotkey toggled enabled=yes", "18:07:00.000 DLSS-NR hotkey toggled enabled=no",
                 "19:37:24.332 Initializing standalone host", "19:37:25.729 Host ready; waiting for game graphics."]);
            Require(sessions is { State: "failed", Version: null, Toggles: 0, OnAtExit: null }, "The earlier session's runtime start and toggles are not this flight's");
            var earlier = LastFlight.ParseCheeky(["18:02:11.100 [T1200] Cheeky 0.5.3 Standalone initializing; runtime remains resident until game exit", "18:02:12.000 [T1200] DLSS-NR feature creation failed error=-1",
                "19:37:24.334 [T26404] Cheeky 0.5.3 Standalone initializing; runtime remains resident until game exit", "19:41:40.836 [T31660] DLSS-NR 310.8 feature-18 runtime initialized"],
                ["18:02:11.000 Initializing standalone host", "18:05:00.000 DLSS-NR hotkey toggled enabled=no", "19:37:24.332 Initializing OptiScaler host", "19:42:56.971 DLSS-NR hotkey toggled enabled=yes"]);
            Require(earlier is { State: "ran", Version: "310.8", Toggles: 1, OnAtExit: true, Error: null }, "An earlier session's failure is not this flight's");
            // Malformed or out-of-range numbers in any log are skipped, never thrown.
            Require(LastFlight.ParsePimax([P(start.AddSeconds(60), 24208, 90, 90, 0, 0).Replace("Missed:(a:0", "Missed:(a:99999999999999999999"), P(start.AddSeconds(61), 24208, 90, 90, 1, 0).Replace("a:90,", "a:9.0.0,")], start, start.AddMinutes(5), null) is null);
            Require(LastFlight.ParseOfxr(["seq=1 ms=0 tid=1 phase=I op=latency_status result=99999999999999999999 dur_us=0 a=1 b=0 c=0", "seq=2 ms=0 tid=1 phase=I op=latency_status result=12 dur_us=0 a=99999999999999999999999 b=0 c=0"]) is null);
            Require(LastFlight.ParseBoostStatus("{\"updatedAt\":\"2026-10-05T17:43:18+00:00\",\"dcsPid\":1.5,\"restored\":1e30,\"state\":\"restored\"}") is { DcsPid: null, Result.Restored: 0 });
            // CPU Boost status.json (an older one still naming the prefetch fix) and the engine prefetch fix's 10 s reports.
            var boost = LastFlight.ParseBoostStatus("{\"schemaVersion\":1,\"state\":\"restored\",\"updatedAt\":\"2026-10-05T17:43:18.0943102+00:00\",\"dcsPid\":24208,\"changed\":[\"DCS (PID 24208): priority AboveNormal\",\"DCS (PID 24208): affinity all CPUs 0xFFFF\",\"PimaxClient (PID 31476): Normal, affinity 0xFC03\",\"steamwebhelper (PID 32368): BelowNormal, affinity 0xC000\"],\"closed\":[],\"restored\":2,\"errors\":[\"Tobii.Service (PID 4616): Access is denied. (it may need the administrator rights option)\"],\"prefetch\":\"skip (loaded by DCS, see bin\\\\DcsVrPrefetchFix.log)\"}")!;
            Require(boost.DcsPid == 24208 && boost.Result is { State: "restored", Moved: 2, Restored: 2, Errors.Count: 1 });
            Require(LastFlight.ParseBoostStatus("{broken") is null && LastFlight.ParseBoostStatus("{\"state\":\"running\"}") is null);
            string F(DateTimeOffset t, string rest) => L(t, "yyyy-MM-dd HH:mm:ss") + " " + rest;
            var prefetch = LastFlight.ParsePrefetch([F(start.AddSeconds(-4), "prefetch fix started mode=skip window_ms=5000"), F(start.AddSeconds(6), "calls/s=0 skipped=0.0% pointers=1 imports=18 lookups=0 faults=0"),
                F(start.AddSeconds(256), "calls/s=22239 skipped=84.2% pointers=1 imports=40 lookups=0 faults=0"), F(start.AddSeconds(266), "calls/s=108385 skipped=98.3% pointers=1 imports=41 lookups=0 faults=0"),
                F(start.AddDays(-1), "calls/s=99999 skipped=0.0% pointers=1 imports=41 lookups=0 faults=0")], start, start.AddMinutes(6))!;
            Require(prefetch.Reports == 3 && prefetch.PeakCallsPerSecond == 108385 && prefetch.AverageCallsPerSecond == 65312 && prefetch.SkippedPercent == 95.9);
            // The engine module's 10 s reports: a frame rate held by the headset runtime (Virtual Desktop at 72 Hz / 2). Only
            // the last DCS start counts; the rate comes from the report or the governor line; malformed lines are skipped.
            var cap = LastFlight.ParseFrameCap(["08:00:00.000 DcsQvCull loader started from x", "08:00:10.000 perf: fps=80.0 ft p50/p95=12.0/13.0 ms render-thread busy=99% gpu util=60% (dcs 55%) verdict=CPU (0 s GPU, 10 CPU, 0 capped, 0 mixed of 10) engine=on",
                "08:07:14.884 DcsQvCull loader started from DcsQvCull.dll",
                "08:12:49.741 perf: fps=45.9 ft p50/p95=15.4/24.4 ms render-thread busy=78% gpu util=67% (dcs 62%) verdict=mixed (1 s GPU, 0 CPU, 1 capped, 4 mixed of 10) engine=on governor=0 views=4 pairs=2",
                "08:13:00.302 perf: fps=41.7 ft p50/p95=22.5/32.1 ms render-thread busy=62% gpu util=80% (dcs 72%) verdict=capped (1 s GPU, 0 CPU, 5 capped, 4 mixed of 10) engine=on governor=0 views=4 pairs=2",
                "08:13:01.357 governor: capped at 36.0 fps (72 Hz / 2): governor holding stage 0",
                "08:13:10.807 perf: fps=35.4 ft p50/p95=27.9/28.5 ms render-thread busy=53% gpu util=70% (dcs 63%) verdict=capped 36.0 fps = 72/2 (0 s GPU, 0 CPU, 10 capped, 0 mixed of 10) engine=on governor=0 views=4 pairs=2",
                "08:13:15.000 perf: fps=60.0 ft p50/p95=16.0/17.0 ms render-thread busy=99% gpu util=60% (dcs 55%) verdict=CPU (0 s GPU, 10 CPU, 0 capped, 0 mixed of 10) engine=on",
                "08:13:20.000 perf: fps=x verdict=", "garbage"])!;
            Require(cap is { Fps: 36, RefreshHz: 72, CappedReports: 2, Reports: 4, Divider: 2 }, "capped share and rate; CPU and GPU reports count");
            Require(LastFlight.ParseFrameCap(["08:13:01.357 governor: capped at 36,0 fps (72 Hz / 2): holding", "08:13:10.807 perf: fps=35,4 ft p50/p95=27,9/28,5 ms verdict=capped 36,0 fps = 72/2 (0 s GPU)"]) is { Fps: 36, RefreshHz: 72, Divider: 2, CappedReports: 1 }, "comma decimals of older payloads");
            Require(LastFlight.ParseFrameCap(["08:13:01.357 governor: capped at 1e999 fps (72 Hz / 2)", "08:13:10.807 perf: fps=35.4 ft p50/p95=27.9/28.5 ms verdict=capped (0 s GPU)"]) is { Fps: null, CappedReports: 1, Reports: 1 }, "no named rate");
            Require(LastFlight.ParseFrameCap(["08:00:01.000 perf: fps=30.0 ft p50/p95=33.0/40.0 ms verdict=GPU (9 s GPU)", "08:07:14.884 DcsQvCull loader started from x", "08:13:10.807 perf: fps=30.0 ft p50/p95=33.0/40.0 ms verdict=GPU (9 s GPU)",
                "08:13:20.807 perf: fps=30.0 ft p50/p95=33.0/40.0 ms verdict=CPU (0 s GPU)"]) is { GpuReports: 1, CappedReports: 0, Reports: 2 }, "reports at the graphics card's limit, of the last DCS start only");
            Require(LastFlight.ParseFrameCap(["garbage", "08:00:00.000 DcsQvCull loader started from x"]) is null, "no reports");
            // DCS's own frame rate from the same reports (#121): the last DCS start, without menus and loading ("none").
            static string Rate(string fps, string verdict) => $"08:13:10.807 perf: fps={fps} ft p50/p95=11.1/14.9 ms render-thread busy=n/a gpu util=14% (dcs 10%) verdict={verdict} (0 s GPU)";
            Require(LastFlight.ParseDcsRate([Rate("200.0", "CPU"), "08:07:14.884 DcsQvCull loader started from x", Rate("8.9", "none"), Rate("40.5", "GPU"), Rate("80.0", "CPU"), Rate("72,0", "capped 72,0 fps = 72/1"), "garbage"])
                is { Fps: 72, SlowFps: 40.5, Reports: 3 }, "DCS's frame rate: median and slowest tenth");
            Require(LastFlight.ParseDcsRate([Rate("80.0", "CPU"), Rate("80.0", "CPU")]) is null, "too short for a rate");
            // The engine optimizations row: the features line (perf_mon.h FeatureText), the in-flight key (engine.inc ToggleEngine,
            // config_load.inc), the shader warm-up (perf_mon.h WarmTick) and the GPU line (LogGpuEnv). Lines of a real flight (s11).
            string Features(int on, string states) => $"features: {on} of 18 configured on; AllocSlabs=on BigPages=on FrameHeap=on TriCounter=on TaskClock=on TimerCache=on TexDedupe=on CbSkip=on CostWeights=on PartitionBoost=on ShadowInst=on ShadowBatch=on PlanAsync=on ShadowTexSkip=on {states} SplitFilter=on Prefetch=on";
            string[] engineFlight = ["09:08:30.100 DcsQvCull loader started from C:\\x\\DcsQvCull.dll",
                "09:08:32.220 features: 10 of 18 configured on; AllocSlabs=idle(waiting) BigPages=idle(waiting) FrameHeap=on TriCounter=on TaskClock=on TimerCache=on TexDedupe=on CbSkip=on CostWeights=on PartitionBoost=idle(waiting) ShadowInst=on ShadowBatch=idle(waiting) PlanAsync=idle(waiting) ShadowTexSkip=on ShadowRec=idle(starting) GBufferRec=idle(starting) SplitFilter=idle(waiting) Prefetch=on",
                "09:08:42.087 env: GPU NVIDIA GeForce RTX 5090 (DCS's device, vendor 0x10de), driver 32.0.16.2114, dedicated 32187 MB, VRAM budget 31419 MB, DCS uses 9972 MB; DriverCommandLists=1; feature level b100; GPU busy from D3DKMT",
                "09:08:51.000 warmup: shader variants compiling (31 keys queued, 4 in progress); shadow instancing, batching, the texture skip and the recorders are only partly active until done",
                "09:09:09.110 warmup: done after 18 s (cache: 0 hits, 9 compiled in this batch; 200 hits, 9 compiled since start)",
                "09:09:12.000 " + Features(18, "ShadowRec=on GBufferRec=on"), "09:10:12.000 " + Features(18, "ShadowRec=on GBufferRec=on")];
            Require(LastFlight.ParseEngine(engineFlight) is { On: 18, Configured: 18, TurnedOff.Count: 0, NotStarted.Count: 0, RecordersUnavailable: false, OffSeconds: 0, Toggles: 0, OffAtExit: false, WarmupSeconds: 18, WarmupUnfinished: false, Seconds: 100 }, "all on after an 18 s warm-up");
            // Two turned themselves off for safety (latched) after running; one never left idle; a second warm-up still running at exit.
            var latchedFlight = LastFlight.ParseEngine([.. engineFlight, "09:11:00.000 warmup: shader variants compiling (5 keys queued, 1 in progress); …",
                "09:12:12.000 shadow recorder: off for this session", "09:12:22.000 " + Features(16, "ShadowRec=latched GBufferRec=latched")])!;
            Require(latchedFlight is { On: 16, Configured: 18, WarmupSeconds: 18, WarmupUnfinished: true } && latchedFlight.TurnedOff.SequenceEqual(["multi-threaded shadows", "multi-threaded G-buffer"]) && latchedFlight.NotStarted.Count == 0, "turned off for safety");
            var waiting = LastFlight.ParseEngine(["10:00:00.000 " + Features(17, "ShadowRec=on GBufferRec=on").Replace("PartitionBoost=on", "PartitionBoost=idle(waiting)").Replace("BigPages=on", "BigPages=off(ini)").Replace(" of 18 ", " of 17 ")])!;
            Require(waiting is { On: 16, Configured: 17 } && waiting.NotStarted.SequenceEqual(["culling partition boost"]), "not started, and one off in the settings");
            // The in-flight key: 4 min off, back on, then off again until the log ends; "stay OFF" (an ini reload) changes nothing.
            var killed = LastFlight.ParseEngine([.. engineFlight, "09:11:00.000 hotkey: engine optimizations OFF", "09:11:00.020 hotkey: switch took 0.4 ms on the worker; 112 code-site writes, other threads held 0.10 ms in total (0.05 ms max, 3 threads, PatchMode 2)",
                "09:11:10.000 " + Features(0, "ShadowRec=off(killswitch) GBufferRec=off(killswitch)").Replace("=on", "=off(killswitch)"), "09:13:00.000 hotkey: engine optimizations stay OFF (the ini reload changed no engine key)",
                "09:15:00.000 hotkey: engine optimizations back ON (ini engine key changed: Model.ShadowInstancing)", "09:20:00.000 hotkey: engine optimizations OFF", "09:22:00.000 " + Features(0, "ShadowRec=off(killswitch) GBufferRec=off(killswitch)").Replace("=on", "=off(killswitch)")])!;
            Require(killed is { On: 18, OffSeconds: 360, OffAtExit: true, Toggles: 2, Seconds: 808 }, "off with the in-flight key");
            // Started off (no hotkey line read), turned on: off from the first features line that says so. Across midnight.
            Require(LastFlight.ParseEngine(["23:59:00.000 " + Features(0, "ShadowRec=off(killswitch) GBufferRec=off(killswitch)").Replace("=on", "=off(killswitch)"), "00:01:00.000 hotkey: engine optimizations ON",
                "00:02:00.000 " + Features(18, "ShadowRec=on GBufferRec=on")]) is { On: 18, OffSeconds: 120, OffAtExit: false, Toggles: 0, Seconds: 180 }, "off from the start, across midnight");
            // No driver command lists (an AMD GPU): the recorders are said once, never as turned off or not started.
            var amd = LastFlight.ParseEngine(["08:00:00.000 env: GPU AMD Radeon RX 7900 XTX (DCS's device, vendor 0x1002), driver 32.0.12011.1036, dedicated 24560 MB, VRAM budget 24000 MB, DCS uses 9000 MB; DriverCommandLists=0 (the recorders do not run); feature level b100; GPU busy from D3DKMT",
                "08:01:00.000 " + Features(16, "ShadowRec=latched GBufferRec=idle(starting)")])!;
            Require(amd is { On: 16, Configured: 18, RecordersUnavailable: true, RecordersEmulated: false, TurnedOff.Count: 0, NotStarted.Count: 0, WarmupSeconds: null }, "recorders unavailable");
            // The opt-in (RecordersEmulatedLists) on: the recorders ran on emulated lists and count as usual.
            const string emulatedGpu = "08:00:00.000 env: GPU AMD Radeon RX 7900 XTX (DCS's device, vendor 0x1002), driver 32.0.12011.1036, dedicated 24560 MB, VRAM budget 24000 MB, DCS uses 9000 MB; DriverCommandLists=0 (recorders on emulated lists); feature level b100; GPU busy from D3DKMT";
            // ReShade around DCS's device (#119): the recorders never start, and the row says why.
            const string proxy = @"08:00:30.000 d3d proxy: DCS's D3D11 device 0000025FAE25C580 is wrapped by G:\Games\DCS World\bin\dxgi.dll (ReShade add-on API, version 6.9.1.2251), found by shadow instancing; split filter left stock";
            var idle = "08:01:00.000 " + Features(13, "ShadowRec=idle(starting) GBufferRec=idle(starting)");
            const string refused = "08:00:31.000 shadow inst: device rejected (its wrapper is not ReShade); no VS objects will be created";
            Require(LastFlight.ParseEngine([proxy, idle]) is { WrappedBy: null }, "a recorder idle for another reason is not ReShade's doing");
            Require(LastFlight.IsModuleLine(refused) && LastFlight.IsModuleLine("08:00:31.000 gbuffer recorder: DCS's device is a wrapper with no d3d11 device known under it; unavailable"), "the refusals are read from the log");
            Require(LastFlight.ParseEngine([proxy, "08:00:31.000 gbuffer recorder: the VREM add-on of ReShade follows the cockpit's G-buffer draws; unavailable", idle]) is { WrappedBy: "ReShade" }, "VREM");
            Require(LastFlight.ParseEngine([proxy, refused, idle]) is { WrappedBy: "ReShade", NotStarted.Count: 2 } wrappedFlight && wrappedFlight.WrapperNote!.StartsWith("ReShade is loaded in DCS", StringComparison.Ordinal), "ReShade named");
            Require(LastFlight.ParseEngine([proxy.Replace(" (ReShade add-on API, version 6.9.1.2251)", "", StringComparison.Ordinal), refused, idle]) is { WrappedBy: "dxgi.dll" }, "another wrapper by its file");
            Require(LastFlight.ParseEngine([idle]) is { WrappedBy: null, WrapperNote: null } && LastFlight.ParseEngine([proxy, refused, "08:07:14.884 DcsQvCull loader started from x", idle]) is { WrappedBy: null }, "no wrapper in this DCS start");
            Require(LastFlight.ParseEngine([emulatedGpu, "08:01:00.000 " + Features(18, "ShadowRec=on GBufferRec=on")]) is { On: 18, Configured: 18, RecordersUnavailable: false, RecordersEmulated: true, NotStarted.Count: 0 }, "recorders on emulated lists: they ran");
            Require(LastFlight.ParseEngine([emulatedGpu, "08:00:01.000 shadow recorder: the D3D11 device lacks what the recorder needs: DriverCommandLists=0 ConstantBufferOffsetting=0 ID3D11DeviceContext1=1 creation flags 0x0 on AMD; unavailable",
                "08:01:00.000 " + Features(16, "ShadowRec=idle(starting) GBufferRec=idle(starting)")]) is { On: 16, RecordersUnavailable: true, RecordersEmulated: false, NotStarted.Count: 0 }, "opt-in on but the device still lacks a capability: unavailable");
            // Older logs and broken lines: no features line, no row; only the last DCS start counts.
            Require(LastFlight.ParseEngine(["08:00:00.000 DcsQvCull loader started from x", "08:00:10.000 perf: fps=80.0 verdict=CPU", "garbage", "features: 18 of 18 configured on; AllocSlabs=on"]) is null, "no features line");
            Require(LastFlight.ParseEngine(["08:00:00.000 " + Features(18, "ShadowRec=latched GBufferRec=on"), "09:00:00.000 DcsQvCull loader started from x", "09:00:10.000 features: 1 of 99999999999 configured on; AllocSlabs=on GBufferRec=latched",
                "09:00:20.000 features: 1 of 1 configured on; AllocSlabs=on BigPages=off(ini)"]) is { On: 1, Configured: 1, TurnedOff.Count: 0 }, "the last DCS start only; malformed counts skipped");
            // Quad Views' eye tracking line: the last DCS start in the session counts; one before it or outside it does not.
            string Q(DateTimeOffset t, string text) => t.ToString("yyyy-MM-dd HH:mm:ss zzz", System.Globalization.CultureInfo.InvariantCulture).Remove(t.ToString("yyyy-MM-dd HH:mm:ss zzz", System.Globalization.CultureInfo.InvariantCulture).Length - 3, 1) + ": " + text;
            Require(LastFlight.ParseEyeTracking([Q(start.AddSeconds(5), "Quad-Views-Foveated layer (v1.1.3) is active"), Q(start.AddSeconds(6), "Eye tracking is not supported")], start, start.AddMinutes(6)) is { Supported: false }, "not supported");
            Require(LastFlight.ParseEyeTracking([Q(start.AddSeconds(5), "Quad-Views-Foveated layer (v1.1.3) is active"), Q(start.AddSeconds(6), "Eye tracking is not supported"),
                Q(start.AddSeconds(90), "Quad-Views-Foveated layer (v1.1.3) is active"), Q(start.AddSeconds(91), "Eye tracking is supported")], start, start.AddMinutes(6)) is { Supported: true }, "the last start counts");
            Require(LastFlight.ParseEyeTracking([Q(start.AddDays(-1), "Eye tracking is not supported"), "garbage"], start, start.AddMinutes(6)) is null, "an older flight's line is not this one");
            // SteamVR says "supported" for every headset. A minute without a gaze and no gaze line at all: none came. A headset put
            // down for a minute after a gaze, another Quad Views build and a widening that is off say nothing.
            string[] quad = [Q(start.AddSeconds(5), "Quad-Views-Foveated layer (v1.1.3) is active"), Q(start.AddSeconds(6), "  Found option 'dcsvr_saccade_widening=1'"), Q(start.AddSeconds(6), "Eye tracking is supported")];
            var noData = Q(start.AddSeconds(75), "No data received from the eye tracker in 60 seconds! Image quality may be degraded."); var stats = Q(start.AddSeconds(40), "DCSVR gaze: 4320 eye-frames, 41 saccades, widened 228 (5.3%)");
            Require(LastFlight.ParseEyeTracking([.. quad, noData], start, start.AddMinutes(6)) is { Supported: true, NoGaze: true }, "no gaze ever came");
            // The deadzone or the glide alone makes the layer write its gaze line too, so its absence counts with the widening off as well.
            foreach (var option in new[] { "dcsvr_gaze_deadzone=0.5", "dcsvr_gaze_glide_ms=40" })
            {
                string[] still = [quad[0], quad[1].Replace("=1'", "=0'"), Q(start.AddSeconds(6), $"  Found option '{option}'"), quad[2], noData];
                Require(LastFlight.ParseEyeTracking(still, start, start.AddMinutes(6)) is { NoGaze: true, GazeCame: false }, option + ": no gaze ever came");
                Require(LastFlight.ParseEyeTracking([.. still, stats], start, start.AddMinutes(6)) is { NoGaze: false, GazeCame: true }, option + ": a gaze came");
                Require(LastFlight.ParseEyeTracking([.. still[..2], still[2].Replace(option, option.Split('=')[0] + "=0"), .. still[3..]], start, start.AddMinutes(6)) is { NoGaze: false, GazeCame: false }, option + " off: the log does not say");
            }
            foreach (var lines in new[] { quad, [.. quad, stats, noData], [quad[0], quad[2], noData], [quad[0], quad[1].Replace("=1'", "=0'"), quad[2], noData] })
                Require(LastFlight.ParseEyeTracking(lines, start, start.AddMinutes(6)) is { Supported: true, NoGaze: false }, "a gaze, or no evidence against it");
            // Read: every source found on disk, matched to the session by time and the DCS PID.
            var flight = Path.Combine(root, "last-flight");
            var dcsLog = Make("last-flight/Saved Games/DCS/Logs/dcs.log", "=== Log opened UTC 2026-10-05 17:37:28\n2026-10-05 17:37:30.358 INFO    APP (Main): Command line: \"DCS.exe\"\n2026-10-05 17:43:12.892 INFO    VISUALIZER (31660): render thread has stopped\n=== Log closed.\n");
            Require(LastFlight.Read(new(Path.Combine(flight, "missing.log"))) is null);
            Make("last-flight/Pimax/runtime/pvr_srv_log_" + L(start.AddMinutes(-8), "yy-MM-dd-HH-mm-ss") + ".txt", string.Join("\n", pimax));
            Make($"last-flight/managed/profiles/pimax-qv/ofxr/ofxr-bridge-flight-{L(start.AddSeconds(29), "yyyyMMdd-HHmmss")}-pid24208.log",
                "seq=1 ms=0.000 tid=27164 phase=I op=logger result=401 dur_us=0 a=128 b=0 c=24208\nseq=230013 ms=306904.592 tid=31660 phase=I op=latency_status result=12 dur_us=0 a=13000 b=31 c=44444\n");
            // OFXR 0046: the segment rotated out at the size cap (.prev, same process in its header) counts too, never as the log itself.
            Make($"last-flight/managed/profiles/pimax-qv/ofxr/ofxr-bridge-flight-{L(start.AddSeconds(29), "yyyyMMdd-HHmmss")}-pid24208.prev.log",
                "seq=1 ms=0.000 tid=27164 phase=I op=logger result=401 dur_us=0 a=128 b=0 c=24208\r\nseq=1200 ms=120000.000 tid=31660 phase=I op=latency_status result=13 dur_us=0 a=13000 b=31 c=44444\r\n");
            {
                var pruneRoot = Path.Combine(root, "ofxr-prune/profiles");
                for (var i = 0; i < 5; i++) Make($"ofxr-prune/profiles/{(i % 2 == 0 ? "a" : "b")}/ofxr/ofxr-bridge-flight-2026101{i}-120000-pid{100 + i}.log", "x");
                Make("ofxr-prune/profiles/a/ofxr/ofxr-bridge-flight-20261010-120000-pid100.prev.log", "x");
                Make("ofxr-prune/profiles/a/ofxr/other.log", "x");
                Require(LastFlight.PruneOfxrLogs(pruneRoot, keep: 3) == 3, "the two oldest logs and the .prev of one");
                var left = Directory.EnumerateFiles(pruneRoot, "*", SearchOption.AllDirectories).Select(Path.GetFileName).Order().ToArray();
                Require(left.SequenceEqual(["ofxr-bridge-flight-20261012-120000-pid102.log", "ofxr-bridge-flight-20261013-120000-pid103.log", "ofxr-bridge-flight-20261014-120000-pid104.log", "other.log"]), string.Join(",", left));
            }
            {
                // Smooth cursor captures: whole processes go, oldest first; the newest process and other files always stay.
                var captureRoot = Path.Combine(root, "capture-prune/profiles");
                var pids = new[] { 300, 100, 200 };
                for (var i = 0; i < pids.Length; i++)
                    foreach (var kind in new[] { "previous.bmp", "current.bmp", "overview.bmp", "info.txt" })
                        for (var n = 1; n <= 2; n++)
                            File.SetLastWriteTimeUtc(Make($"capture-prune/profiles/{(i == 2 ? "b" : "a")}/ofxr/cursor-capture-{pids[i]}-{n}-{kind}", "x"), new DateTime(2026, 10, 10 + i, 12, n, 0, DateTimeKind.Utc));
                Make("capture-prune/profiles/a/ofxr/cursor-capture-notes.txt", "x");
                Make("capture-prune/profiles/a/ofxr/ofxr-bridge-flight-20261010-120000-pid300.log", "x");
                Require(LastFlight.PruneCursorCaptures(captureRoot, keep: 2) == 8, "the oldest process's 8 files");
                var left = Directory.EnumerateFiles(captureRoot, "*", SearchOption.AllDirectories).Select(Path.GetFileName).ToArray();
                Require(left.Length == 18 && !left.Any(f => f!.StartsWith("cursor-capture-300-")) && left.Contains("cursor-capture-notes.txt") && left.Contains("ofxr-bridge-flight-20261010-120000-pid300.log"), string.Join(",", left));
                Require(LastFlight.PruneCursorCaptures(captureRoot, keep: 0) == 8 && Directory.EnumerateFiles(captureRoot, "cursor-capture-200-*", SearchOption.AllDirectories).Count() == 8, "keep 0 still keeps the newest process");
                Require(LastFlight.PruneCursorCaptures(Path.Combine(root, "capture-prune/missing")) == 0);
            }
            {
                // Prepared Sboys tools: a week old and not the newest go, unless the tool is running; previews go after the hour.
                var cache = new ComponentCache(Path.Combine(root, "staging-prune"));
                string Staged(string name, double days) { var d = Path.Combine(cache.DirectoryPath, "staging", name); Make(Path.GetRelativePath(root, Path.Combine(d, "tool.exe")), "x"); Directory.SetCreationTimeUtc(d, DateTime.UtcNow.AddDays(-days)); return d; }
                var oldest = Staged("sboys-old", 30); var open = Staged("sboys-open", 20); var recent = Staged("sboys-recent", 2); var newest = Staged("sboys-newest", 1);
                var preview = Staged("ofxr-preview", 1); var fresh = Staged("cheeky-fresh", 0);
                using (new FileStream(Path.Combine(open, "tool.exe"), FileMode.Open, FileAccess.Read, FileShare.Read)) cache.RemoveStaleStaging(TimeSpan.FromHours(1));
                Require(!Directory.Exists(oldest) && Directory.Exists(open) && Directory.Exists(recent) && Directory.Exists(newest) && !Directory.Exists(preview) && Directory.Exists(fresh), "staging prune");
                cache.RemoveStaleStaging(TimeSpan.FromHours(1), TimeSpan.Zero);
                Require(!Directory.Exists(open) && !Directory.Exists(recent) && Directory.Exists(newest), "the newest prepared tool always stays");
            }
            Require(LastFlight.OfxrPreviousSegment(Path.Combine("x", "ofxr-bridge-flight-20261005-193758-pid24208.log")) ==Path.Combine("x", "ofxr-bridge-flight-20261005-193758-pid24208.prev.log"));
            Require(LastFlight.OfxrHeaderPid("seq=1 ms=0.000 tid=1 phase=I op=logger result=401 dur_us=0 a=256 b=0 c=24208\r\nseq=2 ms=0.1 tid=1 phase=I op=latency_status result=12 dur_us=0 a=1 b=0 c=24208\r\n") == 24208
                && LastFlight.OfxrHeaderPid("seq=1 ms=0.000 tid=1 phase=I op=latency_status result=12 dur_us=0 a=1 b=0 c=24208\nseq=2 ms=0.000 tid=1 phase=I op=logger result=401 dur_us=0 a=256 b=0 c=24208\n") is null
                && LastFlight.OfxrHeaderPid("") is null && LastFlight.OfxrHeaderPid("seq=1 phase=I op=logger result=401 dur_us=0 a=256 b=0 c=99999999999\n") is null, "header record pid");
            Make($"last-flight/managed/profiles/older/ofxr/ofxr-bridge-flight-{L(start.AddDays(-1), "yyyyMMdd-HHmmss")}-pid18932.log", "seq=1 ms=0 tid=1 phase=I op=latency_status result=13 dur_us=0 a=50000 b=0 c=0\n");
            var status = Make("last-flight/boost/status.json", "{\"state\":\"restored\",\"updatedAt\":\"2026-10-05T17:43:18+00:00\",\"dcsPid\":24208,\"changed\":[\"PimaxClient (PID 1): Normal, affinity 0xFC03\"],\"restored\":1,\"errors\":[]}");
            var bin = Path.Combine(flight, "DCSWorld/bin");
            // The prefetch fix's log is DcsQvCullPrefetch.log in the engine optimizations module next to dcs.log's Saved Games
            // folder; the 0.5.4 bin\DcsVrPrefetchFix.log is no longer read.
            Make("last-flight/Saved Games/DCS/Scripts/DcsQvCull/DcsQvCullPrefetch.log", F(start.AddSeconds(256), "calls/s=1000 skipped=50.0% pointers=1 imports=40 lookups=0 faults=0"));
            Make("last-flight/DCSWorld/bin/DcsVrPrefetchFix.log", F(start.AddSeconds(256), "calls/s=1000 skipped=10.0% pointers=1 imports=40 lookups=0 faults=0"));
            Require(LastFlight.PrefetchLog(dcsLog) == Path.GetFullPath(Path.Combine(flight, "Saved Games/DCS/Scripts/DcsQvCull/DcsQvCullPrefetch.log")));
            // Two sessions in the same append-only log: the earlier one failed, the last one ran.
            var cheeky = Make("last-flight/DCSWorld/bin/CheekyFoveatedDLSS/CheekyFoveatedDLSS-Standalone.log", "17:02:11.100 [T1200] Cheeky 0.5.3 Standalone initializing; runtime remains resident until game exit\n"
                + "17:02:12.000 [T1200] DLSS-NR feature creation failed error=-1\n19:37:24.334 [T26404] Cheeky 0.5.3 Standalone initializing; runtime remains resident until game exit\n"
                + "19:37:24.334 [T26404] Interception startup begin\n19:41:40.836 [T31660] DLSS-NR 310.8 feature-18 runtime initialized\n");
            File.SetLastWriteTimeUtc(cheeky, start.AddMinutes(5).UtcDateTime); File.SetLastWriteTimeUtc(dcsLog, start.AddMinutes(6).UtcDateTime);
            var read = LastFlight.Read(new(dcsLog, Path.Combine(flight, "Pimax/runtime"), Path.Combine(flight, "managed/profiles"), status, bin))!;
            Require(read.Closed && read.DcsPid == 24208 && read.Duration == TimeSpan.FromSeconds(344.892) && read.Headset!.Seconds == 2 && read.Framegen is { Seconds2x: 1, Seconds3x: 1 }
                && read.FrameTime!.P50Ms == 13 && read.Dlss5 is { State: "ran", Version: null, Error: null } /* no deployed runtime file: Cheeky's 310.8 contract is not shown as a version */ && read.Boost!.Moved == 1 && read.Prefetch!.SkippedPercent == 50);
            // A Boost status or Cheeky log from another session is not this flight's.
            File.SetLastWriteTimeUtc(cheeky, start.AddDays(-1).UtcDateTime);
            File.WriteAllText(status, "{\"state\":\"restored\",\"updatedAt\":\"2026-10-04T10:00:00+00:00\",\"dcsPid\":1,\"changed\":[],\"restored\":0,\"errors\":[]}");
            var other = LastFlight.Read(new(dcsLog, null, Path.Combine(flight, "managed/profiles"), status, bin))!;
            Require(other.Boost is null && other.Dlss5 is null && other.Headset is null && other.DcsPid == 24208);
            // A .prev segment whose header names another process is not this flight's.
            File.WriteAllText(Path.Combine(flight, $"managed/profiles/pimax-qv/ofxr/ofxr-bridge-flight-{L(start.AddSeconds(29), "yyyyMMdd-HHmmss")}-pid24208.prev.log"),
                "seq=1 ms=0.000 tid=27164 phase=I op=logger result=401 dur_us=0 a=128 b=0 c=1\r\nseq=1200 ms=120000.000 tid=31660 phase=I op=latency_status result=13 dur_us=0 a=13000 b=31 c=44444\r\n");
            Require(LastFlight.Read(new(dcsLog, null, Path.Combine(flight, "managed/profiles"), status, bin))!.Framegen is { Seconds2x: 1, Seconds3x: 0 }, "another process's .prev segment");
            // A long flight: the log is longer than the part that is read, and the cadence record with the Stop generating
            // preference (adaptive_switch 13, written once when cadence turns on) is before it. The summary still names it.
            var longLog = Path.Combine(flight, $"managed/profiles/pimax-qv/ofxr/ofxr-bridge-flight-{L(start.AddSeconds(29), "yyyyMMdd-HHmmss")}-pid24208.log");
            using (var log = new FileStream(longLog, FileMode.Create, FileAccess.Write))
            {
                log.Write(Encoding.UTF8.GetBytes("seq=1 ms=0.000 tid=27164 phase=I op=logger result=401 dur_us=0 a=256 b=0 c=24208\r\nseq=2 ms=5.000 tid=31660 phase=I op=adaptive_switch result=13 dur_us=0 a=0 b=2 c=2\r\n"));
                var filler = Encoding.UTF8.GetBytes(string.Concat(Enumerable.Range(0, 8192).Select(i => $"seq={i + 10} ms=6.000 tid=31660 phase=F op=frame_end result=0 dur_us=11 a=1 b=2 c=3\r\n")));
                for (long written = 0; written < 65L * 1024 * 1024; written += filler.Length) log.Write(filler);
                log.Write(Encoding.UTF8.GetBytes("seq=900000 ms=3600000.000 tid=31660 phase=I op=latency_status result=12 dur_us=0 a=13000 b=31 c=0\r\nseq=900001 ms=3601000.000 tid=31660 phase=I op=latency_status result=11 dur_us=0 a=9000 b=31 c=0\r\n"));
            }
            Require(new FileInfo(longLog).Length > 64L * 1024 * 1024 && LastFlight.Read(new(dcsLog, null, Path.Combine(flight, "managed/profiles"), status, bin))!.Framegen is { Preference: PassThroughPreference.PreferRefresh, Cadence: true, Seconds2x: 1, Seconds1x: 1 },
                "the preference of a flight whose log is longer than the part read");
            File.Delete(longLog);
        });
        Test("Last flight: a crash that DCS's own handler caught is not a normal close, though it ends the log with \"Log closed\"", () =>
        {
            // The end of a real crash log: the crash itself stands about 70 KB earlier, before the list of modules.
            const string head = "=== Log opened UTC 2026-12-19 18:00:05\n";
            const string tail = "2026-12-19 18:16:05.916 INFO    APP (13888): try to write track file\n2026-12-19 18:16:05.987 INFO    APP (13888): Removed dcs.20261219-181605.crash\n"
                + "2026-12-19 18:18:39.877 INFO    APP (13888): failed to open 'voice_chat.log' for reading\n=== Log closed.\n";
            var written = new DateTimeOffset(2026, 12, 19, 18, 18, 40, TimeSpan.Zero);
            Require(LastFlight.ParseDcsSession(head, tail, written) is { Closed: false, Crashed: true }, "a crash");
            Require(LastFlight.ParseDcsSession(head, tail[(tail.IndexOf('\n') + 1)..], written) is { Closed: true, Crashed: false }, "the same end without the crash handler's line");
            // Read: frame generation's own log closing on the way out does not turn it back.
            var folder = Path.Combine(root, "last-flight-crash"); var log = Path.Combine(folder, "Saved Games/DCS/Logs/dcs.log");
            AtomicFile.WriteText(log, head + tail);
            var ofxr = Path.Combine(folder, "managed/profiles/p/ofxr/ofxr-bridge-flight-" + written.AddMinutes(-18).ToLocalTime().ToString("yyyyMMdd-HHmmss", System.Globalization.CultureInfo.InvariantCulture) + "-pid13888.log");
            AtomicFile.WriteText(ofxr, "seq=1 ms=0.758 tid=1 phase=I op=logger result=401 dur_us=0 a=256 b=0 c=34896\nseq=2 ms=900000 tid=1 phase=I op=logger result=0 dur_us=0 a=0 b=0 c=0\n");
            File.SetLastWriteTimeUtc(ofxr, written.UtcDateTime);
            Require(LastFlight.Read(new(log, null, Path.Combine(folder, "managed/profiles"))) is { Closed: false, DcsPid: 13888 }, "with a closed frame generation log");
        });
        Test("A flight log's earlier part gives only the records asked for, each once, around the start of the part read", () =>
        {
            static bool Keep(string l) => l.Contains("op=adaptive_switch ", StringComparison.Ordinal) || l.Contains("op=latency_status ", StringComparison.Ordinal);
            const string Needle = "op=adaptive_switch result=13 ";
            string Line(int seq, string op, int result, string c = "0") => $"seq={seq} ms={seq}.000 tid=1 phase=I op={op} result={result} dur_us=0 a=0 b=2 c={c}";
            var cadence = Line(2, "adaptive_switch", 13, "2"); var early = Line(3, "latency_status", 12); var other = Line(4, "adaptive_switch", 9);
            var late = Line(900, "latency_status", 13); var again = Line(901, "adaptive_switch", 13, "1");
            string Padding(int bytes) => string.Concat(Enumerable.Repeat("seq=5 ms=5.000 tid=1 phase=F op=frame_end result=0 dur_us=1 a=1 b=2 c=3\r\n", bytes / 70 + 1));
            var tail = late + "\r\n" + again + "\r\n";
            var path = Make("ofxr-earlier/long.log", Line(1, "logger", 401) + "\r\n" + cadence + "\r\n" + early + "\r\n" + other + "\r\n" + Padding(3 << 20) + tail);
            // The whole file fits: every kept line, in order, as before.
            Require(LastFlight.ReadLines(path, long.MaxValue, Keep, Needle).SequenceEqual([cadence, early, other, late, again]), "whole file");
            // Only the end fits: the cadence record of the earlier part comes first, and nothing else of that part (its
            // once-a-second lines are not what is missing, and reading them all is what the limit avoids).
            Require(LastFlight.ReadLines(path, tail.Length + 30, Keep, Needle).SequenceEqual([cadence, late, again]), "the record before the part read");
            Require(LastFlight.ReadLines(path, tail.Length + 30, Keep).SequenceEqual([late, again]), "without the text, the part read alone");
            Require(LastFlight.ParseOfxr(LastFlight.ReadLines(path, tail.Length + 30, Keep, Needle)[..2])!.Share is { Preference: PassThroughPreference.PreferRefresh, Cadence: true }, "the earlier record names the preference");
            // The part read begins inside the record, at its first byte, in its line end or right after it: it is given once, whole.
            var straddle = Make("ofxr-earlier/straddle.log", Padding(2 << 20) + cadence + "\r\n" + tail);
            foreach (var back in new[] { 1, 2, 3, 10, cadence.Length / 2, cadence.Length + 1, cadence.Length + 2, cadence.Length + 3, cadence.Length + 40 })
                Require(LastFlight.ReadLines(straddle, tail.Length + back, Keep, Needle).SequenceEqual([cadence, late, again]), "cut " + back + " bytes before the tail");
            // The line the part read begins in is read whole too, where the limit alone leaves it out.
            Require(LastFlight.ReadLines(straddle, tail.Length, Keep, Needle).SequenceEqual([cadence, late, again]) && LastFlight.ReadLines(straddle, tail.Length - 5, Keep, Needle).SequenceEqual([cadence, late, again])
                && LastFlight.ReadLines(straddle, tail.Length - 5, Keep).SequenceEqual([again]), "cut at and inside the tail's first line");
            // The file's first line (no line end before it), LF line ends, and a later record of the same flight, which wins.
            var first = Make("ofxr-earlier/first.log", cadence + "\n" + Padding(2 << 20).Replace("\r\n", "\n") + tail);
            Require(LastFlight.ReadLines(first, tail.Length + 30, Keep, Needle).SequenceEqual([cadence, late, again]), "the file's first line, LF line ends");
            Require(LastFlight.ParseOfxr(LastFlight.ReadLines(first, tail.Length + 30, Keep, Needle))!.Share is { Preference: PassThroughPreference.Balanced, Cadence: true }, "a later record of the flight wins");
            // A line longer than any record (not a log line at all) is passed over, and the records after it are still found.
            var garbage = Make("ofxr-earlier/garbage.log", new string('x', 3 << 20) + Needle + new string('y', 100) + "\r\n" + cadence + "\r\n" + Padding(1 << 20) + tail);
            Require(LastFlight.ReadLines(garbage, tail.Length + 30, Keep, Needle).SequenceEqual([cadence, late, again]), "an overlong line");
        });
        Test("Configured vs ran: the applied profile against the logs of the last DCS start (Quad Views bypassed, Launch DCS, engine, audio)", () =>
        {
            // Quad Views' own log: the last instance counts.
            var bypassed = Diagnostics.ParseQuadViewsLog(["Application: DCS World (DCS.exe)", "Using OpenXR runtime: Pimax 1.0.0", "Application: DCS World (DCS.exe)", "XR_APILAYER_MBUCCHIA_quad_views_foveated layer will be bypassed"]);
            var ran = Diagnostics.ParseQuadViewsLog(["Application: DCS World (DCS.exe)", "Using OpenXR runtime: PimaxXR 1.2.3", "Using OpenXR system: Pimax Crystal", "Eye tracking is supported"]);
            Require(bypassed.State == "bypassed" && ran is { State: "ran", Runtime: "PimaxXR 1.2.3", EyeTracking: true } && Diagnostics.ReadQuadViewsLog(Path.Combine(root, "no-such.log")).State == "no-log", bypassed + " / " + ran);
            // Another OpenXR game started after DCS (a layer registered in Windows logs every game): DCS's block still counts,
            // and nothing of the other game's block is read into it. A log of another game only is no DCS start.
            var afterOther = Diagnostics.ParseQuadViewsLog(["Application: DCS World (DCS.exe)", "Using OpenXR runtime: PimaxXR 1.2.3", "Eye tracking is supported",
                "Application: Other Sim (OtherSim.exe)", "Using OpenXR runtime: SteamVR/OpenXR", "Eye tracking is not supported", "XR_APILAYER_MBUCCHIA_quad_views_foveated layer will be bypassed"]);
            var noGaze = Diagnostics.ParseQuadViewsLog(["Application: DCS World (DCS.exe)", "Using OpenXR runtime: SteamVR/OpenXR 2.19.1", "  Found option 'dcsvr_saccade_widening=1'", "Eye tracking is supported", "No data received from the eye tracker in 60 seconds!"]);
            Require(noGaze is { State: "ran", EyeTracking: true, NoGaze: true } && ran is { NoGaze: false }, "eye tracking on offer, but no gaze came");
            var otherOnly = Diagnostics.ParseQuadViewsLog(["Application: Other Sim (OtherSim.exe)", "Using OpenXR runtime: SteamVR/OpenXR"]);
            Require(afterOther is { State: "ran", Application: "DCS World (DCS.exe)", Runtime: "PimaxXR 1.2.3", EyeTracking: true } && otherOnly is { State: "other-app", Application: "Other Sim (OtherSim.exe)", Runtime: null }, afterOther + " / " + otherOnly);
            var otherRow = Diagnostics.ConfiguredVsRan(new VrProfile { QuadViews = QuadProvider.QuadViewsFoveated }, null, null, null, otherOnly, null).Single(r => r.Part == "Quad Views");
            Require(otherRow.Mismatch && otherRow.Ran.Contains("no DCS start") && otherRow.Ran.Contains("Other Sim"), otherRow.Ran);
            // Launch DCS: app.log's line from 5 min before to 2 min after the session start, in local time.
            var zone = TimeZoneInfo.CreateCustomTimeZone("test+1", TimeSpan.FromHours(1), "test+1", "test+1");
            var start = new DateTimeOffset(2026, 11, 29, 9, 0, 30, TimeSpan.Zero);
            var launchLine = "2026-11-29 10:00:00.000 0.7.2-preview DCS launch: Pimax Play 2.0.5";
            Require(Diagnostics.ParseLastLaunch([launchLine], start, zone) is { State: "launch-dcs" } && Diagnostics.ParseLastLaunch([launchLine], start.AddHours(1), zone) is { State: "other", LaunchedAt: not null }
                && Diagnostics.ParseLastLaunch([launchLine], null, zone).State == "no-session" && Diagnostics.ParseLastLaunch(["2026-11-29 10:00:00.000 0.7.2-preview other line"], start, zone).State == "other", "Launch DCS evidence");
            var stateRoot = Path.Combine(root, "ran-state"); Directory.CreateDirectory(stateRoot);
            File.WriteAllText(Path.Combine(stateRoot, "app.log.old"), $"{start.ToLocalTime():yyyy-MM-dd HH:mm:ss.fff} 0.7.2-preview DCS launch: Pimax\n");
            Require(Diagnostics.ReadLaunchEvidence(stateRoot, start).State == "launch-dcs", "app.log.old is read too");
            // The table: Quad Views on but bypassed, engine on with 15 of 17, 3D audio on but off in flight, no profile rows.
            var profile = ProfilePresets.All[1] with { QuadViews = QuadProvider.QuadViewsFoveated, QuadViewsLayerDirectory = null, EngineOptimizations = true, BinauralAudio = true, FrameGen = FrameGeneration.Off, NeuralRendering = false, FoveatedDlss = false, Desktop = false };
            var flight = new FlightSummary(start, start.AddMinutes(30), true, 1, null, null, null, null, null, null,
                Engine: new EngineFlight(15, 17, ["Shadow recorder"], [], false, 0, 1800, false, 0, null, false), Audio: new AudioStatus("off", "Off: no HRTF set."));
            var rows = Diagnostics.ConfiguredVsRan(profile, flight, null, null, bypassed, new LaunchEvidence("other", null, start));
            RanRow Row(string part) => rows.Single(r => r.Part == part);
            Require(Row("Quad Views") is { Configured: "bundled Quad Views", Mismatch: true } q && q.Ran.Contains("layer will be bypassed"), Row("Quad Views").ToString());
            Require(Row("Engine Optimizations") is { Configured: "on", Mismatch: false } e && e.Ran.StartsWith("15 of 17 on; turned off for safety: Shadow recorder", StringComparison.Ordinal), Row("Engine Optimizations").ToString());
            Require(Row("3D audio") is { Configured: "on", Mismatch: true } && Row("DCS start") is { Mismatch: true } s && s.Ran.StartsWith("not with Launch DCS", StringComparison.Ordinal), Row("DCS start").ToString());
            Require(Row("Frame generation (OFXR)") is { Configured: "off", Mismatch: false } && Row("DLSS 5 / Foveated SR (Cheeky)") is { Configured: "off", Mismatch: false }, "off and not running agree");
            // GitHub #80: without its log nobody can say whether frame generation ran. The log switched off is no mismatch; a log
            // that should be there and is not still is one.
            RanRow Framegen(bool log) => Diagnostics.ConfiguredVsRan(profile with { FrameGen = FrameGeneration.Nvidia, DiagnosticRecorder = log }, flight, null, null, bypassed, new LaunchEvidence("launch-dcs", start, start)).Single(r => r.Part == "Frame generation (OFXR)");
            Require(Framegen(false) is { Mismatch: false, Ran: "not known: the frame generation log is off" } && Framegen(true) is { Mismatch: true, Ran: "no OFXR flight log for this session" }, $"{Framegen(false)} / {Framegen(true)}");
            // GitHub #65: Quad Views off in the profile and the pilot's own install wrote its log for this DCS start: named as theirs,
            // not a mismatch. An older log (their install turned off for this start) is shown as it is.
            var ownRan = ran with { LogTime = start.LocalDateTime.AddSeconds(20) };
            var own = Diagnostics.ConfiguredVsRan(profile with { QuadViews = QuadProvider.None }, flight, null, null, ownRan, new LaunchEvidence("launch-dcs", start, start)).Single(r => r.Part == "Quad Views");
            var stale = Diagnostics.ConfiguredVsRan(profile with { QuadViews = QuadProvider.None }, flight, null, null, ran with { LogTime = start.LocalDateTime.AddDays(-1) }, new LaunchEvidence("launch-dcs", start, start)).Single(r => r.Part == "Quad Views");
            Require(own is { Configured: "off", Mismatch: false } && own.Ran.StartsWith("your own Quad Views: ran on PimaxXR 1.2.3", StringComparison.Ordinal), own.ToString());
            Require(stale is { Configured: "off", Mismatch: false } && stale.Ran.StartsWith("ran on PimaxXR", StringComparison.Ordinal), stale.ToString());
            // GitHub #90: the headset panel's row says whether DCS had its layer, from the list dcs.log keeps; the panel alone writes no log.
            var panelProfile = profile with { HeadsetPanel = true, DiagnosticOverlayAtStart = true };
            RanRow Panel(VrProfile p, bool? layer) => Diagnostics.ConfiguredVsRan(p, flight, null, null, bypassed, new LaunchEvidence("other", null, start), panelLayer: layer).Single(r => r.Part == "Headset panel");
            Require(Panel(panelProfile, false) is { Configured: "on, key Alt+Shift+F12, shown at start", Mismatch: true, Ran: "not loaded: DCS had no panel layer (OFXR) at this start" }, Panel(panelProfile, false).ToString());
            Require(Panel(panelProfile, true) is { Mismatch: false, Ran: "its layer (OFXR) was loaded" } && Panel(panelProfile, null) is { Mismatch: false, Ran: "no OpenXR layer list in dcs.log" }, "loaded, or not known");
            Require(Panel(panelProfile with { DiagnosticOverlayKey = "joy:044F:0402:5", DiagnosticOverlayAtStart = false }, true).Configured == "on, key Joystick button 5" && Panel(panelProfile with { DiagnosticOverlayKey = "Off" }, true).Configured == "on, no key, shown at start", "its key and start");
            Require(Row("Headset panel") is { Configured: "off", Mismatch: false } && Panel(profile, false) is { Configured: "off", Mismatch: false }, "off is no mismatch");
            var panelLog = Path.Combine(root, "panel-dcs.log");
            bool? Listed(params string[] lines) { File.WriteAllLines(panelLog, ["=== Log opened UTC 2026-12-24 18:00:00", .. lines]); return Diagnostics.PanelLayerListed(panelLog); }
            Require(Listed("x OpenXR: Available Layers: (1)", "x OpenXR:   Name=XR_APILAYER_XRFrameBridge_diagnostic SpecVersion=1.0.0") == true && Listed("x OpenXR: Available Layers: (1)", "x OpenXR:   Name=XR_APILAYER_OTHER_tool SpecVersion=1.0.0") == false
                && Listed("x DCS on the monitor") is null && Diagnostics.PanelLayerListed(Path.Combine(root, "no-such-dcs.log")) is null, "the layer list in dcs.log");
            var none = Diagnostics.ConfiguredVsRan(null, null, null, null, null, null);
            Require(none.Count == rows.Count && none.All(r => !r.Mismatch) && none.Single(r => r.Part == "Pupil shift").Configured == "no profile applied", "without a profile nothing is a mismatch");
            // GitHub #72: the files Launch DCS installed came from an earlier version (updated, DCS started another way): named.
            var older = Diagnostics.ConfiguredVsRan(profile, flight, null, null, bypassed, new LaunchEvidence("other", null, start), "0.7.5-preview").SingleOrDefault(r => r.Part == "Installed files");
            Require(older is { Mismatch: true } && older.Ran == "installed by DCS Control 0.7.5-preview" && older.Configured.Contains(ProductInfo.Version, StringComparison.Ordinal), older?.ToString() ?? "no Installed files row");
            Require(!rows.Any(r => r.Part == "Installed files") && !Diagnostics.ConfiguredVsRan(profile, flight, null, null, bypassed, null, ProductInfo.Version).Any(r => r.Part == "Installed files")
                && !Diagnostics.ConfiguredVsRan(null, null, null, null, null, null, "0.7.5-preview").Any(r => r.Part == "Installed files"), "no row for this version, an unknown one or no profile");
            // The page and its Copy button say the same in plain words; the report ZIP keeps the rows above.
            var pupilOff = new PupilShiftStatus("not-installed", "Launch DCS installs it with a profile that uses it.", false, null, null, null, null, null, 0, 0, 0, null, null, []);
            var shown = Diagnostics.ConfiguredVsRan(profile, flight, null, pupilOff, bypassed, new LaunchEvidence("other", null, start)).Concat(none).Select(r => r.Shown()).ToList();
            Require(shown.All(r => !System.Text.RegularExpressions.Regex.IsMatch(r.Part + r.Configured + r.Ran, @"\.log|OFXR|Cheeky|not-installed|no-gaze|module log|bypassed") && char.IsUpper(r.Configured[0]) && !char.IsLower(r.Ran[0])), string.Join(" | ", shown));
            Require(shown.First(r => r.Part == "Pupil shift").Ran == "Not installed" && shown.First(r => r.Part == "Quad Views").Ran == "Not used: DCS did not ask for Quad Views" && shown.First(r => r.Part == "Frame generation").Ran == "No log from this flight"
                && shown.First(r => r.Part == "Engine Optimizations").Ran == "15 of 17 parts on; turned off for safety: Shadow recorder", string.Join(" | ", shown));
            var text = Diagnostics.FormatRanTable(rows);
            Require(text.Split('\n').Any(l => l.StartsWith("!! Quad Views", StringComparison.Ordinal)) && text.Split('\n').Any(l => l.StartsWith("   Engine Optimizations", StringComparison.Ordinal)), text);
        });
        Test("Configured vs ran: a Quad Views or pupil shift log from before this DCS start says nothing about it", () =>
        {
            // DCS started from Steam after an earlier flight with Launch DCS: the layers were not loaded, their logs stayed.
            var start = new DateTimeOffset(2026, 12, 16, 15, 44, 0, TimeSpan.Zero);
            var profile = ProfilePresets.All[1] with { QuadViews = QuadProvider.QuadViewsFoveated, QuadViewsLayerDirectory = null, PupilShift = true, DepthBoost = true, Desktop = false };
            Require(profile.ForLaunch() is { UsesPupilShift: true, UsesDepthBoost: true }, "the profile has all three");
            var flight = new FlightSummary(start, start.AddMinutes(30), true, 1, null, null, null, null, null, null);
            RanRow[] Rows(DateTime written) => [.. Diagnostics.ConfiguredVsRan(profile, flight, null,
                new PupilShiftStatus("working", "Worked.", false, "PupilShift.log", written, null, null, null, 1, 60, 60, null, null, [], new("working", "Worked.", null, 1.2, 60, 0, 0, 60, null)),
                new QuadViewsRun("ran", "DCS World (DCS.exe)", "Pimax OpenXR 0.1.0", true, written), new LaunchEvidence("other", null, start)).Where(r => r.Part is "Quad Views" or "Pupil shift" or "Depth boost")];
            var old = Rows(start.LocalDateTime.AddHours(-12)); var now = Rows(start.LocalDateTime.AddMinutes(20));
            Require(old.Length == 3 && old.All(r => r.Mismatch && r.Ran.Contains("from this DCS start", StringComparison.Ordinal) && r.Shown().Ran == "No log from this flight"), string.Join(" | ", old.Select(r => r + " " + r.Shown())));
            Require(now.All(r => !r.Mismatch) && now[0].Ran.StartsWith("ran on Pimax OpenXR", StringComparison.Ordinal) && now[1].Ran.StartsWith("working", StringComparison.Ordinal) && now[2].Ran.StartsWith("working", StringComparison.Ordinal), string.Join(" | ", now.Select(r => r.ToString())));
        });
        Test("Last flight reads the module's DLSS summary lines; Configured vs ran has a DLSS improvements row", () =>
        {
            const string S = "dlss repair: summary (mission change): ";
            const string Parts = " lightinj=0 vapourdraws=0 vapourdepth=0 glassdraws=0";
            var lines = new[]
            {
                "08:00:00.000 DcsQvCull loader started from x", "08:01:00.000 " + S + "edge trails on, light motion on, wing vapour off, cockpit glass off; applied=9 skipped=0 injected=9 masks=9/0 inplace=9 copy=0 toned=0 tonemissed=0 attached=0 unknown=0 world=0 freed=0 faults=0 lightinj=9 vapourdraws=0 vapourdepth=0 glassdraws=0",
                "09:00:00.000 DcsQvCull loader started from x",
                "09:01:00.000 " + S + "edge trails idle, light motion idle, wing vapour idle, cockpit glass off; applied=0 skipped=0 injected=0 masks=0/0 inplace=0 copy=0 toned=0 tonemissed=0 attached=0 unknown=0 world=0 freed=2 faults=0" + Parts,
                "09:20:00.000 dlss repair: summary (payload stop): edge trails on, light motion on, wing vapour idle, cockpit glass off; applied=1200 skipped=3 injected=1100 masks=1000/100 inplace=1200 copy=0 toned=400 tonemissed=5 attached=10 unknown=2 world=50 freed=0 faults=1 lastfault=0xC0000005 lightinj=40 vapourdraws=0 vapourdepth=0 glassdraws=0; injection off: a fault in the injection pass (exception 0xC0000005)",
                "garbage", "09:21:00.000 dlss repair: summary (broken): edge trails maybe",
            };
            var dr = LastFlight.ParseDlssRepair(lines);
            Require(dr is { Repaired: 1200, Skipped: 3, Injected: 1100, Toned: 400, ToneMissed: 5, FaultCount: 1, Summaries: 2, Created: 0 }
                && dr.Worked.SequenceEqual(["edge trails", "light motion"]) && dr.Idle.SequenceEqual(["wing vapour"])
                && dr.Faults == "injection off: a fault in the injection pass (exception 0xC0000005)", dr?.ToString() ?? "null");
            Require(LastFlight.ParseDlssRepair(["08:00:00.000 DcsQvCull loader started from x", "08:01:00.000 perf: fps=80.0 verdict=CPU"]) is null, "no summary, no record");
            // Each part by its own counter, the tokens read wherever they are (any extra token ignored); a part "on" without its
            // counter above 0 did not work.
            var moved = LastFlight.ParseDlssRepair(["08:01:00.000 " + S + "glassdraws=7 edge trails on, lightinj=3 light motion on, wing vapour on, cockpit glass on; applied=5 vapourdepth=0 skipped=0 injected=5 future=9 faults=0 note vapourdraws=0"]);
            Require(moved is not null && moved.Worked.SequenceEqual(["edge trails", "light motion", "cockpit glass"]) && moved.Idle.SequenceEqual(["wing vapour"]) && moved.Faults == "note", moved?.ToString() ?? "null");
            var noCounters = LastFlight.ParseDlssRepair(["08:01:00.000 " + S + "edge trails on, light motion on, wing vapour on, cockpit glass on; applied=5 injected=5 faults=0"]);
            Require(noCounters is not null && noCounters.Worked.SequenceEqual(["edge trails"]) && noCounters.Idle.SequenceEqual(["light motion", "wing vapour", "cockpit glass"]), noCounters?.ToString() ?? "null");
            // Light motion with its own counter at 0: not worked; counters after the faults text are not part of it.
            var faultedNew = LastFlight.ParseDlssRepair(["08:01:00.000 " + S + "edge trails off, light motion on, wing vapour on, cockpit glass off; applied=0 injected=4 faults=1 lastfault=0x1; injection off: why lightinj=0 vapourdraws=0 vapourdepth=2 glassdraws=0"]);
            Require(faultedNew is not null && faultedNew.Worked.SequenceEqual(["wing vapour"]) && faultedNew.Idle.SequenceEqual(["light motion"]) && faultedNew.Faults == "injection off: why", faultedNew?.ToString() ?? "null");
            // Auto exposure: the creation lines' flags (64 = auto exposure), forced by the module or set by DCS.
            var created = LastFlight.ParseDlssRepair(["09:00:00.000 DcsQvCull loader started from x",
                "09:00:10.000 dlss views: create #1 periphery 1000x1000->2000x2000: unchanged, ok (DCS hint J); none; result 0x1; create flags 0x49 (auto exposure forced)",
                "09:00:10.000 dlss views: create #2 focus 1000x1000->2000x2000: unchanged, ok (DCS hint J); none; result 0x1; create flags 0x9"]);
            Require(created is { Summaries: 0, Created: 2, CreatedWithAutoExposure: 1 }, created?.ToString() ?? "null");
            var start = new DateTimeOffset(2026, 12, 1, 9, 0, 0, TimeSpan.Zero);
            var profile = ProfilePresets.All[1] with { EngineOptimizations = true, DlssImprovements = true, Desktop = false, DlssEdgeRepairEffects = true, DlssEdgeRepairGlass = true, DlssAutoExposure = false };
            var engine = new EngineFlight(17, 17, [], [], false, 0, 1800, false, 0, null, false);
            RanRow Row(VrProfile p, DlssRepairFlight? d) => Diagnostics.ConfiguredVsRan(p, new FlightSummary(start, start.AddMinutes(30), true, 1, null, null, null, null, null, null,
                Engine: engine, DlssRepair: d), null, null, null, null).Single(r => r.Part == "DLSS improvements");
            RanRow DlssRow(DlssRepairFlight? d) => Row(profile, d);
            var ok = DlssRow(new(["edge trails", "light motion", "wing vapour", "cockpit glass"], [], 500, 0, 480, 0, 0, 0, null, 1));
            Require(ok is { Configured: "Canopy frame and aircraft trails, Light and afterburner trails, Wing vapour trails, Cockpit glass trails", Mismatch: false }
                && ok.Ran.StartsWith("worked: Canopy frame and aircraft trails, Light and afterburner trails, Wing vapour trails, Cockpit glass trails;", StringComparison.Ordinal)
                && ok.Ran.Contains("500 repairs") && !ok.Ran.Contains("auto exposure"), ok.ToString());
            // Auto exposure: listed as configured (the page's label, after the parts that work in flight); Ran from the creation lines.
            var withExposure = Row(profile with { DlssAutoExposure = true }, new(["edge trails"], [], 5, 0, 0, 0, 0, 0, null, 1, 4, 4));
            Require(withExposure.Configured.EndsWith("Cockpit glass trails, DLSS auto exposure", StringComparison.Ordinal) && withExposure.Ran.StartsWith("worked: Canopy frame and aircraft trails", StringComparison.Ordinal)
                && withExposure.Ran.EndsWith("; DLSS auto exposure: on", StringComparison.Ordinal) && !withExposure.Mismatch, withExposure.ToString());
            var exposureOnly = profile with { DlssAutoExposure = true, DlssEdgeRepair = false, DlssLightMotion = false, DlssEdgeRepairEffects = false, DlssEdgeRepairGlass = false };
            var notChecked = Row(exposureOnly, null);
            Require(notChecked is { Configured: "DLSS auto exposure", Ran: "DLSS auto exposure: not checked", Mismatch: false }, notChecked.ToString());
            var some = Row(exposureOnly, created);
            Require(some is { Ran: "DLSS auto exposure: on in 1 of 2 DLSS creations", Mismatch: false }, some.ToString());
            var notApplied = Row(exposureOnly, new([], [], 0, 0, 0, 0, 0, 0, null, 0, 2, 0));
            Require(notApplied is { Ran: "DLSS auto exposure: not applied", Mismatch: true }, notApplied.ToString());
            Require(DlssRow(null) is { Mismatch: true } missing && missing.Ran == "no DLSS summary in the module log", "configured, no summary: a mismatch");
            Require(DlssRow(created) is { Mismatch: true } onlyCreated && onlyCreated.Ran == "no DLSS summary in the module log", "creation lines only: no summary");
            var faulted = DlssRow(dr);
            Require(faulted.Mismatch && faulted.Ran.Contains("400 in DLSS 5 tones, 5 left to DLSS 5") && faulted.Ran.Contains("; on, idle: Wing vapour trails;")
                && faulted.Ran.EndsWith("injection off: a fault in the injection pass (exception 0xC0000005)", StringComparison.Ordinal), faulted.Ran);
            var idle = DlssRow(new([], ["edge trails"], 0, 0, 0, 0, 0, 0, null, 1));
            Require(idle is { Mismatch: true } && idle.Ran.StartsWith("nothing worked; on, idle: Canopy frame and aircraft trails", StringComparison.Ordinal), idle.Ran);
            var offRow = Diagnostics.ConfiguredVsRan(profile with { DlssImprovements = false }, null, null, null, null, null).Single(r => r.Part == "DLSS improvements");
            Require(offRow is { Configured: "off", Mismatch: false }, offRow.ToString());
        });
        Test("Configured vs ran: settings applied after the flight are named, and none of them counts as not having run", () =>
        {
            var start = new DateTimeOffset(2026, 12, 1, 10, 0, 0, TimeSpan.Zero);
            var profile = ProfilePresets.All[1] with { QuadViews = QuadProvider.QuadViewsFoveated, QuadViewsLayerDirectory = null, FrameGen = FrameGeneration.Nvidia, DiagnosticRecorder = true, NeuralRendering = true, HeadsetPanel = true, Desktop = false };
            var flight = new FlightSummary(start, start.AddMinutes(30), true, 1, null, null, null, null, null, null);
            IReadOnlyList<RanRow> Rows(DateTimeOffset? appliedAt, string? installed = null) => Diagnostics.ConfiguredVsRan(profile, flight, null, null, new QuadViewsRun("no-log", null, null, null, null), new LaunchEvidence("launch-dcs", start, start), installed, panelLayer: false, appliedAt: appliedAt);
            var before = Rows(start.AddMinutes(-1)); var after = Rows(start.AddMinutes(40));
            Require(before.Where(r => r.Mismatch).Select(r => r.Part).ToArray() is var marked && new[] { "Quad Views", "Frame generation (OFXR)", "Headset panel", "DLSS 5 / Foveated SR (Cheeky)" }.All(marked.Contains), "applied before: " + string.Join(", ", marked));
            Require(before.SequenceEqual(Rows(null)) && !before.Any(r => r.Part == "Settings"), "without the time, or applied before, the rows as they were");
            Require(after.All(r => !r.Mismatch) && after[0].Part == "Settings" && after[0].Configured.Contains("after this DCS start", StringComparison.Ordinal) && after.Skip(1).Select(r => (r.Part, r.Configured, r.Ran)).SequenceEqual(before.Select(r => (r.Part, r.Configured, r.Ran))), "applied after: " + string.Join(" | ", after));
            Require(Rows(start.AddMinutes(40), "0.7.5-preview").Single(r => r.Mismatch).Part == "Installed files", "an older version's files are still named");
            Require(SourceOf("DcsVr.App", "WebBridge").Contains("Diagnostics.PanelLayerListed(sources.DcsLog), applied?.Journal.CreatedAt)", StringComparison.Ordinal), "the page and the package give the time");
        });
        Test("Configured vs ran after Launch in 2D: the VR layers were not expected to run, nothing else changes", () =>
        {
            var zone = TimeZoneInfo.CreateCustomTimeZone("test+1", TimeSpan.FromHours(1), "test+1", "test+1");
            var start = new DateTimeOffset(2026, 11, 29, 9, 0, 30, TimeSpan.Zero);
            var line2d = "2026-11-29 10:00:00.000 0.7.3-preview DCS launch: " + Diagnostics.LaunchIn2DNote;
            var vrLine = "2026-11-29 09:58:00.000 0.7.3-preview DCS launch: Pimax Play 2.0.5";
            Require(Diagnostics.ParseLastLaunch([vrLine, line2d + "\r"], start, zone) is { State: "launch-dcs", In2D: true }, "the newest launch line is the 2D one");
            Require(Diagnostics.ParseLastLaunch([line2d, vrLine.Replace("09:58", "10:01")], start, zone) is { State: "launch-dcs", In2D: false }, "a VR launch after it wins");
            Require(Diagnostics.ParseLastLaunch([vrLine], start, zone) is { In2D: false } && Diagnostics.ParseLastLaunch([line2d], null, zone) is { State: "no-session", In2D: true }, "VR lines are not 2D");
            var stateRoot = Path.Combine(root, "ran-2d-state"); Directory.CreateDirectory(stateRoot);
            File.WriteAllText(Path.Combine(stateRoot, "app.log"), $"{start.ToLocalTime():yyyy-MM-dd HH:mm:ss.fff} 0.7.3-preview DCS launch: {Diagnostics.LaunchIn2DNote}\n");
            Require(Diagnostics.ReadLaunchEvidence(stateRoot, start) is { State: "launch-dcs", In2D: true }, "read from app.log");
            // Every VR layer on and, in its (older) logs, not running: after a VR launch all mismatches, after Launch in 2D none.
            var profile = ProfilePresets.All[1] with { QuadViews = QuadProvider.QuadViewsFoveated, QuadViewsLayerDirectory = null, EngineOptimizations = true, BinauralAudio = true, FrameGen = FrameGeneration.Nvidia, NeuralRendering = false, FoveatedDlss = false, Desktop = false };
            var flight = new FlightSummary(start, start.AddMinutes(30), true, 1, null, null, null, null, null, null,
                Engine: new EngineFlight(0, 17, [], [], false, 0, 1800, false, 0, null, false), Audio: new AudioStatus("off", "Off: no HRTF set."));
            var bypassed = Diagnostics.ParseQuadViewsLog(["Application: DCS World (DCS.exe)", "XR_APILAYER_MBUCCHIA_quad_views_foveated layer will be bypassed"]);
            string[] vrParts = ["Quad Views", "Pupil shift", "Depth boost", "Frame generation (OFXR)", "DLSS 5 / Foveated SR (Cheeky)"];
            var vr = Diagnostics.ConfiguredVsRan(profile, flight, null, null, bypassed, new LaunchEvidence("launch-dcs", start, start));
            var flat = Diagnostics.ConfiguredVsRan(profile, flight, null, null, bypassed, new LaunchEvidence("launch-dcs", start, start, In2D: true));
            RanRow Row(IReadOnlyList<RanRow> rows, string part) => rows.Single(r => r.Part == part);
            Require(Row(vr, "Quad Views").Mismatch && Row(vr, "Frame generation (OFXR)").Mismatch, "a VR launch still flags them");
            Require(vrParts.All(p => Row(flat, p) is { Mismatch: false, Ran: Diagnostics.NotExpectedIn2D } && Row(flat, p).Configured == Row(vr, p).Configured), string.Join("; ", flat));
            Require(Row(flat, "DCS start") is { Mismatch: false } s && s.Ran.StartsWith("Launch in 2D at", StringComparison.Ordinal), Row(flat, "DCS start").ToString());
            Require(Row(flat, "Engine Optimizations") == Row(vr, "Engine Optimizations") && Row(flat, "Engine Optimizations").Mismatch && Row(flat, "3D audio") == Row(vr, "3D audio"), "engine and 3D audio run on the monitor too: unchanged");
            var text = Diagnostics.FormatRanTable(flat);
            Require(!text.Split('\n').Any(l => l.StartsWith("!! Quad Views", StringComparison.Ordinal)) && text.Contains(Diagnostics.NotExpectedIn2D), text);
        });
        Test("Last flight: the engine test suite's own on and off is no time off with the key", () =>
        {
            const string on = "features: 2 of 3 configured on; FrameHeap=on ShadowRec=on GBufferRec=latched Prefetch=off(ini)", off = "features: 0 of 3 configured on; FrameHeap=off(killswitch) ShadowRec=off(killswitch) GBufferRec=latched Prefetch=off(ini)";
            const string begin = "10:10:00.000 ==== DcsQvCull test suite 2026-12-01 10:10 ====", end = "10:12:02.000 ==== suite finished ====";
            string[] flight = ["10:00:00.000 DcsQvCull loader started from x", "10:00:30.000 " + on, begin, "10:11:20.000 " + off, "10:11:30.000 " + on, "10:11:40.000 " + off, end, "10:12:05.000 " + on, "10:50:00.000 " + on];
            Require(LastFlight.ParseEngine(flight) is { On: 2, OffSeconds: 0, OffAtExit: false, Toggles: 0 }, "the suite's blocks: " + LastFlight.ParseEngine(flight));
            Require(LastFlight.ParseEngine(flight.Where(l => l != begin && l != end)) is { OffSeconds: 35, OffAtExit: false }, "without the suite's lines the time off ends when the parts run again");
            // The key still counts: and a line with every part latched ends nothing.
            Require(LastFlight.ParseEngine([.. flight, "10:51:00.000 hotkey: engine optimizations OFF", "10:51:10.000 " + off, "10:53:00.000 features: 0 of 1 configured on; GBufferRec=latched"]) is { OffSeconds: 120, OffAtExit: true, Toggles: 1 }, "off with the key after the suite");
            // Read from the module's log: the lines the reader keeps include the suite's.
            var folder = Path.Combine(root, "last-flight-suite/DCS"); var log = Path.Combine(folder, "Logs/dcs.log"); var module = LastFlight.ModuleLog(log)!;
            var opened = new DateTimeOffset(2026, 12, 1, 9, 59, 0, TimeSpan.Zero);
            AtomicFile.WriteText(log, "=== Log opened UTC 2026-12-01 09:59:00\n2026-12-01 10:50:10.000 INFO    VISUALIZER (1): render thread has stopped\n");
            AtomicFile.WriteText(module, string.Join("\n", flight)); File.SetLastWriteTimeUtc(module, opened.AddMinutes(51).UtcDateTime);
            Require(LastFlight.Read(new(log)) is { Engine: { OffSeconds: 0, OffAtExit: false } }, "read from the file");
        });
        Test("Last flight: a finished session's headset frames are kept although Pimax keeps writing its log; not while DCS runs", () =>
        {
            var dir = Path.Combine(root, "pimax-finished"); Directory.CreateDirectory(dir);
            var start = DateTimeOffset.Now.AddHours(-2); var end = start.AddMinutes(30);
            var invariant = System.Globalization.CultureInfo.InvariantCulture;
            var file = Path.Combine(dir, "pvr_srv_log_" + start.AddMinutes(-5).ToLocalTime().ToString("yy-MM-dd-HH-mm-ss", invariant) + ".txt");
            string Line(DateTimeOffset t, double a) => $"[{t.ToLocalTime().ToString("yy-MM-dd HH:mm:ss.fff", invariant)}][1][info][PSRV] 4242 Normal rendering fps:(a:{a.ToString(invariant)},c:90.000) Missed:(a:0,c:0,bl:0) Discard:(a:0)";
            File.WriteAllLines(file, Enumerable.Range(0, 60).Select(i => Line(start.AddSeconds(60 + i), 89.5)));
            var dcsLog = Path.Combine(dir, "dcs.log");
            File.WriteAllText(dcsLog, $"=== Log opened UTC {start.UtcDateTime.ToString("yyyy-MM-dd HH:mm:ss", invariant)}\n{end.UtcDateTime.ToString("yyyy-MM-dd HH:mm:ss.fff", invariant)} INFO    APP (Main): render thread has stopped\n");
            var previous = DcsProcess.Provider;
            try
            {
                DcsProcess.Provider = () => [new(4242, "DCS.exe")];
                Require(LastFlight.Read(new(dcsLog, dir))!.Headset is { Seconds: 60 }, "read while DCS runs");
                File.AppendAllLines(file, [Line(start.AddSeconds(200), 45)]);
                Require(LastFlight.Read(new(dcsLog, dir))!.Headset is { Seconds: 61 }, "not kept while DCS runs");
                DcsProcess.Provider = () => [];
                var kept = LastFlight.Read(new(dcsLog, dir))!.Headset; Require(kept is { Seconds: 61 }, "DCS closed");
                // Pimax goes on writing (later lines, and here even one inside the session): the finished session is not read again.
                File.AppendAllLines(file, [Line(start.AddSeconds(300), 45), Line(end.AddMinutes(20), 90)]);
                Require(LastFlight.Read(new(dcsLog, dir))!.Headset == kept, "kept for the finished session");
            }
            finally { DcsProcess.Provider = previous; }
        });
    }
}
