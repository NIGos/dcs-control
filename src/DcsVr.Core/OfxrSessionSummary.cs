using System.Globalization;
using System.Text;
using System.Text.RegularExpressions;

namespace DcsVr.Core;

/// <summary>Something OFXR's flight log recorded a number of times, with when it first and last happened (time since
/// the log started).</summary>
public sealed record OfxrEventCount(string What, long Count, TimeSpan First, TimeSpan Last);

/// <summary>DCS frames that took far longer than their neighbours, and how DCS's render thread spent them (OFXR's
/// stall_note records, GitHub #86).</summary>
/// <param name="Stalled">Frames over 1.5 times the median of the 21 before them and over 5 ms more, of <paramref name="Frames"/>.</param>
/// <param name="Time">Those frames' own time together; <paramref name="Running"/> is the part of it the thread ran.</param>
/// <param name="SawRunning">Samples inside such frames that found the thread running; ready (it wanted a core and had
/// none); waiting.</param>
/// <param name="WaitKind">The kind of wait most of the waiting samples saw; null without one.</param>
public sealed record OfxrStalls(long Frames, long Stalled, TimeSpan Time, TimeSpan Running, long SawRunning, long SawReady, long SawWaiting, string? WaitKind);

/// <summary>What Fast head-turn compensation did (OFXR's edge_lead records, docs/EDGE_LEAD.md), while it was on.</summary>
/// <param name="Views">Display times DCS asked its views for; <paramref name="Turned"/> of them turned ahead, by <paramref name="MostDegrees"/> at most.</param>
/// <param name="NoSpaces">The runtime gave no spaces to ask for the head in: nothing is turned.</param>
public sealed record OfxrEdgeLead(long Views, long Turned, double MostDegrees, bool NoSpaces);

/// <summary>The whole OFXR flight log of the last session (both parts when OFXR rotated it), boiled down for a report.</summary>
/// <param name="Started">The log's start, local time (from its file name).</param>
/// <param name="StartMissing">The session's first part is gone: OFXR rotated the log more than once.</param>
/// <param name="Closed">The log ends with OFXR's close record (DCS closed its OpenXR session normally).</param>
/// <param name="RefreshHz">The headset's refresh rate: OFXR's hand-overs per second (median over the seconds).</param>
/// <param name="RefreshDrops">The headset's refresh rate dropped mid-session (presenter_transition 409).</param>
/// <param name="LateFrames">Hand-overs to the headset that came late (submission_timing 1, every kind).</param>
/// <param name="Busy">Pairs refused as busy (synthesis_busy 1): the frame went out without generated frames.</param>
/// <param name="OffsetDrops">The 2X release offset dropped to zero by its guard (presenter_transition 804).</param>
/// <param name="OffsetStepsRefused">Release offset steps the guard did not take (presenter_transition 805's a).</param>
/// <param name="OffsetPaused">The release offset not slept while frames did not fit (presenter_transition 806).</param>
/// <param name="GuardOff">ofxr_bridge.ini turns the release offset guard off (release_offset_guard=0).</param>
public sealed record OfxrSessionReport(DateTime? Started, TimeSpan Length, bool StartMissing, bool Closed, int Parts, long Records,
    FramegenShare? Share, int? RefreshHz, long RefreshDrops, long LateFrames, long HandOvers, OfxrEventCount? Busy,
    long OffsetDrops, long OffsetStepsRefused, long OffsetPaused, bool GuardOff,
    IReadOnlyList<OfxrEventCount> Errors, IReadOnlyList<OfxrEventCount> Warnings, OfxrStalls? Stalls = null, OfxrEdgeLead? EdgeLead = null);

public static partial class Diagnostics
{
    [GeneratedRegex(@"^seq=\d+ ms=(?<ms>\d+(?:\.\d+)?) tid=\d+ phase=(?<phase>\w) op=(?<op>\w+) result=(?<result>-?\d+) dur_us=\d+ a=(?<a>\d+) b=(?<b>\d+) c=(?<c>\d+)")]
    private static partial Regex OfxrRecordRegex();
    [GeneratedRegex(@"^ofxr-bridge-flight-(\d{8}-\d{6})-pid\d+", RegexOptions.IgnoreCase)] private static partial Regex OfxrStartRegex();

    private static readonly object OfxrCacheLock = new();
    private static (string Key, OfxrSessionReport? Report)? ofxrCache;

    /// <summary>Reads the newest OFXR flight log under <paramref name="profileFolder"/> (the applied profile) from its first
    /// line to its last, with the part OFXR rotated out before it when that belongs to the same DCS process. Null without
    /// a log. The result is kept while the files stay the same, so the Help page can ask again cheaply.</summary>
    public static OfxrSessionReport? ReadOfxrSession(string? profileFolder)
    {
        var log = OfxrFlightLogs(profileFolder).FirstOrDefault(f => !f.Name.EndsWith(".prev.log", StringComparison.OrdinalIgnoreCase));
        if (log is null) return null;
        try
        {
            var parts = new List<string>();
            var previous = LastFlight.OfxrPreviousSegment(log.FullName);
            var pid = LastFlight.OfxrHeaderPid(SharedFile.ReadHead(log.FullName, 512));
            if (pid is not null && File.Exists(previous) && LastFlight.OfxrHeaderPid(SharedFile.ReadHead(previous, 512)) == pid) parts.Add(previous);
            parts.Add(log.FullName);
            var key = string.Join("|", parts.Select(p => new FileInfo(p)).Select(f => $"{f.FullName}:{f.Length}:{f.LastWriteTimeUtc.Ticks}"));
            lock (OfxrCacheLock) if (ofxrCache is { } cached && cached.Key == key) return cached.Report;
            var started = OfxrStartRegex().Match(log.Name) is { Success: true } m
                && DateTime.TryParseExact(m.Groups[1].Value, "yyyyMMdd-HHmmss", CultureInfo.InvariantCulture, DateTimeStyles.None, out var at) ? at : (DateTime?)null;
            var report = ParseOfxrSession(parts.Select(ReadAllShared).ToList(), started, OfxrGuardOff(Path.Combine(log.DirectoryName ?? "", LiveSettings.FlowFile)));
            lock (OfxrCacheLock) ofxrCache = (key, report);
            return report;
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException) { return null; }
    }

    /// <summary>Every line of a file another program may be writing.</summary>
    private static IEnumerable<string> ReadAllShared(string path)
    {
        using var stream = SharedFile.Open(path);
        using var reader = new StreamReader(stream, Encoding.UTF8, true);
        while (reader.ReadLine() is { } line) yield return line;
    }

    /// <summary>ofxr_bridge.ini's [ofxr] release_offset_guard=0 (OFXR's default is on).</summary>
    internal static bool OfxrGuardOff(string ini)
    {
        try { return File.Exists(ini) && IniFile.Parse(IniFile.Decode(File.ReadAllBytes(ini))).TryGetValue("ofxr.release_offset_guard", out var v) && v.Trim() == "0"; }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException) { return false; }
    }

    /// <summary>The report from the log's parts, oldest first, each read to its end. Errors are failed calls (an end
    /// record with a negative result) and a failed log wrap; warnings are the log losing lines, the refresh rate dropping,
    /// frame generation not applied to a frame, a picture too large for the card's optical flow, and the GPU not finishing a
    /// frame within a second.</summary>
    public static OfxrSessionReport ParseOfxrSession(IReadOnlyList<IEnumerable<string>> parts, DateTime? started = null, bool guardOff = false)
    {
        var kept = new List<string>();
        var errors = new Dictionary<string, (long Count, double First, double Last)>(StringComparer.Ordinal);
        var warnings = new Dictionary<string, (long Count, double First, double Last)>(StringComparer.Ordinal);
        static void Add(Dictionary<string, (long Count, double First, double Last)> into, string what, double ms, long count = 1) =>
            into[what] = into.TryGetValue(what, out var e) ? (e.Count + count, e.First, ms) : (count, ms, ms);
        double? firstMs = null; double lastMs = 0; long records = 0, late = 0, handOvers = 0, drops = 0, refused = 0, paused = 0, refreshDrops = 0;
        long busy = 0; double busyFirst = 0, busyLast = 0;
        OfxrEdgeLead? edges = null, edgesNow = null; // the counts begin again with each change of the keys
        var perSecond = new List<long>();
        long frames = 0, stalled = 0, stalledUs = 0, stalledRunUs = 0, sawRunning = 0, sawReady = 0, sawWaiting = 0;
        var waits = new Dictionary<string, int>(StringComparer.Ordinal);
        foreach (var part in parts)
            foreach (var line in part)
            {
                if (OfxrRecordRegex().Match(line) is not { Success: true } m) continue;
                records++;
                var ms = double.Parse(m.Groups["ms"].Value, CultureInfo.InvariantCulture);
                firstMs ??= ms; lastMs = Math.Max(lastMs, ms);
                if (LastFlight.OfxrKeep(line)) kept.Add(line);
                var op = m.Groups["op"].Value; var phase = m.Groups["phase"].Value;
                if (!long.TryParse(m.Groups["result"].Value, NumberStyles.AllowLeadingSign, CultureInfo.InvariantCulture, out var result)
                    || !ulong.TryParse(m.Groups["a"].Value, NumberStyles.None, CultureInfo.InvariantCulture, out var a)
                    || !ulong.TryParse(m.Groups["b"].Value, NumberStyles.None, CultureInfo.InvariantCulture, out var b)
                    || !ulong.TryParse(m.Groups["c"].Value, NumberStyles.None, CultureInfo.InvariantCulture, out var c)) continue;
                static long Sum16(ulong v) => (long)((v & 0xFFFF) + ((v >> 16) & 0xFFFF) + ((v >> 32) & 0xFFFF) + ((v >> 48) & 0xFFFF));
                switch (op)
                {
                    case "submission_timing" when result == 1:
                        var total = Sum16(a); handOvers += total; late += Sum16(b);
                        if (total > 0) perSecond.Add(total);
                        break;
                    case "synthesis_busy" when result == 1:
                        if (busy++ == 0) busyFirst = ms;
                        busyLast = ms;
                        break;
                    case "presenter_transition":
                        if (result == 804) drops++;
                        else if (result == 805) refused += (long)Math.Min(a, int.MaxValue);
                        else if (result == 806) paused++;
                        else if (result == 409) { refreshDrops++; Add(warnings, "the headset's refresh rate dropped", ms); }
                        break;
                    case "logger":
                        if (c == 3 && a > 0) Add(warnings, "log lines lost (the disk was too slow)", ms, (long)Math.Min(a, int.MaxValue));
                        else if (c == 4 && a > 0) Add(warnings, "log lines unfinished at exit", ms, (long)Math.Min(a, int.MaxValue));
                        else if (c == 2 && result < 0) Add(errors, "the log could not start a new part (" + ResultText(result) + ")", ms);
                        break;
                    case "stall_note" when result == 9:
                        frames += (long)(a & 0xFFFFFFFF); stalled += (long)(a >> 32);
                        stalledUs += (long)(b & 0xFFFFFFFF); stalledRunUs += (long)(b >> 32);
                        sawRunning += (long)(c & 0xFFFF); sawReady += (long)((c >> 16) & 0xFFFF); sawWaiting += (long)((c >> 32) & 0xFFFF);
                        break;
                    case "stall_note" when result == 2 && (a & 0xFF) == 5:
                        var kind = WaitText((int)((a >> 8) & 0xFF));
                        waits[kind] = waits.GetValueOrDefault(kind) + 1;
                        break;
                    case "edge_lead" when result == 1:
                        edges = edgesNow ?? edges;
                        edgesNow = (a & 0xFFFF) == 1 ? new(edges?.Views ?? 0, edges?.Turned ?? 0, edges?.MostDegrees ?? 0, (c & 4) != 0) : null;
                        break;
                    case "edge_lead" when result == 2 && edgesNow is not null:
                        edgesNow = new((edges?.Views ?? 0) + (long)(a & 0xFFFFFFFF), (edges?.Turned ?? 0) + (long)(a >> 32), Math.Max(edges?.MostDegrees ?? 0, (b >> 32) / 1000.0), edgesNow.NoSpaces);
                        break;
                    case "foveated_mode" when result == 2:
                        Add(warnings, "frame generation not applied to a frame", ms);
                        break;
                    case "live_settings" when result == 6:
                        Add(warnings, SmallerFlowText(a, c), ms);
                        break;
                    case "frame_gpu" when c == 1:
                        Add(warnings, "the GPU did not finish a frame within 1 s", ms);
                        break;
                }
                if (phase == "E" && result < 0) Add(errors, op + " failed (" + ResultText(result) + ")", ms);
            }
        perSecond.Sort();
        var share = LastFlight.ParseOfxr(kept)?.Share;
        var first = firstMs ?? 0;
        static List<OfxrEventCount> List(Dictionary<string, (long Count, double First, double Last)> d) =>
            d.OrderByDescending(p => p.Value.Count).Select(p => new OfxrEventCount(p.Key, p.Value.Count, TimeSpan.FromMilliseconds(p.Value.First), TimeSpan.FromMilliseconds(p.Value.Last))).ToList();
        return new(started, TimeSpan.FromMilliseconds(Math.Max(0, lastMs - first)), first > 5000, LastFlight.OfxrClosed(kept), parts.Count, records, share,
            perSecond.Count == 0 ? null : (int)perSecond[perSecond.Count / 2], refreshDrops, late, handOvers,
            busy == 0 ? null : new("busy refusals", busy, TimeSpan.FromMilliseconds(busyFirst), TimeSpan.FromMilliseconds(busyLast)),
            drops, refused, paused, guardOff, List(errors), List(warnings),
            frames == 0 ? null : new(frames, stalled, TimeSpan.FromMicroseconds(stalledUs), TimeSpan.FromMicroseconds(stalledRunUs), sawRunning, sawReady, sawWaiting,
                waits.Count == 0 ? null : waits.OrderByDescending(w => w.Value).ThenBy(w => w.Key, StringComparer.Ordinal).First().Key), edgesNow ?? edges);
    }

    /// <summary>The card's optical flow does not take the picture at the chosen Motion resolution (RTX 20 cards): what OFXR
    /// used instead. asked: percent asked for and used (0: none fits); largest: width and height the card takes.</summary>
    private static string SmallerFlowText(ulong asked, ulong largest)
    {
        var limit = string.Create(CultureInfo.InvariantCulture, $"the graphics card's optical flow takes at most {largest >> 32} x {largest & 0xFFFFFFFF} pixels");
        var used = (asked >> 8) & 0xFF;
        return used == 0 ? $"FidelityFX used instead of NVIDIA Optical Flow ({limit})"
            : string.Create(CultureInfo.InvariantCulture, $"Motion resolution {used} % used instead of {asked & 0xFF} % ({limit})");
    }

    /// <summary>Windows' reason for a thread's wait (KWAIT_REASON) in words.</summary>
    private static string WaitText(int reason) => reason switch
    {
        4 or 11 => "asleep",
        0 or 6 or 7 or 13 => "for a signal",
        37 => "for a lock",
        1 or 2 or 8 or 9 or 18 or 19 => "for memory",
        _ => "of kind " + reason.ToString(CultureInfo.InvariantCulture),
    };

    /// <summary>An OpenXR result as a number (-2), a Windows error code in its usual hexadecimal form (0x887A0005).</summary>
    private static string ResultText(long result) => result < -100000 ? "0x" + ((uint)(int)result).ToString("X8", CultureInfo.InvariantCulture) : result.ToString(CultureInfo.InvariantCulture);

    /// <summary>Frame generation would smear: on in VR over DCS's DLSS image with no DLSS improvement on (GitHub #79). The
    /// rule of Checks' fg-dlss-improvements-off warning, shared with the diagnostic summary.</summary>
    public static bool FrameGenSmearRisk(VrProfile profile, bool? dcsUsesDlss) =>
        !profile.Desktop && profile.FrameGen != FrameGeneration.Off && dcsUsesDlss == true && !profile.UsesAnyDlssImprovement;

    /// <summary>The report as a few short lines for summary.txt and the Copy text: what the applied profile asked for
    /// (frame generation, DLSS improvements, the smearing warning), then what the whole log says. Numbers and times only:
    /// no paths, names or anything else from the PC.</summary>
    public static string FormatOfxrSession(OfxrSessionReport? report, VrProfile? applied = null, bool? dcsUsesDlss = null)
    {
        var text = new StringBuilder("Frame generation, last session (whole OFXR log):\n");
        void Line(string s) => text.Append("  ").Append(s).Append('\n');
        var p = applied?.ForLaunch();
        if (p is not null)
        {
            var fg = p.FrameGen == FrameGeneration.Off ? "off"
                : (p.FrameGen == FrameGeneration.Nvidia ? "NVIDIA" : "FidelityFX") + ", " + (p.FrameGenFactor == VrProfile.FrameGenAuto ? "Auto" : p.FrameGenFactor == VrProfile.FrameGenNative ? "Native" : $"{p.FrameGenFactor}X");
            var parts = DlssParts.All.Where(x => p.UsesDlssImprovements && x.Get(p)).Select(x => x.Label).ToList();
            Line($"Settings: frame generation {fg}; DLSS improvements {(parts.Count == 0 ? "off" : "on (" + string.Join(", ", parts) + ")")}"
                + (dcsUsesDlss is { } d ? $"; DCS upscaling {(d ? "DLSS" : "not DLSS")}" : "") + ".");
            if (FrameGenSmearRisk(p, dcsUsesDlss))
                Line("!! DLSS improvements are off with frame generation: trails behind canopy frames and aircraft can smear when you turn.");
        }
        if (report is null) { Line("No OFXR log for the applied profile yet."); return text.ToString(); }
        string Clock(TimeSpan offset) => report.Started is { } s ? (s + offset).ToString("HH:mm:ss", CultureInfo.InvariantCulture) : "+" + Minutes(offset);
        string When(OfxrEventCount e) => e.Count == 1 || e.First == e.Last ? "at " + Clock(e.First) : $"first {Clock(e.First)}, last {Clock(e.Last)}";
        Line((report.Started is { } start ? $"Started {start.ToString("yyyy-MM-dd HH:mm", CultureInfo.InvariantCulture)}, lasted " : "Lasted ") + Minutes(report.Length)
            + (report.Closed ? "; closed normally" : "; no close record (DCS crashed, was ended, or is still running)")
            + (report.StartMissing ? "; the start of the session is no longer in the log" : "") + ".");
        if (report.Share is { } s)
        {
            var mode = s.Cadence ? "only when needed" : s.Adaptive ? "Auto (2X or 3X)" : s.Seconds2x > 0 && s.Seconds3x > 0 ? "2X and 3X" : s.Seconds3x > 0 ? "3X" : "2X";
            var times = new List<string>();
            if (s.Seconds2x > 0) times.Add("2X " + Minutes(TimeSpan.FromSeconds(s.Seconds2x)));
            if (s.Seconds3x > 0) times.Add("3X " + Minutes(TimeSpan.FromSeconds(s.Seconds3x)));
            if (s.Seconds1x > 0) times.Add("no generated frames " + Minutes(TimeSpan.FromSeconds(s.Seconds1x)));
            Line($"Mode: {mode}; {string.Join(", ", times)}" + (s.Switches > 0 ? $"; {s.Switches} automatic switches" : "") + (s.LiveChanges > 0 ? "; changed " + Times(s.LiveChanges) + " in flight" : "") + ".");
        }
        else Line("Mode: no frame generation in this log.");
        Line(report.RefreshHz is { } hz ? $"Refresh rate: about {hz} Hz" + (report.RefreshDrops > 0 ? "; dropped " + Times(report.RefreshDrops) : "") + "." : "Refresh rate: not in this log.");
        if (report.HandOvers > 0)
            Line(string.Create(CultureInfo.InvariantCulture, $"Late frames: {report.LateFrames:N0} of {report.HandOvers:N0} ({100.0 * report.LateFrames / report.HandOvers:0.0} %)."));
        Line(report.Busy is { } busy ? string.Create(CultureInfo.InvariantCulture, $"Busy refusals: {busy.Count:N0} ({When(busy)}).") : "Busy refusals: none.");
        if (report.Stalls is { } stalls)
            Line(stalls.Stalled == 0 ? string.Create(CultureInfo.InvariantCulture, $"Stalled DCS frames: none of {stalls.Frames:N0}.")
                : string.Create(CultureInfo.InvariantCulture, $"Stalled DCS frames: {stalls.Stalled:N0} of {stalls.Frames:N0} ({100.0 * stalls.Stalled / stalls.Frames:0.0} %), {stalls.Time.TotalSeconds:0.0} s; DCS's render thread ran {100.0 * stalls.Running.Ticks / Math.Max(1, stalls.Time.Ticks):0} % of it; samples: running {stalls.SawRunning}, no free core {stalls.SawReady}, waiting {stalls.SawWaiting}")
                    + (stalls.WaitKind is { } wait ? $" (mostly {wait})" : "") + ".");
        if (report.EdgeLead is { } edges)
            Line(edges.NoSpaces ? "Fast head-turn compensation: on, but the headset's runtime gave no way to ask for the head. No view was turned."
                : string.Create(CultureInfo.InvariantCulture, $"Fast head-turn compensation: {edges.Turned:N0} of {edges.Views:N0} views turned ahead, by {edges.MostDegrees:0.0} degrees at most."));
        var offset = new List<string> { report.GuardOff ? "guard off" : "guard on" };
        if (report.OffsetDrops > 0) offset.Add("dropped to zero " + Times(report.OffsetDrops));
        if (report.OffsetStepsRefused > 0) offset.Add($"{report.OffsetStepsRefused} steps refused");
        if (report.OffsetPaused > 0) offset.Add("paused " + Times(report.OffsetPaused) + " while frames did not fit");
        if (offset.Count == 1) offset.Add("no changes");
        Line("Release offset: " + string.Join("; ", offset) + ".");
        void Events(string title, IReadOnlyList<OfxrEventCount> list)
        {
            if (list.Count == 0) { Line(title + ": none."); return; }
            Line(title + ":");
            foreach (var e in list.Take(6)) Line(string.Create(CultureInfo.InvariantCulture, $"  {e.What}: {e.Count:N0} ({When(e)})"));
            if (list.Count > 6) Line($"  and {list.Count - 6} more kinds");
        }
        Events("Errors", report.Errors);
        Events("Warnings", report.Warnings);
        return text.ToString();
    }

    private static string Times(long n) => n == 1 ? "once" : n == 2 ? "twice" : n.ToString("N0", CultureInfo.InvariantCulture) + " times";

    /// <summary>"47 min", "1 h 05 min", "under 1 min".</summary>
    private static string Minutes(TimeSpan span)
    {
        var minutes = (int)Math.Round(span.TotalMinutes);
        return minutes < 1 ? "under 1 min" : minutes < 60 ? $"{minutes} min" : $"{minutes / 60} h {minutes % 60:00} min";
    }
}
