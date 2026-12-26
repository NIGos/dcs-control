using System.Text;
using DcsVr.Core;

namespace DcsVr.Tests;

/// <summary>The diagnostic summary's frame generation part: the whole OFXR flight log of the last session (both parts
/// when OFXR rotated it) with the applied profile's settings. Synthetic logs only, written here line by line.</summary>
static class OfxrSessionTests
{
    public static void Register(Action<string, Action> test, Action<bool, string> require, string root)
    {
        static string Rec(long seq, double ms, char phase, string op, long result, ulong a = 0, ulong b = 0, ulong c = 0) =>
            FormattableString.Invariant($"seq={seq} ms={ms:0.000} tid=100 phase={phase} op={op} result={result} dur_us=0 a={a} b={b} c={c}");
        static ulong Pack(ulong p0, ulong p1 = 0, ulong p2 = 0, ulong p3 = 0) => p0 | p1 << 16 | p2 << 32 | p3 << 48;

        // A 40-minute fixed 2X session at 90 Hz: one latency_status and one submission_timing a second (45 real, 45 gen1,
        // 1 late gen1 every 10 s), busy refusals at 10 and 30 minutes, one failed call, one refresh rate drop, closed.
        static List<string> Session(int seconds, double fromMs = 0, bool header = true, bool close = true, int pid = 4240)
        {
            var lines = new List<string>();
            long seq = 1;
            if (header) lines.Add(Rec(seq++, fromMs, 'I', "logger", 401, 128, 0, (ulong)pid));
            for (var s = 1; s <= seconds; s++)
            {
                var ms = fromMs + s * 1000.0;
                lines.Add(Rec(seq++, ms, 'I', "latency_status", 2, 15000, 45));
                lines.Add(Rec(seq++, ms + 1, 'I', "submission_timing", 1, Pack(45, 45), s % 10 == 0 ? Pack(0, 1) : 0));
                // Records the summary does not count are passed over.
                lines.Add(Rec(seq++, ms + 2, 'I', "display_time_correction", -900, 100, 200, 0));
            }
            if (close) lines.Add(Rec(seq++, fromMs + seconds * 1000.0 + 500, 'I', "logger", 0, 0, 0, 0));
            return lines;
        }

        test("OFXR summary: stalled DCS frames and how the render thread spent them (stall_note, GitHub #86)", () =>
        {
            require(!Diagnostics.FormatOfxrSession(Diagnostics.ParseOfxrSession([Session(60)])).Contains("Stalled DCS frames", StringComparison.Ordinal), "a log without the note says nothing");
            var calm = Session(60);
            calm.Add(Rec(9000, 60_000, 'I', "stall_note", 9, 1800));
            require(Diagnostics.FormatOfxrSession(Diagnostics.ParseOfxrSession([calm])).Contains("Stalled DCS frames: none of 1,800.", StringComparison.Ordinal), "none");
            var lines = Session(60);
            // Two half-minutes, 200 stalls of 2,000 frames, 5 s, 0.5 s of it running; the samples: a signal twice, asleep once.
            lines.Add(Rec(9000, 30_000, 'I', "stall_note", 9, 1000 | 150UL << 32, 4_000_000 | 400_000UL << 32, Pack(1, 2, 30)));
            lines.Add(Rec(9001, 60_000, 'I', "stall_note", 9, 1000 | 50UL << 32, 1_000_000 | 100_000UL << 32, Pack(0, 1, 10)));
            foreach (var reason in new ulong[] { 6, 13, 4 }) lines.Add(Rec(9002, 60_001, 'I', "stall_note", 2, 5 | reason << 8, 77, 1));
            lines.Add(Rec(9003, 60_002, 'I', "stall_note", 2, 2 | 4UL << 8, 77, 1)); // running: its old wait reason does not count
            var report = Diagnostics.ParseOfxrSession([lines]);
            require(report.Stalls is { Frames: 2000, Stalled: 200, SawRunning: 1, SawReady: 3, SawWaiting: 40, WaitKind: "for a signal" }, report.Stalls?.ToString() ?? "no stalls");
            var text = Diagnostics.FormatOfxrSession(report);
            require(text.Contains("Stalled DCS frames: 200 of 2,000 (10.0 %), 5.0 s; DCS's render thread ran 10 % of it; samples: running 1, no free core 3, waiting 40 (mostly for a signal).", StringComparison.Ordinal), text);
        });

        test("OFXR summary: the whole log is read; mode, refresh, late frames, busy refusals, release offset, errors and warnings", () =>
        {
            var lines = Session(2400);
            lines.Insert(600, Rec(90001, 600_000, 'I', "synthesis_busy", 1, 1, 2, 3));
            lines.Insert(1800, Rec(90002, 1_800_000, 'I', "synthesis_busy", 1, 1, 2, 3));
            lines.Insert(1801, Rec(90003, 1_800_001, 'I', "synthesis_busy", 3, 1, 2, 3)); // a pending watch's result, not a refusal
            lines.Insert(1802, Rec(90009, 1_800_002, 'I', "synthesis_busy", 4, 7, 80, 10000)); // reads queued behind an unfinished one: nothing refused
            lines.Insert(900, Rec(90004, 900_000, 'E', "synthesis_pair", -2147024882));
            lines.Insert(901, Rec(90005, 900_500, 'I', "presenter_transition", 409, 11111, 13888, 1));
            lines.Insert(902, Rec(90006, 901_000, 'I', "presenter_transition", 804, 2500, 9000, 22222));
            lines.Insert(903, Rec(90007, 902_000, 'I', "presenter_transition", 805, 7, 9000, 2400));
            lines.Insert(904, Rec(90008, 903_000, 'I', "logger", 0, 120, 0, 3));
            var report = Diagnostics.ParseOfxrSession([lines], new DateTime(2026, 12, 20, 21, 0, 0));
            require(report.Share is { Seconds2x: 2400, Seconds3x: 0, Adaptive: false } && report.Closed && !report.StartMissing, "a closed fixed 2X session, from its start");
            require(report.RefreshHz == 90 && report.HandOvers == 2400 * 90 && report.LateFrames == 240, $"refresh {report.RefreshHz}, {report.LateFrames} of {report.HandOvers}");
            require(report.Busy is { Count: 2 } busy && busy.First == TimeSpan.FromMinutes(10) && busy.Last == TimeSpan.FromMinutes(30), "busy refusals: result 1 only, first and last");
            require(report.OffsetDrops == 1 && report.OffsetStepsRefused == 7 && report.RefreshDrops == 1, "release offset drop and refused steps; the refresh drop");
            require(report.Errors.Count == 1 && report.Errors[0].What == "synthesis_pair failed (0x8007000E)", string.Join("; ", report.Errors.Select(e => e.What)));
            require(report.Warnings.Any(w => w.What.StartsWith("log lines lost", StringComparison.Ordinal) && w.Count == 120)
                && report.Warnings.Any(w => w.What.Contains("refresh rate dropped", StringComparison.Ordinal)), string.Join("; ", report.Warnings.Select(w => w.What)));
            require(report.Length == TimeSpan.FromMilliseconds(2400 * 1000.0 + 500), report.Length.ToString());

            var text = Diagnostics.FormatOfxrSession(report);
            require(text.Contains("Started 2026-12-20 21:00, lasted 40 min; closed normally.") && text.Contains("Mode: 2X; 2X 40 min.")
                && text.Contains("Refresh rate: about 90 Hz; dropped once.") && text.Contains("Late frames: 240 of 216,000 (0.1 %).")
                && text.Contains("Busy refusals: 2 (first 21:10:00, last 21:30:00).") && text.Contains("Release offset: guard on; dropped to zero once; 7 steps refused.")
                && text.Contains("synthesis_pair failed (0x8007000E): 1 (at 21:15:00)"), text);
        });

        test("OFXR summary: a picture too large for the card's optical flow (RTX 20) is told in plain words", () =>
        {
            const ulong limit = 4096UL << 32 | 4096;
            var lines = Session(60);
            lines.Insert(1, Rec(9000, 500, 'I', "live_settings", 6, 100 | 75UL << 8, 5000UL << 32 | 5000, limit));
            var text = Diagnostics.FormatOfxrSession(Diagnostics.ParseOfxrSession([lines]));
            require(text.Contains("Motion resolution 75 % used instead of 100 % (the graphics card's optical flow takes at most 4096 x 4096 pixels): 1", StringComparison.Ordinal), text);
            lines[1] = Rec(9000, 500, 'I', "live_settings", 6, 50, 5000UL << 32 | 5000, limit);
            text = Diagnostics.FormatOfxrSession(Diagnostics.ParseOfxrSession([lines]));
            require(text.Contains("FidelityFX used instead of NVIDIA Optical Flow (the graphics card's", StringComparison.Ordinal), text);
            lines[1] = Rec(9000, 500, 'I', "live_settings", 5, 100 | 75UL << 8, 1, 0);
            require(Diagnostics.ParseOfxrSession([lines]).Warnings.Count == 0, "the other live_settings records say nothing");
        });

        test("OFXR summary: a rotated log is read from both parts; a lost start and a missing close record are said", () =>
        {
            var earlier = Session(600, 0, close: false);
            var later = Session(600, 600_500, header: true, close: false);
            var report = Diagnostics.ParseOfxrSession([earlier, later], new DateTime(2026, 12, 20, 21, 0, 0));
            require(report.Parts == 2 && report.Share?.Seconds2x == 1200 && !report.Closed, "both parts counted, not closed");
            require(Diagnostics.FormatOfxrSession(report).Contains("no close record"), "a session without a close record says so");
            var lost = Diagnostics.ParseOfxrSession([Session(60, 3_600_000, header: true)]);
            require(lost.StartMissing && Diagnostics.FormatOfxrSession(lost).Contains("the start of the session is no longer in the log"), "a log whose start rotated away");
        });

        test("OFXR summary: adaptive cadence reads as 'only when needed' with its time at each multiplier", () =>
        {
            var lines = new List<string> { Rec(1, 0, 'I', "logger", 401, 128, 0, 4240), Rec(2, 10, 'I', "adaptive_switch", 13, 0, 2, 0) };
            for (var s = 1; s <= 600; s++)
            {
                lines.Add(Rec(10 + 3 * s, s * 1000.0, 'I', "latency_status", s <= 300 ? 11 : 12, 9000, 90));
                // adaptive_throughput 6: the frames each multiplier showed (all at 1X, then all at 2).
                lines.Add(Rec(11 + 3 * s, s * 1000.0 + 1, 'I', "adaptive_throughput", 6, s <= 300 ? Pack(90) : Pack(0, 45), 9000));
            }
            var text = Diagnostics.FormatOfxrSession(Diagnostics.ParseOfxrSession([lines]));
            require(text.Contains("Mode: only when needed; 2X 5 min, no generated frames 5 min."), text);
        });

        test("OFXR summary: the settings line and the smearing warning follow Checks' rule (GitHub #79)", () =>
        {
            var plain = new VrProfile { Desktop = false, FrameGen = FrameGeneration.Nvidia, DlssImprovements = false, PeripheryDlssPreset = PeripheryDlssPreset.Off };
            var text = Diagnostics.FormatOfxrSession(null, plain, true);
            require(text.Contains("Settings: frame generation NVIDIA, Auto; DLSS improvements off; DCS upscaling DLSS.") && text.Contains("!! DLSS improvements are off with frame generation")
                && text.Contains("No OFXR log for the applied profile yet."), text);
            require(Diagnostics.FrameGenSmearRisk(plain, true) && !Diagnostics.FrameGenSmearRisk(plain, false) && !Diagnostics.FrameGenSmearRisk(plain, null)
                && !Diagnostics.FrameGenSmearRisk(plain with { FrameGen = FrameGeneration.Off }, true) && !Diagnostics.FrameGenSmearRisk(plain with { Desktop = true }, true)
                && !Diagnostics.FrameGenSmearRisk(plain with { DlssImprovements = true }, true), "the same rule as fg-dlss-improvements-off");
            var on = Diagnostics.FormatOfxrSession(null, plain with { DlssImprovements = true }, true);
            require(on.Contains("DLSS improvements on (") && !on.Contains("!!"), on);
        });

        test("OFXR summary from files: the newest log and its own rotated part, the guard key, and nothing personal in the text", () =>
        {
            var profile = Path.Combine(root, "ofxr-session", "profiles", "pilot-profile");
            var ofxr = Directory.CreateDirectory(Path.Combine(profile, "ofxr")).FullName;
            File.WriteAllLines(Path.Combine(ofxr, "ofxr-bridge-flight-20261219-200000-pid1000.log"), Session(60, pid: 1000));
            var current = Path.Combine(ofxr, "ofxr-bridge-flight-20261220-210000-pid4240.log");
            File.WriteAllLines(Path.Combine(ofxr, "ofxr-bridge-flight-20261220-210000-pid4240.prev.log"), Session(300, close: false));
            File.WriteAllLines(current, Session(300, 300_500));
            File.SetLastWriteTimeUtc(Path.Combine(ofxr, "ofxr-bridge-flight-20261219-200000-pid1000.log"), DateTime.UtcNow.AddDays(-1));
            File.WriteAllText(Path.Combine(ofxr, "ofxr_bridge.ini"), "[ofxr]\r\nrelease_offset_guard=0\r\n", new UnicodeEncoding(false, true));
            var report = Diagnostics.ReadOfxrSession(profile);
            require(report is { Parts: 2, Closed: true, GuardOff: true, Started: { Hour: 21 } } && report.Share?.Seconds2x == 600, $"{report?.Parts} parts, {report?.Share?.Seconds2x} s");
            // Another process's rotated part is not this session's.
            File.WriteAllLines(Path.Combine(ofxr, "ofxr-bridge-flight-20261220-210000-pid4240.prev.log"), Session(300, close: false, pid: 9996));
            require(Diagnostics.ReadOfxrSession(profile) is { Parts: 1 }, "a .prev of another process is left out");
            var text = Diagnostics.FormatOfxrSession(Diagnostics.ReadOfxrSession(profile));
            require(text.Contains("Release offset: guard off; no changes.") && !text.Contains(root, StringComparison.OrdinalIgnoreCase) && !text.Contains(":\\", StringComparison.Ordinal)
                && !text.Contains("ofxr-bridge-flight", StringComparison.Ordinal) && (Environment.UserName.Length < 3 || !text.Contains(Environment.UserName, StringComparison.OrdinalIgnoreCase)), text);
            require(Diagnostics.ReadOfxrSession(Path.Combine(root, "ofxr-session", "none")) is null && Diagnostics.ReadOfxrSession(null) is null, "no log, no report");
        });

        test("OFXR summary goes into the diagnostic package's summary.txt after the configured vs ran table", () =>
        {
            var summary = Diagnostics.Summary(null, [], "   Part  Configured  Ran\n", "Frame generation, last session (whole OFXR log):\n  Busy refusals: none.\n");
            require(summary.IndexOf("Configured vs ran", StringComparison.Ordinal) < summary.IndexOf("Frame generation, last session", StringComparison.Ordinal)
                && summary.IndexOf("Frame generation, last session", StringComparison.Ordinal) < summary.IndexOf("In-flight switches", StringComparison.Ordinal), summary);
        });
    }
}
