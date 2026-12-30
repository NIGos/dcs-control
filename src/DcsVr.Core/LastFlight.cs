using System.Collections.Concurrent;
using System.Globalization;
using System.Text.Json;
using System.Text.RegularExpressions;

namespace DcsVr.Core;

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
        var (start, end, closed, crashed) = session;
        var (ofxrPath, ofxrPid) = FindOfxrLog(sources.ManagedProfiles, start, end);
        // A log still being written or replaced by its program is skipped, never the whole summary.
        var ofxrLines = Safe(() => ofxrPath is null ? null : OfxrLines(ofxrPath, ofxrPid));
        var ofxr = ParseOfxr(ofxrLines);
        // OFXR's close record ends its log when DCS destroys its OpenXR instance on the way out (fork patch 0065).
        closed |= !crashed && OfxrClosed(ofxrLines);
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
            moduleLines is null ? null : ParseDlssRepair(moduleLines), ofxrLines is not null,
            moduleLines is null ? null : ParseDcsRate(moduleLines));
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
        return state is { Supported: true } ? state with { NoGaze = gaze.NeverCame, GazeCame = gaze.Seen } : state;
    }
    [GeneratedRegex(@"^(\d{4}-\d\d-\d\d \d\d:\d\d:\d\d) ([+-]\d{4}): (.*)$")] private static partial Regex QuadViewsLineRegex();

    /// <summary>What Quad Views' log says about the gaze after "Eye tracking is supported": with the saccade widening, the
    /// deadzone or the glide on it writes a "DCSVR gaze:" line every 30 s once a gaze came, and "No data received from the
    /// eye tracker in 60 seconds" after a minute without one. The second without the first is a flight without a gaze; the
    /// second alone also stands for a headset that was put down for a minute. With all three off, no line says nothing.</summary>
    internal sealed class GazeEvidence
    {
        private const string Option = "Found option '", Missing = "No data received from the eye tracker", Came = "DCSVR gaze: ";
        // The options that make the layer write its gaze line (layer.cpp: any of them above 0).
        private static readonly string[] Lines = ["dcsvr_saccade_widening=", "dcsvr_gaze_deadzone=", "dcsvr_gaze_glide_ms="];
        private readonly bool[] on = new bool[Lines.Length];
        private bool missing, came;
        private static int LineOption(string line, out double value)
        {
            value = 0;
            if (line.IndexOf(Option, StringComparison.Ordinal) is not (>= 0 and var at)) return -1;
            var text = line.AsSpan(at + Option.Length);
            for (var i = 0; i < Lines.Length; i++)
                if (text.StartsWith(Lines[i], StringComparison.Ordinal))
                {
                    var rest = text[Lines[i].Length..]; var end = rest.IndexOf('\'');
                    double.TryParse(end < 0 ? rest : rest[..end], NumberStyles.Float, CultureInfo.InvariantCulture, out value);
                    return i;
                }
            return -1;
        }
        public static bool Reads(string line) => LineOption(line, out _) >= 0 || line.Contains(Missing, StringComparison.Ordinal) || line.Contains(Came, StringComparison.Ordinal);
        public void Add(string line)
        {
            if (LineOption(line, out var value) is var option and >= 0) on[option] = value > 0;
            else if (line.Contains(Missing, StringComparison.Ordinal)) missing = true;
            else if (line.Contains(Came, StringComparison.Ordinal)) came = true;
        }
        public bool NeverCame => on.Contains(true) && missing && !came;
        public bool Seen => came;
    }

    // ---- dcs.log ---------------------------------------------------------------------------------------------------

    /// <summary>The session in dcs.log: "=== Log opened UTC …", the last timestamped line, and whether it closed.</summary>
    private static (DateTimeOffset, DateTimeOffset, bool, bool)? Session(string path)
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
    /// log says "=== Log closed." (older DCS builds), or its last timestamped line is the render
    /// thread stopping, which is how DCS 2.9.30 and 2.9.31 end a normal exit (R148: no "Log closed" line any more). Crashed, and
    /// never closed: DCS's crash handler ran. It writes "=== Log closed." too, right after the line that it saves the track;
    /// the crash itself stands more than <paramref name="tail"/> before the end, with the list of modules after it.</summary>
    public static (DateTimeOffset Start, DateTimeOffset End, bool Closed, bool Crashed)? ParseDcsSession(string head, string tail, DateTimeOffset written)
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
        var crashed = tail.Contains("): try to write track file", StringComparison.Ordinal);
        return (start, end, !crashed && (stopped || tail.Contains("=== Log closed.", StringComparison.Ordinal)), crashed);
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
            bool? cpuBoost = r.TryGetProperty("cpuBoost", out var on) && on.ValueKind is JsonValueKind.True or JsonValueKind.False ? on.GetBoolean() : null;
            return new(at, pid, new(state, moved, restored, List(r, "errors"), cpuBoost));
        }
        catch (Exception e) when (e is JsonException or InvalidOperationException or FormatException) { return null; }
    }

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
        using var stream = SharedFile.Open(path, 1 << 16, FileOptions.SequentialScan);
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
