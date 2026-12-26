using System.Globalization;
using System.Text.RegularExpressions;

namespace DcsVr.Core;

public static partial class LastFlight
{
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
            || l.Contains("op=presenter_transition result=700 ", StringComparison.Ordinal)
            // The frame generation mode picked in the app in flight: Native begins or ends there.
            || l.Contains("op=live_settings result=228 ", StringComparison.Ordinal);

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
        // Native writes no once-a-second record: its time is what lies between the key's records (adaptive_switch 228) and
        // the app's (live_settings 228), from the log's first line for a session that started in it, to its last line.
        double? firstMs = null, nativeFrom = null; double lastMs = 0, native = 0; var keyed = false;
        void NativeNow(bool on)
        {
            if (on) nativeFrom ??= lastMs;
            else if (nativeFrom is { } from) { native += Math.Max(0, lastMs - from); nativeFrom = null; }
        }
        foreach (var line in lines)
        {
            if (LogMsRegex().Match(line) is { Success: true } at && double.TryParse(at.Groups[1].Value, NumberStyles.AllowDecimalPoint, CultureInfo.InvariantCulture, out var ms)) { firstMs ??= ms; lastMs = ms; }
            // A mode picked in the app (it ends the key's choice): a = new, b = old, 4 = Native. Only Native's time is read
            // here; the change itself is counted by the transition it causes.
            if (OfxrAppModeRegex().Match(line) is { Success: true } app && ulong.TryParse(app.Groups[1].Value, out var picked) && ulong.TryParse(app.Groups[2].Value, out var was))
            {
                if (!keyed && (was & 4) != 0) nativeFrom = firstMs;
                keyed = true;
                NativeNow((picked & 4) != 0);
                continue;
            }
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
            else if (result == 228)
            {
                if (a != b) { live++; keyWindow = 2; }
                if (!keyed && b == 1) nativeFrom = firstMs;
                keyed = true;
                NativeNow(a == 1);
            }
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
        if (nativeFrom is { } since) native += Math.Max(0, lastMs - since);
        var atNative = (int)Math.Round(native / 1000);
        if (one + two + three + atNative == 0 && frames.Count == 0) return null;
        frames.Sort(); gpuAtOne.Sort(); cpuGenerating.Sort();
        return new(one + two + three + atNative == 0 ? null : new(two, three, switches, adaptive, one, cadence || one > 0, gpuAtOne.Count == 0 ? null : Percentile(gpuAtOne, .5), preference,
            cpuGenerating.Count == 0 ? null : Percentile(cpuGenerating, .5), live, atNative),frames.Count == 0 ? null : new(Percentile(frames, .5), Percentile(frames, .9), frames.Count));
    }
    [GeneratedRegex(@"\bop=(latency_status|adaptive_switch|adaptive_throughput|presenter_transition) result=(-?\d+) dur_us=\d+ a=(\d+) b=(\d+)(?: c=(\d+))?")] private static partial Regex OfxrLineRegex();
    [GeneratedRegex(@"\bop=live_settings result=228 dur_us=\d+ a=(\d+) b=(\d+)")] private static partial Regex OfxrAppModeRegex();
    [GeneratedRegex(@"\bms=(\d+(?:\.\d+)?) ")] private static partial Regex LogMsRegex();
    private static double Percentile(List<double> sorted, double q) => Math.Round(sorted[Math.Clamp((int)Math.Ceiling(q * sorted.Count) - 1, 0, sorted.Count - 1)], 1);
}
