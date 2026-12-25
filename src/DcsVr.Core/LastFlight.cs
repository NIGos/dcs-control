using System.Collections.Concurrent;
using System.Globalization;
using System.Text.Json;
using System.Text.RegularExpressions;

namespace DcsVr.Core;

/// <summary>Where the last DCS session left its traces. Every source is optional.</summary>
/// <param name="DcsLog">Saved Games\DCS\Logs\dcs.log: the session's start and end (UTC). The prefetch fix's
/// DcsQvCullPrefetch.log is read from the engine optimizations module next to it (Saved Games\DCS\Scripts\DcsQvCull).</param>
/// <param name="PimaxLogDirectory">%LOCALAPPDATA%\Pimax\runtime with pvr_srv_log_*.txt: frames the headset received.</param>
/// <param name="ManagedProfiles">The app's managed\profiles folder: OFXR's flight logs in each profile's ofxr folder.</param>
/// <param name="BoostStatus">%LOCALAPPDATA%\DcsControl\boost\status.json written by the CPU Boost helper.</param>
/// <param name="DcsBin">DCS's bin folder: Cheeky's CheekyFoveatedDLSS logs.</param>
/// <param name="QuadViewsLog">%LOCALAPPDATA%\Quad-Views-Foveated\Quad-Views-Foveated.log, rewritten at each start: whether
/// eye tracking reached the bundled Quad Views.</param>
public sealed record FlightSources(string? DcsLog, string? PimaxLogDirectory = null, string? ManagedProfiles = null, string? BoostStatus = null, string? DcsBin = null,
    string? QuadViewsLog = null);

/// <summary>A summary of the last DCS session, read from logs after DCS exits. Parts without a source are null.</summary>
public sealed record FlightSummary(DateTimeOffset Start, DateTimeOffset End, bool Closed, int? DcsPid, HeadsetFrames? Headset, FramegenShare? Framegen,
    FrameTimes? FrameTime, NeuralState? Dlss5, BoostResult? Boost, PrefetchResult? Prefetch, EyeTrackingState? EyeTracking = null, FrameCap? Cap = null,
    EngineFlight? Engine = null, AudioStatus? Audio = null, DlssRepairFlight? DlssRepair = null)
{
    public TimeSpan Duration => End - Start;
    /// <summary>Only when needed: DCS's CPU frame time while frames were generated beside the limit it had to stay under
    /// for 1X, at the flight's refresh rate (the headset's compositor rate, else the module's); null without either
    /// (<see cref="FramegenShare.CpuNote"/>). The page shows it where the GPU time was not what kept frames generated.</summary>
    public string? FramegenCpuNote => Framegen?.CpuNote(Math.Round(Headset?.CompositorFps ?? Cap?.RefreshHz ?? 0));
}
/// <param name="AverageFps">Frames per second DCS (or OFXR) delivered to the Pimax runtime, averaged over the session.</param>
/// <param name="AtRefreshShare">Share of seconds at 97% of the compositor rate or better.</param>
/// <param name="Missed">Frames the runtime had to show without a new application frame.</param>
public sealed record HeadsetFrames(double AverageFps, double CompositorFps, double AtRefreshShare, long Missed, long Discarded, int Seconds);
/// <summary>Seconds OFXR ran at each frame multiplier (from its once-a-second latency_status), and its switches.</summary>
/// <param name="Seconds1x">Seconds at full rate with generation paused (adaptive cadence's 1X).</param>
/// <param name="Cadence">Frame generation only when needed (adaptive cadence) ran, with or without time at 1X.</param>
/// <param name="GpuAt1xMs">Only when needed, while frames were generated: the median of OFXR's once-a-second estimate of
/// DCS's GPU time per frame without generation (adaptive_throughput 6: the p90 GPU less the layer's synthesis), in
/// milliseconds. OFXR passes frames through (1X) only once this and the CPU time have stayed under
/// <see cref="PassThroughShare"/> of one refresh period for 5 s; null when it never reported one.</param>
/// <param name="Preference">The flight's Stop generating preference as OFXR logged it (adaptive_switch 13's c, fork
/// patch 0070); Steady for a log of an older layer.</param>
/// <param name="CpuGeneratingMs">Only when needed, while frames were generated: the median of OFXR's once-a-second p90
/// of DCS's CPU time per frame (adaptive_throughput 1's a, written right after a latency_status above 11), in
/// milliseconds; null when it never reported one.</param>
/// <param name="LiveChanges">Times the pilot changed the frame generation mode in flight (Live mode): adaptive_switch
/// result=4 (a fixed mode chosen while adaptive control ran), and presenter_transition 700 with c=2 that no adaptive_switch
/// follows (a fixed 2X to 3X or back). Not in <see cref="Switches"/>, which counts what adaptive control decided.</param>
public sealed record FramegenShare(int Seconds2x, int Seconds3x, int Switches, bool Adaptive, int Seconds1x = 0, bool Cadence = false, double? GpuAt1xMs = null,
    PassThroughPreference Preference = PassThroughPreference.Steady, double? CpuGeneratingMs = null, int LiveChanges = 0)
{
    /// <summary>OFXR's 1X entry limit for DCS's CPU time per frame (CadenceConfig::one_enter_cpu_fraction, fork patch
    /// 0075): 0.95 of the refresh period with Balanced and Prefer refresh rate; Steady keeps one limit for both (0.80).</summary>
    public static double CpuPassThroughShareOf(PassThroughPreference preference) => preference == PassThroughPreference.Steady ? VrProfile.PassThroughShare(preference) : 0.95;
    public double CpuPassThroughShare => CpuPassThroughShareOf(Preference);
    /// <summary>DCS's CPU frame time while frames were generated, next to the limit it needed for 1X: "DCS's CPU frame
    /// time 15.6 ms (needs ≤ 13.2 ms for 1X)", or, within the limit, that late frames kept it generating. Null without
    /// Only when needed, a CPU time or a refresh rate.</summary>
    public string? CpuNote(double refreshHz)
    {
        if (!Cadence || CpuGeneratingMs is not { } cpu || refreshHz <= 0) return null;
        var limit = Math.Round(1000 * CpuPassThroughShare / refreshHz, 1);
        return cpu > limit
            ? string.Create(CultureInfo.InvariantCulture, $"DCS's CPU frame time {cpu:0.0} ms (needs ≤ {limit:0.0} ms for 1X)")
            : string.Create(CultureInfo.InvariantCulture, $"DCS's CPU frame time {cpu:0.0} ms is within its {limit:0.0} ms, so late frames kept it generating");
    }
    /// <summary>OFXR's 1X entry limit for the flight's preference (<see cref="VrProfile.PassThroughShare"/>): its
    /// estimate of CPU and GPU time per frame at most this share of the refresh period (Steady: 0.80, 8.9 ms at 90 Hz).</summary>
    public double PassThroughShare => VrProfile.PassThroughShare(Preference);
    /// <summary>The estimated frame time DCS has to stay under for its frames to pass through ungenerated, in milliseconds.</summary>
    public static double PassThroughLimitMs(double refreshHz, PassThroughPreference preference = PassThroughPreference.Steady) =>
        refreshHz > 0 ? Math.Round(1000 * VrProfile.PassThroughShare(preference) / refreshHz, 1) : 0;
    public double Share3x => Seconds2x + Seconds3x == 0 ? 0 : (double)Seconds3x / (Seconds2x + Seconds3x);
}
/// <summary>DCS frame time from OFXR's adaptive control: each second's p90 of max(CPU, GPU) per DCS frame; the median
/// and p90 of those over the session, in milliseconds.</summary>
public sealed record FrameTimes(double P50Ms, double P90Ms, int Seconds);
/// <param name="State">"ran", "not-started" or "failed".</param>
/// <param name="Rejected">Logged DLSS-NR frames skipped while DLSS 5 kept running (Cheeky logs the first 8, then powers of two).</param>
public sealed record NeuralState(string State, string? Version, int Toggles, bool? OnAtExit, string? Error, int Rejected = 0);
public sealed record BoostResult(string State, int Moved, int Restored, IReadOnlyList<string> Errors);
/// <param name="AverageCallsPerSecond">Average over the 10 s reports with any calls.</param>
/// <param name="SkippedPercent">Share of all calls the fix skipped, weighted by calls.</param>
/// <summary>Quad Views' "Eye tracking is supported" or "is not supported" for the last session.</summary>
/// <param name="NoGaze">Supported, but no gaze ever came: SteamVR offers eye tracking for every headset, with an eye tracker or not.</param>
public sealed record EyeTrackingState(bool Supported, bool NoGaze = false);
public sealed record PrefetchResult(double AverageCallsPerSecond, double PeakCallsPerSecond, double SkippedPercent, int Reports);
/// <summary>How long the frame rate was held by the headset runtime (Virtual Desktop's or Meta's motion smoothing at
/// half the refresh rate, for example), from the engine optimizations module's 10 s performance reports. While held,
/// neither CPU nor GPU is the limit and no optimization can raise the frame rate.</summary>
/// <param name="Fps">The rate it was held at, when the module named it (36 for 72 Hz / 2); null otherwise.</param>
/// <param name="RefreshHz">The headset refresh rate it was derived from; null when not named.</param>
/// <param name="Divider">Refresh rate / held rate (2 for 72 Hz / 2); 1 is DCS at the full refresh rate, not a hold.</param>
/// <param name="CappedReports">Reports the module judged capped.</param>
/// <param name="Reports">All reports of the session.</param>
public sealed record FrameCap(double? Fps, double? RefreshHz, int CappedReports, int Reports, int? Divider = null)
{
    public double Share => Reports == 0 ? 0 : (double)CappedReports / Reports;
}

/// <summary>Whether the engine optimizations really ran in the flight, from the module's DcsQvCull.log: its features
/// line (on change, at most every 10 s, and every 60 s), the in-flight switch, the shader warm-up and the GPU line.</summary>
/// <param name="On">Optimizations that ran at some point and were not turned off for safety later.</param>
/// <param name="Configured">Optimizations the module's settings turned on (the features line's "of M").</param>
/// <param name="TurnedOff">Optimizations that turned themselves off for safety ("latched"), by their app names.</param>
/// <param name="NotStarted">Turned on in the settings but never active in the flight (waiting for a scene, for example).</param>
/// <param name="RecordersUnavailable">The GPU driver has no D3D11 command lists (DriverCommandLists=0, AMD for
/// example): the multi-threaded G-buffer and shadows cannot run. They are then in neither list above.</param>
/// <param name="OffSeconds">Time with the engine optimizations off with the in-flight key (the kill switch).</param>
/// <param name="Seconds">Time the module's log covers (its first to its last timestamped line read).</param>
/// <param name="OffAtExit">Still off with the in-flight key when the log ends.</param>
/// <param name="Toggles">Times they were turned off with the in-flight key.</param>
/// <param name="WarmupSeconds">The shader warm-ups' total time ("warmup: done after N s"); null when none finished.</param>
/// <param name="WarmupUnfinished">A warm-up was still compiling when the log ends.</param>
/// <param name="RecordersEmulated">No driver command lists, but Multi-threading without driver support (RecordersEmulatedLists, automatic on AMD-only graphics) ran the recorders on
/// the lists Windows emulates (the module's "DriverCommandLists=0 (recorders on emulated lists)"): they count as usual.</param>
/// <summary>DLSS improvements in the flight, from the module's "dlss repair: summary" lines (one per mission change and at
/// the end): the parts that did work, and the counts summed over the flight.</summary>
/// <param name="Worked">Parts that did work in at least one summary, by their summary names (<see cref="DlssPart.SummaryName"/>),
/// from their own counters (<see cref="DlssPart.LogCounters"/>).</param>
/// <param name="Idle">Parts that were on but had nothing to do in every summary (no DLSS evaluation, for example).</param>
/// <param name="Repaired">Evaluations the edge repair blended into.</param>
/// <param name="Injected">Evaluations whose motion vectors were corrected before DLSS.</param>
/// <param name="Toned">Evaluations repaired in DLSS 5's tones; <paramref name="ToneMissed"/> left alone with DLSS 5.</param>
/// <param name="Faults">The faults text of the last summary that had one (a part off for the session), else null.</param>
/// <param name="Created">DLSS features the module saw DCS create with their creation flags ("dlss views: create #N …;
/// create flags 0x…").</param>
/// <param name="CreatedWithAutoExposure">Of those, the ones created with auto exposure (the flag 64, forced by the module
/// or set by DCS).</param>
public sealed record DlssRepairFlight(IReadOnlyList<string> Worked, IReadOnlyList<string> Idle, long Repaired, long Skipped, long Injected,
    long Toned, long ToneMissed, long FaultCount, string? Faults, int Summaries, int Created = 0, int CreatedWithAutoExposure = 0);

public sealed record EngineFlight(int On, int Configured, IReadOnlyList<string> TurnedOff, IReadOnlyList<string> NotStarted, bool RecordersUnavailable,
    int OffSeconds, int Seconds, bool OffAtExit, int Toggles, int? WarmupSeconds, bool WarmupUnfinished, bool RecordersEmulated = false);

/// <summary>Reads <see cref="FlightSummary"/> defensively and cheaply: only the start and tail of dcs.log, only the
/// lines that matter in the other logs, and each parsed file is cached by size and timestamp.</summary>
public static partial class LastFlight
{
    private static readonly ConcurrentDictionary<string, (long Length, DateTime Written, object? Value)> Cache = new(StringComparer.OrdinalIgnoreCase);
    private const long MaxTail = 64L * 1024 * 1024;

    /// <summary>The last session, or null when dcs.log is missing or unreadable (no flight recorded yet).</summary>
    public static FlightSummary? Read(FlightSources sources)
    {
        if (sources.DcsLog is not { } log || Session(log) is not { } session) return null;
        var (start, end, closed) = session;
        var (ofxrPath, ofxrPid) = FindOfxrLog(sources.ManagedProfiles, start, end);
        // A log still being written or replaced by its program is skipped, never the whole summary.
        var ofxrLines = Safe(() => ofxrPath is null ? null : OfxrLines(ofxrPath, ofxrPid));
        var ofxr = ParseOfxr(ofxrLines);
        // OFXR's close record ends its log when DCS destroys its OpenXR instance on the way out (fork patch 0065).
        closed |= OfxrClosed(ofxrLines);
        var boost = Safe(() => sources.BoostStatus is { } status && File.Exists(status) ? Cached(status, () => ParseBoostStatus(File.ReadAllText(status))) : null);
        if (boost is not null && !(boost.UpdatedAt >= start.AddMinutes(-1) && boost.UpdatedAt <= end.AddMinutes(10))) boost = null;
        var pid = ofxrPid ?? boost?.DcsPid;
        var moduleLines = Safe(() => ReadModuleLog(ModuleLog(log), start, end));
        return new(start, end, closed, pid,
            ReadPimax(sources.PimaxLogDirectory, start, end, pid),
            ofxr?.Share, ofxr?.Times,
            ReadCheeky(sources.DcsBin, start, end),
            boost?.Result,
            ReadPrefetch(PrefetchLog(log), start, end),
            ReadEyeTracking(sources.QuadViewsLog, start, end),
            moduleLines is null ? null : ParseFrameCap(moduleLines),
            moduleLines is null ? null : ParseEngine(moduleLines),
            moduleLines is null ? null : ParseAudio(moduleLines),
            moduleLines is null ? null : ParseDlssRepair(moduleLines));
    }

    /// <summary>3D headphone audio in the session (<see cref="Binaural.ParseStatus"/>): on (sounds, cost), off with the
    /// module's reason, or switched off; null when the module logged nothing about audio (it was off in the profile).</summary>
    public static AudioStatus? ParseAudio(IEnumerable<string> lines) =>
        Binaural.ParseStatus(lines, installed: true, dcsRunning: false) is { State: not "waiting" } audio ? audio : null;

    // ---- Quad Views --------------------------------------------------------------------------------------------------

    private static EyeTrackingState? ReadEyeTracking(string? path, DateTimeOffset start, DateTimeOffset end)
    {
        try
        {
            if (path is null || !File.Exists(path)) return null;
            return ParseEyeTracking(Cached(path, () => ReadLines(path, 8L * 1024 * 1024, l => l.Contains("Eye tracking is", StringComparison.Ordinal) || l.Contains(" is active", StringComparison.Ordinal) || GazeEvidence.Reads(l))) ?? [], start, end);
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException) { return null; }
    }

    /// <summary>"2026-10-13 15:19:14 +0200: Eye tracking is not supported", once per OpenXR instance: the last one after
    /// the last "layer (v…) is active", within the session (a file can hold several DCS starts, or an older one).</summary>
    public static EyeTrackingState? ParseEyeTracking(IEnumerable<string> lines, DateTimeOffset start, DateTimeOffset end)
    {
        EyeTrackingState? state = null; var gaze = new GazeEvidence();
        foreach (var line in lines)
        {
            var m = QuadViewsLineRegex().Match(line);
            if (!m.Success || !DateTimeOffset.TryParseExact(m.Groups[1].Value + m.Groups[2].Value.Insert(3, ":"), "yyyy-MM-dd HH:mm:sszzz", CultureInfo.InvariantCulture, DateTimeStyles.None, out var at)) continue;
            if (at < start.AddMinutes(-1) || at > end.AddMinutes(1)) continue;
            var text = m.Groups[3].Value;
            if (text.Contains(" is active", StringComparison.Ordinal) && text.Contains("layer (v", StringComparison.Ordinal)) { state = null; gaze = new(); }
            else if (text.StartsWith("Eye tracking is not supported", StringComparison.Ordinal)) state = new(false);
            else if (text.StartsWith("Eye tracking is supported", StringComparison.Ordinal)) state = new(true);
            else gaze.Add(text);
        }
        return state is { Supported: true } && gaze.NeverCame ? state with { NoGaze = true } : state;
    }
    [GeneratedRegex(@"^(\d{4}-\d\d-\d\d \d\d:\d\d:\d\d) ([+-]\d{4}): (.*)$")] private static partial Regex QuadViewsLineRegex();

    /// <summary>What Quad Views' log says about the gaze after "Eye tracking is supported": with the saccade widening on it
    /// writes a "DCSVR gaze:" line every 30 s once a gaze came, and "No data received from the eye tracker in 60 seconds"
    /// after a minute without one. The second without the first is a flight without a gaze; the second alone also stands for
    /// a headset that was put down for a minute.</summary>
    internal sealed class GazeEvidence
    {
        private const string Widening = "Found option 'dcsvr_saccade_widening=", Missing = "No data received from the eye tracker", Came = "DCSVR gaze: ";
        private bool widening, missing, came;
        public static bool Reads(string line) => line.Contains(Widening, StringComparison.Ordinal) || line.Contains(Missing, StringComparison.Ordinal) || line.Contains(Came, StringComparison.Ordinal);
        public void Add(string line)
        {
            if (line.IndexOf(Widening, StringComparison.Ordinal) is var at and >= 0) widening = line.AsSpan(at + Widening.Length).StartsWith("1");
            else if (line.Contains(Missing, StringComparison.Ordinal)) missing = true;
            else if (line.Contains(Came, StringComparison.Ordinal)) came = true;
        }
        public bool NeverCame => widening && missing && !came;
    }

    // ---- dcs.log ---------------------------------------------------------------------------------------------------

    /// <summary>The session in dcs.log: "=== Log opened UTC …", the last timestamped line, and whether it closed.</summary>
    private static (DateTimeOffset, DateTimeOffset, bool)? Session(string path)
    {
        try
        {
            if (!File.Exists(path)) return null;
            var info = new FileInfo(path);
            return Cached(path, () =>
            {
                var head = ReadHead(path, 4096); var tail = ReadTail(path, 64 * 1024);
                return ParseDcsSession(head, tail, new DateTimeOffset(info.LastWriteTimeUtc, TimeSpan.Zero));
            });
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException) { return null; }
    }

    /// <summary>Start from the "Log opened UTC" header, end from the last timestamped line (or the file time). Closed: the
    /// log says "=== Log closed." (older DCS builds, and the crash handler), or its last timestamped line is the render
    /// thread stopping, which is how DCS 2.9.30 and 2.9.31 end a normal exit (R148: no "Log closed" line any more).</summary>
    public static (DateTimeOffset Start, DateTimeOffset End, bool Closed)? ParseDcsSession(string head, string tail, DateTimeOffset written)
    {
        var opened = OpenedRegex().Match(head);
        if (!opened.Success || !DateTime.TryParseExact(opened.Groups[1].Value, "yyyy-MM-dd HH:mm:ss", CultureInfo.InvariantCulture, DateTimeStyles.AssumeUniversal | DateTimeStyles.AdjustToUniversal, out var startUtc)) return null;
        var start = new DateTimeOffset(startUtc, TimeSpan.Zero);
        var end = written;
        Match? last = null;
        foreach (Match m in StampRegex().Matches(tail))
            if (DateTime.TryParseExact(m.Groups[1].Value, "yyyy-MM-dd HH:mm:ss.fff", CultureInfo.InvariantCulture, DateTimeStyles.AssumeUniversal | DateTimeStyles.AdjustToUniversal, out var t)) { end = new DateTimeOffset(t, TimeSpan.Zero); last = m; }
        if (end < start) end = start;
        var stopped = last is not null && tail.IndexOf('\n', last.Index) is var eol
            && tail[last.Index..(eol < 0 ? tail.Length : eol)].Contains("): render thread has stopped", StringComparison.Ordinal);
        return (start, end, stopped || tail.Contains("=== Log closed.", StringComparison.Ordinal));
    }
    [GeneratedRegex(@"=== Log opened UTC (\d{4}-\d\d-\d\d \d\d:\d\d:\d\d)")] private static partial Regex OpenedRegex();
    [GeneratedRegex(@"(?m)^(\d{4}-\d\d-\d\d \d\d:\d\d:\d\d\.\d{3}) ")] private static partial Regex StampRegex();

    // ---- Pimax runtime -------------------------------------------------------------------------------------------

    private static HeadsetFrames? ReadPimax(string? directory, DateTimeOffset start, DateTimeOffset end, int? pid)
    {
        try
        {
            if (directory is null || !Directory.Exists(directory)) return null;
            // pvr_srv_log_YY-MM-DD-HH-MM-SS.txt starts at that local time; the one(s) open during the session.
            var files = Directory.EnumerateFiles(directory, "pvr_srv_log_*.txt").Select(f => new FileInfo(f))
                .Where(f => f.LastWriteTimeUtc >= start.UtcDateTime && PimaxFileStart(f.Name) is { } s && s <= end).OrderBy(f => f.Name).ToArray();
            // Pimax keeps writing its log after DCS exits, so the file cache below misses at every visit of Home: a
            // finished session's result is kept (its seconds are all in the log by then).
            var key = string.Join("|", [Path.GetFullPath(directory), start.UtcTicks.ToString(CultureInfo.InvariantCulture), end.UtcTicks.ToString(CultureInfo.InvariantCulture), pid?.ToString(CultureInfo.InvariantCulture) ?? "", .. files.TakeLast(2).Select(f => f.Name)]);
            if (PimaxFinished.TryGetValue(key, out var known)) return known;
            var lines = new List<string>();
            foreach (var file in files.TakeLast(2))
                lines.AddRange(Cached(file.FullName, () => ReadLines(file.FullName, MaxTail, l => l.Contains("rendering fps:", StringComparison.Ordinal))) ?? []);
            var frames = ParsePimax(lines, start, end, pid);
            if (Finished(end))
            {
                if (PimaxFinished.Count >= 16) PimaxFinished.Clear();
                PimaxFinished[key] = frames;
            }
            return frames;
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException) { return null; }
    }
    private static readonly ConcurrentDictionary<string, HeadsetFrames?> PimaxFinished = new(StringComparer.OrdinalIgnoreCase);
    /// <summary>How long after its end a session counts as finished, when no DCS runs (its logs then no longer change).</summary>
    internal static TimeSpan FinishedAfter = TimeSpan.FromMinutes(2);
    private static bool Finished(DateTimeOffset end) => DateTimeOffset.UtcNow - end > FinishedAfter && !DcsProcess.AnyRunning();
    private static DateTimeOffset? PimaxFileStart(string name)
    {
        var m = PimaxFileRegex().Match(name);
        return m.Success && DateTime.TryParseExact(m.Groups[1].Value, "yy-MM-dd-HH-mm-ss", CultureInfo.InvariantCulture, DateTimeStyles.AssumeLocal, out var t) ? new DateTimeOffset(t) : null;
    }
    [GeneratedRegex(@"^pvr_srv_log_(\d\d-\d\d-\d\d-\d\d-\d\d-\d\d)\.txt$", RegexOptions.IgnoreCase)] private static partial Regex PimaxFileRegex();

    /// <summary>Pimax's once-a-second "rendering fps:(a:…,c:…) Missed:(a:…) … Discard:(a:…)" lines of the DCS process
    /// (the number after [PSRV]; any non-zero process when the PID is unknown) within the session, skipping seconds
    /// below 1 FPS (loading). Times are local.</summary>
    public static HeadsetFrames? ParsePimax(IEnumerable<string> lines, DateTimeOffset start, DateTimeOffset end, int? pid)
    {
        double app = 0, compositor = 0; long missed = 0, discarded = 0; int seconds = 0, atRefresh = 0;
        foreach (var line in lines)
        {
            var m = PimaxLineRegex().Match(line);
            if (!m.Success || !DateTime.TryParseExact(m.Groups[1].Value, "yy-MM-dd HH:mm:ss.fff", CultureInfo.InvariantCulture, DateTimeStyles.AssumeLocal, out var local)) continue;
            var at = new DateTimeOffset(local);
            if (at < start || at > end) continue;
            if (!int.TryParse(m.Groups[2].Value, NumberStyles.None, CultureInfo.InvariantCulture, out var process)) continue;
            if (pid is { } p ? process != p : process == 0) continue;
            if (Number(m.Groups[3].Value) is not { } a || Number(m.Groups[4].Value) is not { } c
                || !long.TryParse(m.Groups[5].Value, NumberStyles.None, CultureInfo.InvariantCulture, out var missedNow)
                || !long.TryParse(m.Groups[6].Value, NumberStyles.None, CultureInfo.InvariantCulture, out var discardedNow)) continue;
            // Loading screens submit next to nothing; those seconds are not flight.
            if (a < 1) continue;
            seconds++; app += a; compositor += c;
            if (c > 0 && a >= c * .97) atRefresh++;
            missed += missedNow; discarded += discardedNow;
        }
        return seconds == 0 ? null : new(app / seconds, compositor / seconds, (double)atRefresh / seconds, missed, discarded, seconds);
    }
    [GeneratedRegex(@"^\[(\d\d-\d\d-\d\d \d\d:\d\d:\d\d\.\d{3})\].*?\[PSRV\]\s+(\d+)\s+\w+\s+rendering fps:\(a:([\d.]+),c:([\d.]+)\)\s+Missed:\(a:(\d+)[^)]*\).*?Discard:\(a:(\d+)\)")]
    private static partial Regex PimaxLineRegex();

    // ---- OFXR flight log -------------------------------------------------------------------------------------------

    /// <summary>ofxr-bridge-flight-YYYYMMDD-HHMMSS-pidN.log (local start time) started during the session.</summary>
    private static (string?, int?) FindOfxrLog(string? profiles, DateTimeOffset start, DateTimeOffset end)
    {
        try
        {
            if (profiles is null || !Directory.Exists(profiles)) return (null, null);
            var best = Directory.EnumerateDirectories(profiles).Select(d => Path.Combine(d, "ofxr")).Where(Directory.Exists)
                .SelectMany(d => Directory.EnumerateFiles(d, "ofxr-bridge-flight-*.log"))
                .Select(f => (Path: f, Match: OfxrFileRegex().Match(Path.GetFileName(f))))
                .Where(x => x.Match.Success && DateTime.TryParseExact(x.Match.Groups[1].Value, "yyyyMMdd-HHmmss", CultureInfo.InvariantCulture, DateTimeStyles.AssumeLocal, out var t)
                    && new DateTimeOffset(t) >= start.AddMinutes(-2) && new DateTimeOffset(t) <= end)
                .OrderBy(x => x.Match.Groups[1].Value, StringComparer.Ordinal).LastOrDefault();
            return best.Path is null ? (null, null) : (best.Path, int.TryParse(best.Match.Groups[2].Value, NumberStyles.None, CultureInfo.InvariantCulture, out var pid) ? pid : null);
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException) { return (null, null); }
    }
    // ".next": the live log when OFXR's last rename at rotation failed (bridge_flight_logger rotate), audit 2026-12-13.
    [GeneratedRegex(@"^ofxr-bridge-flight-(\d{8}-\d{6})-pid(\d+)(?:\.next)?\.log$", RegexOptions.IgnoreCase)] private static partial Regex OfxrFileRegex();

    /// <summary>Deletes all but the newest <paramref name="keep"/> OFXR flight logs (with their .prev segments) across
    /// the profiles: every DCS start writes one, up to twice its size cap, and only the last flight is read. A log in
    /// use is left alone. Returns how many files were deleted.</summary>
    public static int PruneOfxrLogs(string? profiles, int keep = 8)
    {
        var deleted = 0;
        try
        {
            if (profiles is null || !Directory.Exists(profiles)) return 0;
            var old = Directory.EnumerateDirectories(profiles).Select(d => Path.Combine(d, "ofxr")).Where(Directory.Exists)
                .SelectMany(d => Directory.EnumerateFiles(d, "ofxr-bridge-flight-*.log"))
                .Select(f => (Path: f, Match: OfxrFileRegex().Match(Path.GetFileName(f))))
                .Where(x => x.Match.Success)
                .OrderByDescending(x => x.Match.Groups[1].Value, StringComparer.Ordinal).ThenByDescending(x => x.Path, StringComparer.OrdinalIgnoreCase)
                .Skip(keep).Select(x => x.Path).ToList();
            foreach (var log in old)
                foreach (var file in new[] { OfxrPreviousSegment(log), log })
                    try { if (File.Exists(file)) { File.Delete(file); deleted++; } }
                    catch (Exception e) when (e is IOException or UnauthorizedAccessException) { }
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException) { }
        return deleted;
    }

    /// <summary>Deletes the smooth cursor's diagnostic captures (cursor-capture-&lt;pid&gt;-&lt;n&gt;-*.bmp and -info.txt, OFXR
    /// patch 0011) of all but the newest <paramref name="keep"/> DCS processes across the profiles: with the flight log on,
    /// every DCS start adds up to 8 sets of about 3 MB, and nothing in the app reads them. The newest process's captures
    /// always stay; a file in use is left alone. Returns how many files were deleted.</summary>
    public static int PruneCursorCaptures(string? profiles, int keep = 4)
    {
        var deleted = 0;
        try
        {
            if (profiles is null || !Directory.Exists(profiles)) return 0;
            var old = Directory.EnumerateDirectories(profiles).Select(d => Path.Combine(d, "ofxr")).Where(Directory.Exists)
                .SelectMany(d => new DirectoryInfo(d).EnumerateFiles("cursor-capture-*"))
                .Select(f => (File: f, Match: CursorCaptureRegex().Match(f.Name)))
                .Where(x => x.Match.Success)
                .GroupBy(x => x.File.DirectoryName + "|" + x.Match.Groups[1].Value, StringComparer.OrdinalIgnoreCase)
                .OrderByDescending(g => g.Max(x => x.File.LastWriteTimeUtc)).ThenByDescending(g => g.Key, StringComparer.OrdinalIgnoreCase)
                .Skip(Math.Max(1, keep)).SelectMany(g => g.Select(x => x.File)).ToList();
            foreach (var file in old)
                try { file.Delete(); deleted++; }
                catch (Exception e) when (e is IOException or UnauthorizedAccessException) { }
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException) { }
        return deleted;
    }
    [GeneratedRegex(@"^cursor-capture-(\d+)-\d+-(?:previous\.bmp|current\.bmp|overview\.bmp|info\.txt)$", RegexOptions.IgnoreCase)] private static partial Regex CursorCaptureRegex();

    /// <summary>The flight log records the summary reads (the rest of a log is skipped while reading).</summary>
    internal static bool OfxrKeep(string l) => l.Contains("op=latency_status ", StringComparison.Ordinal) || l.Contains("op=adaptive_switch ", StringComparison.Ordinal) || l.Contains("op=adaptive_throughput result=6 ", StringComparison.Ordinal)
            || l.Contains("op=adaptive_throughput result=1 ", StringComparison.Ordinal) || l.Contains("op=logger ", StringComparison.Ordinal)
            // A fixed 2X <-> 3X change in flight is logged only as this transition (audit 2026-12-13: it was dropped here).
            || l.Contains("op=presenter_transition result=700 ", StringComparison.Ordinal);

    /// <summary>The flight log's summary lines, after those of its .prev segment when that belongs to the same session:
    /// at its size cap OFXR renames the log to &lt;name&gt;.prev.log and starts it again (fork patch 0046), so a long
    /// flight is in both. The segment counts only when its header record names the same process.</summary>
    private static List<string>? OfxrLines(string path, int? pid)
    {
        static bool Keep(string l) => OfxrKeep(l);
        var current = Cached(path, () => ReadLines(path, MaxTail, Keep, CadenceRecord));
        var previous = OfxrPreviousSegment(path);
        // The earlier segment is optional: unreadable or another process's, the summary covers the current one.
        List<string>? earlier = null;
        if (pid is { } p && File.Exists(previous))
            earlier = Safe(() => OfxrHeaderPid(ReadHead(previous, 512)) == p ? Cached(previous, () => ReadLines(previous, MaxTail, Keep, CadenceRecord)) : null);
        return earlier is null ? current : current is null ? earlier : [.. earlier, .. current];
    }

    /// <summary>The record OFXR writes once when adaptive cadence turns on, with the flight's Stop generating preference
    /// (adaptive_switch 13): a log longer than <see cref="MaxTail"/> has it before the part that is read, so it is looked
    /// for there too. Without it the summary would name the default preference, whatever the flight used.</summary>
    private const string CadenceRecord = "op=adaptive_switch result=13 ";

    /// <summary>ofxr-bridge-flight-…-pidN.log → ofxr-bridge-flight-…-pidN.prev.log, the segment OFXR rotated out last.
    /// Only that one is read: in a flight whose log was rotated more than once the earlier segments are gone, and the
    /// summary covers the last two.</summary>
    public static string OfxrPreviousSegment(string path) => Path.Combine(Path.GetDirectoryName(path) ?? "", Path.GetFileNameWithoutExtension(path) + ".prev" + Path.GetExtension(path));

    /// <summary>The process id in a flight log's header record (its first line: op=logger, c = the process id), or null.</summary>
    public static int? OfxrHeaderPid(string head)
    {
        var end = head.IndexOf('\n');
        var m = OfxrHeaderRegex().Match(end < 0 ? head : head[..end]);
        return m.Success && int.TryParse(m.Groups[1].Value, NumberStyles.None, CultureInfo.InvariantCulture, out var pid) ? pid : null;
    }
    [GeneratedRegex(@"\bphase=I op=logger result=-?\d+ dur_us=\d+ a=\d+ b=\d+ c=(\d+)\r?$")] private static partial Regex OfxrHeaderRegex();

    public sealed record OfxrResult(FramegenShare? Share, FrameTimes? Times);

    /// <summary>The flight log ends closed: its last logger record is the close record (op=logger result=0 a=0 b=0 c=0),
    /// which OFXR writes when DCS destroys its last OpenXR instance (fork patch 0065), not followed by a reopen marker
    /// (c=5, a new instance) or a header (a log rotated or started again). A log of a DCS that was killed or hung has
    /// none after its last instance. Lines logged after the close record (DCS logging on) do not reopen it.</summary>
    public static bool OfxrClosed(IEnumerable<string>? lines)
    {
        if (lines is null) return false;
        var closed = false;
        foreach (var line in lines)
            if (OfxrLoggerRegex().Match(line) is { Success: true } m)
                closed = m.Groups[1].Value == "0" && m.Groups[2].Value == "0" && m.Groups[3].Value == "0" && m.Groups[4].Value == "0";
        return closed;
    }
    [GeneratedRegex(@"\bphase=I op=logger result=(-?\d+) dur_us=\d+ a=(\d+) b=(\d+) c=(\d+)\r?$")] private static partial Regex OfxrLoggerRegex();

    /// <summary>latency_status (once a second: result = multiplier, +10 under adaptive control; a = that second's p90 of
    /// max(CPU, GPU) per DCS frame in microseconds) and adaptive_switch (a multiplier change, or adaptive turned on/off).
    /// Under adaptive cadence (Only when needed) the seconds at 1X, 2X and 3X come from adaptive_throughput 6 instead, which
    /// counts the frames each multiplier actually showed: latency_status gives the multiplier cadence aims at, and a DCS
    /// that cannot hold it is shown at 3X while it still says 2X (GitHub #60: "2x 257 s" for a flight at 72/3). Each such
    /// second is shared between the multipliers by the refreshes their frames took. Seconds at a fixed multiplier (no
    /// adaptive control, so no record 6) always count from latency_status.</summary>
    public static OfxrResult? ParseOfxr(IEnumerable<string>? lines)
    {
        if (lines is null) return null;
        int one = 0, two = 0, three = 0, switches = 0; bool adaptive = false, cadence = false; var frames = new List<double>(); var gpuAtOne = new List<double>(); var preference = PassThroughPreference.Steady;
        // adaptive_throughput 1 follows its second's latency_status: whether that second generated frames under adaptive control.
        var cpuGenerating = new List<double>(); var generatingSecond = false;
        double shown1 = 0, shown2 = 0, shown3 = 0; var shownSeconds = 0; int fixed2 = 0, fixed3 = 0;
        // A live change of a fixed multiplier writes presenter_transition 700 c=2 alone; an adaptive decision follows its 700 with
        // an adaptive_switch. A 700 c=2 waits for the next OFXR line to know which it was; the once-a-second records
        // (latency_status, adaptive_throughput) come from another thread and may fall between the two, so up to 3 of them
        // are passed over (review 2026-12-13).
        // keyWindow: once-a-second records left in which a transition or result 4 is the key press's own (0228 logs 228 at
        // the press; the multiplier poll then applies it), counted once with the 228.
        int live = 0, passedOver = 0, keyWindow = 0; var transitionPending = false;
        foreach (var line in lines)
        {
            var m = OfxrLineRegex().Match(line);
            if (!m.Success) continue;
            if (transitionPending)
            {
                var op = m.Groups[1].Value;
                if (op is "latency_status" or "adaptive_throughput" && passedOver < 3) passedOver++;
                else { transitionPending = false; if (op != "adaptive_switch" && keyWindow == 0) live++; }
            }
            if (!long.TryParse(m.Groups[2].Value, NumberStyles.AllowLeadingSign, CultureInfo.InvariantCulture, out var result)
                || !ulong.TryParse(m.Groups[3].Value, NumberStyles.None, CultureInfo.InvariantCulture, out var a)
                || !ulong.TryParse(m.Groups[4].Value, NumberStyles.None, CultureInfo.InvariantCulture, out var b)) continue;
            if (m.Groups[1].Value == "presenter_transition")
            {
                transitionPending = result == 700 && m.Groups[5].Value == "2"; passedOver = 0; continue;
            }
            if (m.Groups[1].Value == "latency_status")
            {
                if (keyWindow > 0) keyWindow--;
                adaptive |= result >= 10;
                // 11 is adaptive cadence at 1X (generation paused at full rate). A fixed multiplier (below 10) is counted
                // apart: adaptive_throughput 6 replaces only the adaptive seconds.
                if (result < 10) { if (result == 2) fixed2++; else if (result == 3) fixed3++; }
                else if (result == 11) one++; else if (result % 10 == 2) two++; else if (result % 10 == 3) three++;
                if (a > 0 && a < 1_000_000) frames.Add(a / 1000.0);
                generatingSecond = result is 12 or 13;
            }
            // adaptive_throughput 6, adaptive cadence's once-a-second record: a = that second's frames at 1X, 2 and 3
            // (16 bits each), b = the p90 of max(CPU, GPU) (low 32 bits) and of the GPU at 1X (high 32 bits), in
            // microseconds. Kept for the seconds that were not at 1X: what held generation on. Other results are not read.
            else if (m.Groups[1].Value == "adaptive_throughput")
            {
                // adaptive_throughput 1, beside each adaptive latency_status: a = that second's p90 of DCS's CPU time per
                // frame, b = of its GPU time, in microseconds. Kept for the seconds that generated frames.
                if (result == 1)
                {
                    if (generatingSecond && a > 0 && a < 1_000_000) cpuGenerating.Add(a / 1000.0);
                    generatingSecond = false;
                    continue;
                }
                if (result != 6) continue;
                cadence = true;
                ulong atOne = a & 0xFFFF, atTwo = (a >> 16) & 0xFFFF, atThree = (a >> 32) & 0xFFFF, generated = atTwo + atThree, gpu = b >> 32;
                if (generated > atOne && gpu > 0 && gpu < 1_000_000) gpuAtOne.Add(gpu / 1000.0);
                // The second as shown: each multiplier's share of the refreshes (a frame at 3X takes three).
                double refreshes = atOne + 2.0 * atTwo + 3.0 * atThree;
                if (refreshes > 0) { shown1 += atOne / refreshes; shown2 += 2.0 * atTwo / refreshes; shown3 += 3.0 * atThree / refreshes; shownSeconds++; }
            }
            // Reason 5 is adaptive control turned on or off; the others change the multiplier between 2 and 3. Adaptive
            // cadence: 8 enters 1X, 9-12 leave it; 13 turns cadence on (a=0) or off (b=0). 14 and up are told-time offset
            // moves and blocked moves (OFXR 0061), not switches; like 8-12, only cadence makes them.
            // Switches are what adaptive control decided. Not counted: 12, 1X left because cadence or generation
            // stopped (the pilot chose a fixed mode in flight, a stall, the session's end: nothing was decided), and 4,
            // the multiplier the pilot chose in flight (the live mode switch writes it as a=old b=new).
            // 228: the frame generation key (OFXR 0228, #68): a = new mode, b = old. The pilot's own change, not cadence's.
            else if (result == 228) { if (a != b) { live++; keyWindow = 2; } }
            // 14-39 are adaptive cadence's; 40-45 are free cadence / frame contract records (dev keys), not a cadence switch.
            else if (result is >= 14 and < 40) cadence = true;
            else if (result == 12) cadence = true;
            else if (result == 4) { if (a != b && keyWindow == 0) live++; }
            else if (result is >= 8 and <= 11) { switches++; cadence = true; }
            else if (result == 13 && a == 0 && b != 0)
            {
                cadence = true;
                // c: the Stop generating preference (0 steady, 1 balanced, 2 prefer refresh; fork patch 0070).
                if (ulong.TryParse(m.Groups[5].Value, NumberStyles.None, CultureInfo.InvariantCulture, out var c) && c <= 2) preference = (PassThroughPreference)(int)c;
            }
            // 13 with a and b both 2 or 3 is cadence moving the session between 3X and 2X; with 0 it only turns cadence on or off.
            else if (result != 5 && result != 4 && a != b && a is 2 or 3 && b is 2 or 3) switches++;
        }
        if (transitionPending && keyWindow == 0) live++;
        if (shownSeconds > 0) { one = (int)Math.Round(shown1); two = (int)Math.Round(shown2); three = (int)Math.Round(shown3); }
        // The seconds at a fixed multiplier stay as latency_status says (a flight at 2X switched to Only when needed later).
        two += fixed2; three += fixed3;
        if (one + two + three == 0 && frames.Count == 0) return null;
        frames.Sort(); gpuAtOne.Sort(); cpuGenerating.Sort();
        return new(one + two + three == 0 ? null : new(two, three, switches, adaptive, one, cadence || one > 0, gpuAtOne.Count == 0 ? null : Percentile(gpuAtOne, .5), preference,
            cpuGenerating.Count == 0 ? null : Percentile(cpuGenerating, .5), live),frames.Count == 0 ? null : new(Percentile(frames, .5), Percentile(frames, .9), frames.Count));
    }
    [GeneratedRegex(@"\bop=(latency_status|adaptive_switch|adaptive_throughput|presenter_transition) result=(-?\d+) dur_us=\d+ a=(\d+) b=(\d+)(?: c=(\d+))?")] private static partial Regex OfxrLineRegex();
    private static double Percentile(List<double> sorted, double q) => Math.Round(sorted[Math.Clamp((int)Math.Ceiling(q * sorted.Count) - 1, 0, sorted.Count - 1)], 1);

    // ---- Cheeky (DLSS 5) -------------------------------------------------------------------------------------------

    private static NeuralState? ReadCheeky(string? bin, DateTimeOffset start, DateTimeOffset end)
    {
        try
        {
            if (bin is null) return null;
            var folder = Path.Combine(bin, "CheekyFoveatedDLSS");
            var standalone = Path.Combine(folder, "CheekyFoveatedDLSS-Standalone.log"); var host = Path.Combine(folder, "CheekyFoveatedDLSS-Host.log");
            bool During(string f) => File.Exists(f) && File.GetLastWriteTimeUtc(f) >= start.UtcDateTime.AddMinutes(-1) && File.GetLastWriteTimeUtc(f) <= end.UtcDateTime.AddMinutes(10);
            if (!During(standalone)) return null;
            // Every session appends to these logs, with the time of day only: the startup markers are kept so only the
            // last session's lines count.
            var runtime = Cached(standalone, () => ReadLines(standalone, 16L * 1024 * 1024, l => IsRuntimeStart(l) || IsNeuralLine(l)));
            var toggles = During(host) ? Cached(host, () => ReadLines(host, 4L * 1024 * 1024, l => IsHostStart(l) || l.Contains("hotkey toggled", StringComparison.Ordinal) || l.Contains("DLSS-NR hotkey ignored: DLSS 5 stopped", StringComparison.Ordinal))) : null;
            var state = ParseCheeky(runtime ?? [], toggles ?? []);
            // Cheeky's "DLSS-NR 310.8" is the contract it speaks, not the file's version: the deployed file's own version is
            // shown when it can be read, otherwise none.
            return state.Version is null ? state : state with { Version = NativeBinary.DeployedNeuralVersion(bin) };
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException) { return null; }
    }

    /// <summary>"DLSS-NR 310.8 feature-18 runtime initialized", DLSS-NR failures, and "DLSS-NR hotkey toggled enabled=yes|no",
    /// counted only after the last startup marker of each log ("Cheeky 0.5.3 Standalone initializing; …" in the runtime
    /// log, "Initializing standalone host" in the host log): every DCS session appends to both files.</summary>
    public static NeuralState ParseCheeky(IEnumerable<string> runtime, IEnumerable<string> host)
    {
        // Only the runtime failing to start, a feature that could not be created and the session latch stop DLSS 5; a
        // rejected frame (a feature or texture cache busy on a resize) or a single failed evaluation is skipped and
        // DLSS 5 goes on with the next frame. A runtime search miss ("error=126") is followed by the next folder; when
        // no folder had the runtime, the last miss is the failure (Cheeky then logs only rejected frames).
        string? version = null, error = null, firstFailure = null, lastSearchMiss = null;
        var wrongRuntime = false; var fatal = false; var active = false; var transient = 0;
        runtime = LastSession(runtime, IsRuntimeStart); host = LastSession(host, IsHostStart);
        foreach (var line in runtime)
        {
            if (!line.Contains("DLSS-NR", StringComparison.Ordinal)) continue;
            var text = line.Length > 40 && line.IndexOf("DLSS-NR", StringComparison.Ordinal) is var at and >= 0 ? line[at..].Trim() : line.Trim();
            if (line.Contains("DLSS-NR runtime search ", StringComparison.Ordinal)) { lastSearchMiss = NeuralErrorRegex().IsMatch(line) ? text : null; continue; }
            // Logged on the first evaluation and every 300th: DLSS 5 produced an image.
            if (line.Contains("DLSS-NR active route=", StringComparison.Ordinal)) { active = true; continue; }
            wrongRuntime |= line.Contains("result=" + Diagnostics.WrongRuntimeResult, StringComparison.OrdinalIgnoreCase);
            if (NeuralInitRegex().Match(line) is { Success: true } init) { version ??= init.Groups[1].Value; lastSearchMiss = null; }
            else if (IsNeuralFatal(line)) { fatal = true; error ??= firstFailure ?? text; }
            else if (line.Contains("DLSS-NR rejected ", StringComparison.Ordinal)) transient++;
            else if (NeuralFailedRegex().IsMatch(line) || NeuralErrorRegex().IsMatch(line)) { transient++; firstFailure ??= text; }
        }
        int toggles = 0; bool? on = null;
        foreach (var line in host)
            if (line.Contains("hotkey toggled enabled=", StringComparison.Ordinal)) { toggles++; on = line.TrimEnd().EndsWith("enabled=yes", StringComparison.Ordinal); }
            // A key press after the latch changes nothing (Cheeky patch): DLSS 5 stays off.
            else if (line.Contains("DLSS-NR hotkey ignored: DLSS 5 stopped", StringComparison.Ordinal)) on = false;
        // Failures without a runtime start are still a failed start (an older log, or a line this parser does not know).
        if (!fatal && version is null && (lastSearchMiss ?? firstFailure) is { } startFailure) { fatal = true; error = startFailure; }
        // The runtime started but DLSS 5 never produced an image, with a failure repeated on every frame (for example
        // "GPU setup failed stage=unsupported output"): that is a failure, not a run.
        if (!fatal && version is not null && !active && firstFailure is not null) { fatal = true; error = firstFailure; }
        if (error is { Length: > 160 }) error = error[..157] + "…";
        // GitHub #56: NVIDIA's runtime refuses every evaluation when the file is another DLSS DLL renamed.
        if (fatal && error is not null && wrongRuntime) error += " " + Diagnostics.WrongRuntimeHint;
        return new(fatal ? "failed" : version is not null ? "ran" : "not-started", version, toggles, on, fatal ? error : null, fatal ? 0 : transient);
    }
    /// <summary>The DLSS-NR lines after which DLSS 5 does not run for the rest of the session.</summary>
    internal static bool IsNeuralFatal(string line) =>
        !line.Contains("DLSS-NR rejected ", StringComparison.Ordinal) // its state= names the last failure, which is not repeated
        && (line.Contains("Init_Ext failed", StringComparison.Ordinal) || line.Contains("incomplete NGX export set", StringComparison.Ordinal)
            || line.Contains("identity import patch failed", StringComparison.Ordinal) || line.Contains("runtime initialization failed", StringComparison.Ordinal)
            || line.Contains("creation failed", StringComparison.Ordinal) || line.Contains("stopped for this session", StringComparison.Ordinal));
    /// <summary>The runtime log lines <see cref="ParseCheeky"/> reads (besides the startup markers).</summary>
    private static bool IsNeuralLine(string line) => line.Contains("DLSS-NR", StringComparison.Ordinal)
        && (line.Contains("runtime initialized", StringComparison.Ordinal) || line.Contains("DLSS-NR rejected ", StringComparison.Ordinal) || IsNeuralFatal(line)
            || line.Contains("DLSS-NR runtime search ", StringComparison.Ordinal) || line.Contains("DLSS-NR active route=", StringComparison.Ordinal)
            || NeuralFailedRegex().IsMatch(line) || NeuralErrorRegex().IsMatch(line));
    /// <summary>Cheeky's line when the DLSS 5 runtime starts; group 1 is the runtime version. Also read by <see cref="Diagnostics"/>.</summary>
    [GeneratedRegex(@"DLSS-NR (\S+) feature-\d+ runtime initialized")] internal static partial Regex NeuralInitRegex();
    /// <summary>The lines after the last line that matches <paramref name="start"/>; all lines when none does (a log
    /// from before the markers, or one whose start is beyond the read limit).</summary>
    private static List<string> LastSession(IEnumerable<string> lines, Func<string, bool> start)
    {
        var list = lines as List<string> ?? lines.ToList();
        var last = list.FindLastIndex(l => start(l));
        return last < 0 ? list : list.GetRange(last + 1, list.Count - last - 1);
    }
    private static bool IsRuntimeStart(string line) => line.Contains("Cheeky ", StringComparison.Ordinal) && line.Contains(" initializing; runtime remains resident", StringComparison.Ordinal);
    private static bool IsHostStart(string line) => line.Contains("Initializing standalone host", StringComparison.Ordinal) || line.Contains("Initializing OptiScaler host", StringComparison.Ordinal);
    [GeneratedRegex(@"\berror=(?!0\b)-?\d+")] private static partial Regex NeuralErrorRegex();
    [GeneratedRegex(@"\b(failed|failure)\b", RegexOptions.IgnoreCase)] private static partial Regex NeuralFailedRegex();

    // ---- CPU Boost ---------------------------------------------------------------------------------------------------

    public sealed record BoostStatus(DateTimeOffset UpdatedAt, int? DcsPid, BoostResult Result);

    /// <summary>status.json of the CPU Boost helper: state, what it changed and restored, its errors.</summary>
    public static BoostStatus? ParseBoostStatus(string json)
    {
        try
        {
            using var doc = JsonDocument.Parse(json);
            var r = doc.RootElement;
            if (!r.TryGetProperty("updatedAt", out var updated) || !updated.TryGetDateTimeOffset(out var at)) return null;
            static string[] List(JsonElement root, string name) => root.TryGetProperty(name, out var e) && e.ValueKind == JsonValueKind.Array ? [.. e.EnumerateArray().Select(x => x.GetString() ?? "")] : [];
            var changed = List(r, "changed");
            var restored = r.TryGetProperty("restored", out var re) && re.ValueKind == JsonValueKind.Number && re.TryGetInt32(out var count) ? count : 0;
            var state = r.TryGetProperty("state", out var st) ? st.GetString() ?? "" : "";
            var pid = r.TryGetProperty("dcsPid", out var p) && p.ValueKind == JsonValueKind.Number && p.TryGetInt32(out var number) ? number : (int?)null;
            // DCS's own priority and affinity are listed first as "DCS (PID n): …"; the rest are other processes moved.
            var moved = changed.Count(c => !c.StartsWith("DCS (PID", StringComparison.Ordinal));
            return new(at, pid, new(state, moved, restored, List(r, "errors")));
        }
        catch (Exception e) when (e is JsonException or InvalidOperationException or FormatException) { return null; }
    }

    // ---- Prefetch fix ------------------------------------------------------------------------------------------------

    /// <summary>The engine optimizations module's DcsQvCullPrefetch.log for the Saved Games folder of
    /// <paramref name="dcsLog"/> (Saved Games\DCS*\Logs\dcs.log → Saved Games\DCS*\Scripts\DcsQvCull).</summary>
    public static string? PrefetchLog(string dcsLog) =>
        ModuleFolderOf(dcsLog) is { } module ? Path.Combine(module, "DcsQvCullPrefetch.log") : null;

    /// <summary>Saved Games\DCS*\Scripts\DcsQvCull for <paramref name="dcsLog"/> (Saved Games\DCS*\Logs\dcs.log); null for
    /// a log with no folder two levels up (one at a drive root).</summary>
    internal static string? ModuleFolderOf(string dcsLog) =>
        Path.GetDirectoryName(Path.GetDirectoryName(Path.GetFullPath(dcsLog))) is { } savedGames ? Path.Combine(savedGames, "Scripts", "DcsQvCull") : null;

    private static PrefetchResult? ReadPrefetch(string? path, DateTimeOffset start, DateTimeOffset end)
    {
        try { return path is not null && File.Exists(path) ? ParsePrefetch(Cached(path, () => ReadLines(path, 8L * 1024 * 1024, l => l.Contains("calls/s=", StringComparison.Ordinal))) ?? [], start, end) : null; }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException) { return null; }
    }

    /// <summary>"2026-10-05 19:41:45 calls/s=22239 skipped=84.2% …" every 10 s, local time, within the session.</summary>
    public static PrefetchResult? ParsePrefetch(IEnumerable<string> lines, DateTimeOffset start, DateTimeOffset end)
    {
        double total = 0, skipped = 0, peak = 0; int reports = 0, active = 0;
        foreach (var line in lines)
        {
            var m = PrefetchRegex().Match(line);
            if (!m.Success || !DateTime.TryParseExact(m.Groups[1].Value, "yyyy-MM-dd HH:mm:ss", CultureInfo.InvariantCulture, DateTimeStyles.AssumeLocal, out var local)) continue;
            var at = new DateTimeOffset(local);
            if (at < start.AddMinutes(-1) || at > end.AddMinutes(1)) continue;
            if (Number(m.Groups[2].Value) is not { } calls || Number(m.Groups[3].Value) is not { } share) continue;
            reports++;
            if (calls <= 0) continue;
            active++; total += calls; skipped += calls * share / 100; peak = Math.Max(peak, calls);
        }
        return reports == 0 ? null : new(active == 0 ? 0 : total / active, peak, total == 0 ? 0 : Math.Round(skipped / total * 100, 1), reports);
    }
    [GeneratedRegex(@"^(\d{4}-\d\d-\d\d \d\d:\d\d:\d\d) calls/s=(\d+(?:\.\d+)?) skipped=(\d+(?:\.\d+)?)%")] private static partial Regex PrefetchRegex();

    // ---- Frame rate held by the runtime ------------------------------------------------------------------------------

    /// <summary>The engine optimizations module's DcsQvCull.log next to <paramref name="dcsLog"/>'s Saved Games folder.</summary>
    public static string? ModuleLog(string dcsLog) =>
        ModuleFolderOf(dcsLog) is { } module ? EngineOptimizations.ModuleLog(module) : null;

    /// <summary>The module log's lines read by the frame-rate hold and the engine row, or null when the log is missing
    /// or belongs to another session.</summary>
    private static List<string>? ReadModuleLog(string? path, DateTimeOffset start, DateTimeOffset end)
    {
        if (path is null || !File.Exists(path)) return null;
        // The module starts its log afresh with each DCS start and stamps lines with the time of day only, so the
        // log belongs to this session when it was last written during it.
        var written = new DateTimeOffset(File.GetLastWriteTimeUtc(path), TimeSpan.Zero);
        if (written < start.AddMinutes(-1) || written > end.AddMinutes(10)) return null;
        return Cached(path, () => ReadLines(path, 8L * 1024 * 1024, IsModuleLine));
    }
    private static bool IsModuleLine(string l) => l.Contains(" perf: fps=", StringComparison.Ordinal) || l.Contains("governor: capped at", StringComparison.Ordinal)
        || l.Contains("loader started", StringComparison.Ordinal) || l.Contains(" features: ", StringComparison.Ordinal)
        || l.Contains(" hotkey: engine optimizations ", StringComparison.Ordinal) || l.Contains(" warmup: ", StringComparison.Ordinal)
        || l.Contains("DriverCommandLists=0", StringComparison.Ordinal) || l.Contains(" audio: ", StringComparison.Ordinal)
        || l.Contains(" dlss repair: summary (", StringComparison.Ordinal) || l.Contains("; create flags 0x", StringComparison.Ordinal);

    /// <summary>"perf: fps=35.4 … verdict=capped 36.0 fps = 72/2 (…)" every 10 s, and "governor: capped at 36.0 fps
    /// (72 Hz / 2)"; only the lines after the last loader start count (one DCS session). Null without reports.</summary>
    public static FrameCap? ParseFrameCap(IEnumerable<string> lines)
    {
        int reports = 0, capped = 0; double? fps = null, hz = null; int? divider = null;
        foreach (var line in lines)
        {
            if (line.Contains("loader started", StringComparison.Ordinal)) { reports = 0; capped = 0; fps = null; hz = null; divider = null; continue; }
            if (GovernorCapRegex().Match(line) is { Success: true } g)
            {
                if (Number(Dot(g.Groups[1].Value)) is { } held && Number(Dot(g.Groups[2].Value)) is { } headset) { fps = held; hz = headset; divider = Divide(g.Groups[3].Value); }
                continue;
            }
            var m = PerfRegex().Match(line);
            if (!m.Success) continue;
            reports++;
            if (!m.Groups[1].Value.Equals("capped", StringComparison.OrdinalIgnoreCase)) continue;
            capped++;
            if (Number(Dot(m.Groups[2].Value)) is { } rate && Number(Dot(m.Groups[3].Value)) is { } refresh) { fps = rate; hz = refresh; divider = Divide(m.Groups[4].Value); }
        }
        return reports == 0 ? null : new(fps, hz, capped, reports, divider);
        // Payloads before R62 wrote numbers in the user's locale ("36,0" in comma-decimal regions).
        static string Dot(string text) => text.Replace(',', '.');
        static int? Divide(string text) => int.TryParse(text, NumberStyles.None, CultureInfo.InvariantCulture, out var n) && n is >= 1 and <= 8 ? n : null;
    }
    [GeneratedRegex(@" perf: fps=\S+ .* verdict=([A-Za-z]+)(?: (\d+(?:[.,]\d+)?) fps = (\d+(?:[.,]\d+)?)/(\d+))?")] private static partial Regex PerfRegex();
    [GeneratedRegex(@"governor: capped at (\d+(?:[.,]\d+)?) fps \((\d+(?:[.,]\d+)?) Hz / (\d+)\)")] private static partial Regex GovernorCapRegex();

    // ---- Engine optimizations in the flight -----------------------------------------------------------------------

    /// <summary>The app's names for the features line's keys (perf_mon.h kFeatName), lower case for a sentence.</summary>
    private static readonly Dictionary<string, string> FeatureNames = new(StringComparer.Ordinal)
    {
        ["AllocSlabs"] = "model data allocator", ["BigPages"] = "large memory pages", ["FrameHeap"] = "frame memory per thread",
        ["TriCounter"] = "statistics counter without lock", ["TaskClock"] = "task queue clock cache", ["TimerCache"] = "streaming timer cache",
        ["TexDedupe"] = "texture streaming dedupe", ["CbSkip"] = "effect constant-buffer skip", ["CostWeights"] = "culling partition by real cost",
        ["PartitionBoost"] = "culling partition boost", ["ShadowInst"] = "faster shadow drawing", ["ShadowBatch"] = "shadow batching",
        ["PlanAsync"] = "shadow planning in parallel", ["ShadowTexSkip"] = "shadow texture skip", ["ShadowRec"] = "multi-threaded shadows",
        ["GBufferRec"] = "multi-threaded G-buffer", ["SplitFilter"] = "redundant state filter", ["Prefetch"] = "terrain prefetch fix",
    };
    private static readonly string[] Recorders = ["ShadowRec", "GBufferRec"];

    /// <summary>The engine optimizations of one DCS start (the lines after the last "loader started"), from "HH:mm:ss.fff
    /// features: N of M configured on; AllocSlabs=on BigPages=idle(waiting) ShadowRec=latched … Prefetch=off(ini)",
    /// "hotkey: engine optimizations OFF | ON | back ON (…)" (the in-flight key, or an ini reload), "warmup: shader variants
    /// compiling …" / "warmup: done after N s (…)" and the GPU line's "DriverCommandLists=0". Null without a features line
    /// (an older module, or a DCS closed before the module reported).</summary>
    public static EngineFlight? ParseEngine(IEnumerable<string> lines)
    {
        var everOn = new HashSet<string>(StringComparer.Ordinal); var latched = new HashSet<string>(StringComparer.Ordinal);
        var configured = new HashSet<string>(StringComparer.Ordinal); var order = new List<string>();
        int conf = -1, toggles = 0, warm = 0; bool warming = false, warmed = false, noLists = false, emulated = false, off = false;
        double offSeconds = 0; TimeSpan? first = null, last = null, offSince = null, previous = null; var day = TimeSpan.Zero;
        foreach (var line in lines)
        {
            if (line.Contains("loader started", StringComparison.Ordinal))
            {
                everOn.Clear(); latched.Clear(); configured.Clear(); order.Clear();
                conf = -1; toggles = warm = 0; warming = warmed = noLists = emulated = off = false; offSeconds = 0; first = last = offSince = previous = null; day = TimeSpan.Zero;
                continue;
            }
            var m = ModuleStampRegex().Match(line);
            if (!m.Success || !TimeSpan.TryParseExact(m.Groups[1].Value, @"hh\:mm\:ss\.fff", CultureInfo.InvariantCulture, out var clock)) continue;
            // Time of day only: a flight across midnight goes on from 23:59 to 00:00.
            if (previous is { } before && clock < before - TimeSpan.FromHours(12)) day += TimeSpan.FromDays(1);
            previous = clock;
            var at = clock + day; first ??= at; last = at;
            var text = m.Groups[2].Value;
            if (FeaturesRegex().Match(text) is { Success: true } f)
            {
                if (!int.TryParse(f.Groups[2].Value, NumberStyles.None, CultureInfo.InvariantCulture, out var count) || count > 64) continue;
                conf = count; configured.Clear();
                var killed = false;
                foreach (Match feature in FeatureStateRegex().Matches(f.Groups[3].Value))
                {
                    var name = feature.Groups[1].Value; var state = feature.Groups[2].Value; var why = feature.Groups[3].Value;
                    if (!order.Contains(name)) order.Add(name);
                    if (state == "off" && why == "ini") continue;
                    configured.Add(name);
                    if (state == "on") everOn.Add(name);
                    else if (state == "latched") latched.Add(name);
                    else if (state == "off" && why == "killswitch") killed = true;
                }
                // Off with the switch before any hotkey line was read (a line beyond the read limit, for example).
                if (killed && !off) { off = true; offSince = at; }
                continue;
            }
            if (EngineHotkeyRegex().Match(text) is { Success: true } h)
            {
                if (h.Groups[1].Value == "OFF") { if (!off) { off = true; offSince = at; } toggles++; }
                else if (off) { off = false; if (offSince is { } since) offSeconds += (at - since).TotalSeconds; offSince = null; }
                continue;
            }
            if (text.StartsWith("warmup: shader variants compiling", StringComparison.Ordinal)) { warming = true; continue; }
            if (WarmupDoneRegex().Match(text) is { Success: true } w)
            {
                warming = false;
                if (Number(w.Groups[1].Value) is { } seconds && seconds is >= 0 and < 86400) { warm += (int)Math.Round(seconds); warmed = true; }
                continue;
            }
            // The GPU line with RecordersEmulatedLists on (automatic on AMD-only graphics): the device has no driver lists, but the recorders
            // run on the ones Windows emulates. A recorder's own "lacks what the recorder needs" line still means they could not.
            if (text.Contains("DriverCommandLists=0 (recorders on emulated lists)", StringComparison.Ordinal)) emulated = true;
            else if (text.Contains("DriverCommandLists=0", StringComparison.Ordinal)) noLists = true;
        }
        if (conf < 0 || first is not { } from || last is not { } to) return null;
        if (off && offSince is { } still) offSeconds += (to - still).TotalSeconds;
        // Without the driver's command lists the recorders never run: said once, not as turned off or not started.
        var unavailable = noLists && configured.Any(Recorders.Contains);
        bool Counted(string name) => !(unavailable && Recorders.Contains(name));
        static string Name(string key) => FeatureNames.TryGetValue(key, out var n) ? n : key;
        var turnedOff = order.Where(n => latched.Contains(n) && Counted(n)).Select(Name).ToArray();
        var notStarted = order.Where(n => configured.Contains(n) && !everOn.Contains(n) && !latched.Contains(n) && Counted(n)).Select(Name).ToArray();
        var on = Math.Min(conf, everOn.Count(n => !latched.Contains(n) && Counted(n)));
        return new(on, conf, turnedOff, notStarted, unavailable, (int)Math.Round(offSeconds), (int)Math.Round((to - from).TotalSeconds), off, toggles,
            warmed ? warm : null, warming, emulated && !unavailable && configured.Any(Recorders.Contains));
    }
    [GeneratedRegex(@"^(\d\d:\d\d:\d\d\.\d{3}) (.*)$")] private static partial Regex ModuleStampRegex();
    [GeneratedRegex(@"^features: (\d+) of (\d+) configured on;(.*)$")] private static partial Regex FeaturesRegex();
    [GeneratedRegex(@"(\w+)=(on|off|latched|idle)(?:\(([^)]*)\))?")] private static partial Regex FeatureStateRegex();
    [GeneratedRegex(@"^hotkey: engine optimizations (?:back )?(ON|OFF)\b")] private static partial Regex EngineHotkeyRegex();
    [GeneratedRegex(@"^warmup: done after (\d+(?:\.\d+)?) s\b")] private static partial Regex WarmupDoneRegex();

    // ---- DLSS improvements in the flight ---------------------------------------------------------------------------

    /// <summary>The parts the summary line names, in its order (<see cref="DlssPart.SummaryName"/>).</summary>
    private static readonly DlssPart[] DlssSummaryParts = [.. DcsVr.Core.DlssParts.All.Where(p => p.SummaryName is not null)];

    /// <summary>The module's "HH:mm:ss.fff dlss repair: summary (why): edge trails on|idle|off, light motion …, wing vapour …,
    /// cockpit glass …; applied=N skipped=N injected=N … toned=N tonemissed=N … faults=N[ lastfault=0x…] lightinj=N
    /// vapourdraws=N vapourdepth=N glassdraws=N[; repair off: …][; injection off: …]" lines, and its "dlss views: create #N
    /// …; create flags 0x…[ (auto exposure forced)]" lines, after the last loader start. Each part's state is found by its
    /// summary name, and the key=value tokens are read wherever they are in the line: a part worked when one of its own
    /// counters (<see cref="DlssPart.LogCounters"/>) is above 0. Unknown tokens are ignored. Null without either line.</summary>
    public static DlssRepairFlight? ParseDlssRepair(IEnumerable<string> lines)
    {
        var worked = new HashSet<string>(StringComparer.Ordinal); var on = new HashSet<string>(StringComparer.Ordinal);
        long repaired = 0, skipped = 0, injected = 0, toned = 0, missed = 0, faults = 0; string? faultText = null; int summaries = 0, created = 0, exposed = 0;
        foreach (var line in lines)
        {
            if (line.Contains("loader started", StringComparison.Ordinal))
            {
                worked.Clear(); on.Clear(); repaired = skipped = injected = toned = missed = faults = 0; faultText = null; summaries = created = exposed = 0;
                continue;
            }
            if (DlssCreateFlagsRegex().Match(line) is { Success: true } cf)
            {
                if (uint.TryParse(cf.Groups[1].Value, NumberStyles.AllowHexSpecifier, CultureInfo.InvariantCulture, out var flags)) { created++; if ((flags & NgxCreateAutoExposure) != 0) exposed++; }
                continue;
            }
            if (DlssSummaryRegex().Match(line) is not { Success: true } m) continue;
            var body = m.Groups[1].Value;
            var states = DlssStateRegexes.Select(r => r.Match(body)).ToArray();
            if (states.Any(s => !s.Success)) continue;
            summaries++;
            // Every key=number in the line, wherever it is (the first of a name counts).
            var counts = new Dictionary<string, long>(StringComparer.Ordinal);
            foreach (Match kv in DlssCountRegex().Matches(body))
                if (long.TryParse(kv.Groups[2].Value, NumberStyles.None, CultureInfo.InvariantCulture, out var v)) counts.TryAdd(kv.Groups[1].Value, v);
            long Get(string key) => counts.TryGetValue(key, out var v) ? v : 0;
            for (var i = 0; i < DlssSummaryParts.Length; i++)
            {
                var part = DlssSummaryParts[i]; var name = part.SummaryName!;
                if (states[i].Groups[1].Value is not ("on" or "idle")) continue;
                on.Add(name);
                if (part.LogCounters.Any(c => Get(c) > 0)) worked.Add(name);
            }
            repaired += Get("applied"); skipped += Get("skipped"); injected += Get("injected"); toned += Get("toned"); missed += Get("tonemissed"); faults += Get("faults");
            // The faults text: what is left of the line without the states and the key=value tokens ("repair off: …", "injection off: …").
            var rest = body;
            foreach (var s in states.OrderByDescending(s => s.Index)) rest = rest.Remove(s.Index, s.Length);
            rest = DlssTokenRegex().Replace(rest, "");
            var text = string.Join("; ", rest.Split(';').Select(x => Regex.Replace(x, @"\s+", " ").Trim(' ', ',')).Where(x => x.Length > 0));
            if (text.Length > 0) faultText = text;
        }
        if (summaries == 0 && created == 0) return null;
        var names = DlssSummaryParts.Select(p => p.SummaryName!).ToArray();
        return new([.. names.Where(worked.Contains)], [.. names.Where(p => on.Contains(p) && !worked.Contains(p))], repaired, skipped, injected,
            toned, missed, faults, faultText, summaries, created, exposed);
    }
    /// <summary>NGX's creation flag for auto exposure (DLSS.Feature.Create.Flags).</summary>
    private const uint NgxCreateAutoExposure = 64;
    [GeneratedRegex(@"dlss repair: summary \([^)]*\): (.*)$")] private static partial Regex DlssSummaryRegex();
    // One per part, in DlssSummaryParts' order: its summary name and state, wherever it is in the line.
    private static readonly Regex[] DlssStateRegexes = [.. DlssSummaryParts.Select(p => new Regex(@"(?<![\w=])" + Regex.Escape(p.SummaryName!) + @" (\w+)\b", RegexOptions.CultureInvariant))];
    [GeneratedRegex(@"(?<![\w.])(\w+)=(\d+)(?![\w.])")] private static partial Regex DlssCountRegex();
    [GeneratedRegex(@"(?<![^\s;,])\w+=[^\s;,]+")] private static partial Regex DlssTokenRegex();
    [GeneratedRegex(@"dlss views: create #\d+.*; create flags 0x([0-9A-Fa-f]{1,8})\b")] private static partial Regex DlssCreateFlagsRegex();

    // ---- Reading ---------------------------------------------------------------------------------------------------

    private static T? Safe<T>(Func<T?> read) where T : class
    {
        try { return read(); }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException) { return null; }
    }

    /// <summary>A finite number, or null: log lines are never trusted to be well formed.</summary>
    private static double? Number(string text) => double.TryParse(text, NumberStyles.Float, CultureInfo.InvariantCulture, out var value) && double.IsFinite(value) ? value : null;

    /// <summary>The parsed value for this file's size and timestamp; parsed again only when the file changes.</summary>
    internal static T? Cached<T>(string path, Func<T?> parse)
    {
        var info = new FileInfo(path);
        if (!info.Exists) return default;
        var key = path + "|" + typeof(T).Name;
        if (Cache.TryGetValue(key, out var hit) && hit.Length == info.Length && hit.Written == info.LastWriteTimeUtc) return (T?)hit.Value;
        var value = parse();
        // Each Pimax pvr_srv_log_<time>.txt is a new path: without a cap the cache would keep every old one. One summary
        // uses about a dozen entries, so past the cap the cache starts over (the next summary parses its files again).
        if (!Cache.ContainsKey(key) && Cache.Count >= CacheLimit) Cache.Clear();
        Cache[key] = (info.Length, info.LastWriteTimeUtc, value);
        return value;
    }
    internal const int CacheLimit = 48;
    internal static int CacheCount => Cache.Count;
    internal static void ClearCache() => Cache.Clear();

    /// <summary>Lines of the last <paramref name="maxBytes"/> of a file that pass <paramref name="keep"/>; the file may
    /// still be written by another process. With <paramref name="earlier"/>, the lines of the part before it that contain
    /// that text (and pass <paramref name="keep"/>) come first: that part is searched as bytes, not read line by line.
    /// The line the last part begins in is then read whole; without <paramref name="earlier"/> it is left out.</summary>
    internal static List<string> ReadLines(string path, long maxBytes, Func<string, bool> keep, string? earlier = null)
    {
        var lines = new List<string>();
        using var stream = new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.ReadWrite | FileShare.Delete, 1 << 16, FileOptions.SequentialScan);
        var skipFirst = stream.Length > maxBytes;
        string? begun = null;
        if (skipFirst && !string.IsNullOrEmpty(earlier)) begun = EarlierLines(stream, stream.Length - maxBytes, earlier, keep, lines);
        else if (skipFirst) stream.Seek(-maxBytes, SeekOrigin.End);
        using var reader = new StreamReader(stream, System.Text.Encoding.UTF8, detectEncodingFromByteOrderMarks: true, 1 << 16);
        if (skipFirst && reader.ReadLine() is { } rest && begun is not null && (begun + rest).TrimEnd('\r') is var whole && keep(whole)) lines.Add(whole);
        while (reader.ReadLine() is { } line) if (keep(line)) lines.Add(line);
        return lines;
    }
    /// <summary>Reads <paramref name="stream"/> from its start to <paramref name="end"/> and adds the whole lines that
    /// contain <paramref name="text"/>. Returns the start of the line that goes on past <paramref name="end"/> (empty when
    /// a line begins there; null when it is too long to be a record), leaving the stream at <paramref name="end"/>.</summary>
    private static string? EarlierLines(FileStream stream, long end, string text, Func<string, bool> keep, List<string> lines)
    {
        const int Block = 1 << 20, LongestLine = 1 << 16;
        var needle = System.Text.Encoding.UTF8.GetBytes(text);
        var buffer = new byte[Block + LongestLine]; var kept = 0; long position = 0;
        // The open line lost its start: it was longer than any record, and what follows up to its end is not a line.
        var broken = false;
        stream.Seek(0, SeekOrigin.Begin);
        while (position < end)
        {
            var read = stream.Read(buffer, kept, (int)Math.Min(Block, end - position));
            if (read <= 0) break;
            position += read;
            var filled = buffer.AsSpan(0, kept + read);
            var lastBreak = filled.LastIndexOf((byte)'\n');
            var complete = filled[..(lastBreak + 1)];
            var from = broken ? complete.IndexOf((byte)'\n') + 1 : 0;
            while (from < complete.Length)
            {
                var hit = complete[from..].IndexOf(needle);
                if (hit < 0) break;
                hit += from;
                var start = complete[..hit].LastIndexOf((byte)'\n') + 1; var stop = hit + complete[hit..].IndexOf((byte)'\n');
                var line = System.Text.Encoding.UTF8.GetString(complete[start..stop]).TrimEnd('\r');
                if (keep(line)) lines.Add(line);
                from = stop + 1;
            }
            if (lastBreak >= 0) broken = false;
            // The unfinished line goes on in the next block.
            var open = filled[(lastBreak + 1)..];
            if (open.Length > LongestLine) { broken = true; kept = 0; continue; }
            open.CopyTo(buffer); kept = open.Length;
        }
        return broken ? null : System.Text.Encoding.UTF8.GetString(buffer, 0, kept);
    }
    private static string ReadHead(string path, int bytes) => SharedFile.ReadHead(path, bytes);
    private static string ReadTail(string path, int bytes) => SharedFile.ReadTail(path, bytes);
}
