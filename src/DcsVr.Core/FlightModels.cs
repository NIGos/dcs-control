using System.Globalization;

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
    EngineFlight? Engine = null, AudioStatus? Audio = null, DlssRepairFlight? DlssRepair = null, bool FramegenLog = false, DcsFrameRate? DcsRate = null)
{
    // FramegenLog: OFXR wrote a log in this session. With no Framegen it generated nothing: Native all the time.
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
/// <param name="SecondsNative">Seconds in Native, between presses of the frame generation key: OFXR writes no
/// once-a-second record there.</param>
public sealed record FramegenShare(int Seconds2x, int Seconds3x, int Switches, bool Adaptive, int Seconds1x = 0, bool Cadence = false, double? GpuAt1xMs = null,
    PassThroughPreference Preference = PassThroughPreference.Steady, double? CpuGeneratingMs = null, int LiveChanges = 0, int SecondsNative = 0)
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
/// <summary>The frames DCS itself drew, without generated ones, from the engine module's report every 10 s: the median
/// and the rate the slowest tenth of the reports stayed under. Known on every headset, unlike <see cref="HeadsetFrames"/>.</summary>
public sealed record DcsFrameRate(double Fps, double SlowFps, int Reports);
/// <param name="State">"ran", "not-started" or "failed".</param>
/// <param name="Rejected">Logged DLSS-NR frames skipped while DLSS 5 kept running (Cheeky logs the first 8, then powers of two).</param>
public sealed record NeuralState(string State, string? Version, int Toggles, bool? OnAtExit, string? Error, int Rejected = 0);
/// <param name="State">The helper's last word: "active" while DCS runs and until it has put everything back, then "restored".</param>
/// <param name="CpuBoost">False when the helper ran only for Free VRAM, the monitor or the desktop Tobii; null from an older helper.</param>
public sealed partial record BoostResult(string State, int Moved, int Restored, IReadOnlyList<string> Errors, bool? CpuBoost = null)
{
    /// <summary>The errors in a few words for the last flight's row: the programs that need administrator rights by name (only
    /// where the helper itself says so), everything else as the helper wrote it. Null without errors.</summary>
    public string? Problems
    {
        get
        {
            var rights = Errors.Where(e => e.Contains("administrator rights", StringComparison.Ordinal)).ToList();
            var names = rights.Select(e => ProgramName().Match(e) is { Success: true } m ? m.Groups[1].Value : null).OfType<string>().Distinct(StringComparer.OrdinalIgnoreCase).ToList();
            var parts = Errors.Except(rights.Where(e => ProgramName().IsMatch(e))).ToList();
            if (names.Count > 0) parts.Insert(0, $"{string.Join(", ", names)} may need administrator rights");
            return parts.Count == 0 ? null : string.Join(" · ", parts.Select(p => p.TrimEnd('.')));
        }
    }
    // "msedge (PID 12): Access is denied. (...)" and "Close msedge (PID 12): ...".
    [System.Text.RegularExpressions.GeneratedRegex(@"^(?:Close )?(.+?) \(PID \d+\)")] private static partial System.Text.RegularExpressions.Regex ProgramName();
}
/// <param name="AverageCallsPerSecond">Average over the 10 s reports with any calls.</param>
/// <param name="SkippedPercent">Share of all calls the fix skipped, weighted by calls.</param>
/// <summary>Quad Views' "Eye tracking is supported" or "is not supported" for the last session.</summary>
/// <param name="NoGaze">Supported, but no gaze ever came: SteamVR offers eye tracking for every headset, with an eye tracker or not.</param>
/// <param name="GazeCame">A gaze came. Neither this nor NoGaze: the log does not say.</param>
public sealed record EyeTrackingState(bool Supported, bool NoGaze = false, bool GazeCame = false);
public sealed record PrefetchResult(double AverageCallsPerSecond, double PeakCallsPerSecond, double SkippedPercent, int Reports);
/// <summary>How long the frame rate was held by the headset runtime (Virtual Desktop's or Meta's motion smoothing at
/// half the refresh rate, for example), from the engine optimizations module's 10 s performance reports. While held,
/// neither CPU nor GPU is the limit and no optimization can raise the frame rate.</summary>
/// <param name="Fps">The rate it was held at, when the module named it (36 for 72 Hz / 2); null otherwise.</param>
/// <param name="RefreshHz">The headset refresh rate it was derived from; null when not named.</param>
/// <param name="Divider">Refresh rate / held rate (2 for 72 Hz / 2); 1 is DCS at the full refresh rate, not a hold.</param>
/// <param name="CappedReports">Reports the module judged capped.</param>
/// <param name="Reports">All reports of the session.</param>
/// <param name="GpuReports">Reports in which the graphics card was the limit.</param>
public sealed record FrameCap(double? Fps, double? RefreshHz, int CappedReports, int Reports, int? Divider = null, int GpuReports = 0)
{
    public double Share => Reports == 0 ? 0 : (double)CappedReports / Reports;
    /// <summary>The same hold judged against the headset's known rate: the module names the most common one that fits (60 as
    /// 120 / 2 on a headset at 60 Hz). Unchanged without a rate, or when the held rate is no fraction of it.</summary>
    public FrameCap On(double? headsetHz)
    {
        if (headsetHz is not > 0 || Fps is not > 0) return this;
        var times = headsetHz.Value / Fps.Value; var whole = (int)Math.Round(times);
        return whole is >= 1 and <= 8 && Math.Abs(times - whole) <= .02 * whole ? this with { RefreshHz = Math.Round(headsetHz.Value), Divider = whole } : this;
    }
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

/// <param name="WrappedBy">The program that wrapped DCS's D3D11 device ("ReShade", else its DLL's name), with a
/// recorder that never ran because of it; null otherwise.</param>
public sealed record EngineFlight(int On, int Configured, IReadOnlyList<string> TurnedOff, IReadOnlyList<string> NotStarted, bool RecordersUnavailable,
    int OffSeconds, int Seconds, bool OffAtExit, int Toggles, int? WarmupSeconds, bool WarmupUnfinished, bool RecordersEmulated = false, string? WrappedBy = null)
{
    /// <summary>Why the recorders stayed off, for the engine row; null without a wrapper or when both ran.</summary>
    public string? WrapperNote => WrappedBy is null ? null : $"{WrappedBy} is loaded in DCS and keeps some multi-threaded parts off";
}
