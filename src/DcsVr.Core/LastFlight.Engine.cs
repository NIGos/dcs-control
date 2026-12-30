using System.Globalization;
using System.Text.RegularExpressions;

namespace DcsVr.Core;

public static partial class LastFlight
{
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
        return Cached(path, () => ReadLines(path, Binaural.AudioLogWindow, IsModuleLine));
    }
    internal static bool IsModuleLine(string l) => l.Contains(" perf: fps=", StringComparison.Ordinal) || l.Contains("governor: capped at", StringComparison.Ordinal)
        || l.Contains("loader started", StringComparison.Ordinal) || l.Contains(" features: ", StringComparison.Ordinal)
        || l.Contains(" hotkey: engine optimizations ", StringComparison.Ordinal) || l.Contains(" warmup: ", StringComparison.Ordinal)
        || l.Contains("DriverCommandLists=0", StringComparison.Ordinal) || l.Contains(" d3d proxy: ", StringComparison.Ordinal)
        || l.Contains(" shadow inst: device rejected", StringComparison.Ordinal) || l.Contains("; unavailable", StringComparison.Ordinal) || l.Contains(" audio: ", StringComparison.Ordinal)
        || l.Contains(" ==== DcsQvCull test suite ", StringComparison.Ordinal) || l.Contains(" ==== suite ", StringComparison.Ordinal)
        || l.Contains(" dlss repair: summary (", StringComparison.Ordinal) || l.Contains("; create flags 0x", StringComparison.Ordinal);

    /// <summary>"perf: fps=35.4 … verdict=capped 36.0 fps = 72/2 (…)" every 10 s, and "governor: capped at 36.0 fps
    /// (72 Hz / 2)"; only the lines after the last loader start count (one DCS session). Null without reports.</summary>
    public static FrameCap? ParseFrameCap(IEnumerable<string> lines)
    {
        int reports = 0, capped = 0, gpu = 0; double? fps = null, hz = null; int? divider = null;
        foreach (var line in lines)
        {
            if (line.Contains("loader started", StringComparison.Ordinal)) { reports = 0; capped = 0; gpu = 0; fps = null; hz = null; divider = null; continue; }
            if (GovernorCapRegex().Match(line) is { Success: true } g)
            {
                if (Number(Dot(g.Groups[1].Value)) is { } held && Number(Dot(g.Groups[2].Value)) is { } headset) { fps = held; hz = headset; divider = Divide(g.Groups[3].Value); }
                continue;
            }
            var m = PerfRegex().Match(line);
            if (!m.Success) continue;
            reports++;
            if (m.Groups[1].Value.Equals("GPU", StringComparison.OrdinalIgnoreCase)) gpu++;
            if (!m.Groups[1].Value.Equals("capped", StringComparison.OrdinalIgnoreCase)) continue;
            capped++;
            if (Number(Dot(m.Groups[2].Value)) is { } rate && Number(Dot(m.Groups[3].Value)) is { } refresh) { fps = rate; hz = refresh; divider = Divide(m.Groups[4].Value); }
        }
        return reports == 0 ? null : new(fps, hz, capped, reports, divider, gpu);
        // Payloads before R62 wrote numbers in the user's locale ("36,0" in comma-decimal regions).
        static string Dot(string text) => text.Replace(',', '.');
        static int? Divide(string text) => int.TryParse(text, NumberStyles.None, CultureInfo.InvariantCulture, out var n) && n is >= 1 and <= 8 ? n : null;
    }
    [GeneratedRegex(@" perf: fps=\S+ .* verdict=([A-Za-z]+)(?: (\d+(?:[.,]\d+)?) fps = (\d+(?:[.,]\d+)?)/(\d+))?")] private static partial Regex PerfRegex();
    [GeneratedRegex(@"governor: capped at (\d+(?:[.,]\d+)?) fps \((\d+(?:[.,]\d+)?) Hz / (\d+)\)")] private static partial Regex GovernorCapRegex();

    /// <summary>DCS's own frame rate from the same reports, after the last loader start; "verdict=none" (menus, loading)
    /// is left out. Null with fewer than three reports.</summary>
    public static DcsFrameRate? ParseDcsRate(IEnumerable<string> lines)
    {
        var rates = new List<double>();
        foreach (var line in lines)
        {
            if (line.Contains("loader started", StringComparison.Ordinal)) { rates.Clear(); continue; }
            if (RateRegex().Match(line) is { Success: true } m && m.Groups[2].Value != "none" && Number(m.Groups[1].Value.Replace(',', '.')) is > 0 and var fps) rates.Add(fps);
        }
        if (rates.Count < 3) return null;
        rates.Sort();
        return new(rates[rates.Count / 2], rates[rates.Count / 10], rates.Count);
    }
    [GeneratedRegex(@" perf: fps=(\d+(?:[.,]\d+)?) .* verdict=([A-Za-z]+)")] private static partial Regex RateRegex();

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
    /// compiling …" / "warmup: done after N s (…)" and the GPU line's "DriverCommandLists=0". The test suite ("==== DcsQvCull test
    /// suite …" to "==== suite finished|aborted") switches everything off and on for its comparison, without a hotkey line: that
    /// is no time off. Null without a features line
    /// (an older module, or a DCS closed before the module reported).</summary>
    public static EngineFlight? ParseEngine(IEnumerable<string> lines)
    {
        var everOn = new HashSet<string>(StringComparer.Ordinal); var latched = new HashSet<string>(StringComparer.Ordinal);
        var configured = new HashSet<string>(StringComparer.Ordinal); var order = new List<string>();
        int conf = -1, toggles = 0, warm = 0; bool warming = false, warmed = false, noLists = false, emulated = false, refused = false, off = false, suite = false; string? wrapper = null;
        double offSeconds = 0; TimeSpan? first = null, last = null, offSince = null, previous = null; var day = TimeSpan.Zero;
        foreach (var line in lines)
        {
            if (line.Contains("loader started", StringComparison.Ordinal))
            {
                everOn.Clear(); latched.Clear(); configured.Clear(); order.Clear();
                conf = -1; toggles = warm = 0; warming = warmed = noLists = emulated = refused = off = suite = false; wrapper = null; offSeconds = 0; first = last = offSince = previous = null; day = TimeSpan.Zero;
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
                bool killed = false, runs = false;
                foreach (Match feature in FeatureStateRegex().Matches(f.Groups[3].Value))
                {
                    var name = feature.Groups[1].Value; var state = feature.Groups[2].Value; var why = feature.Groups[3].Value;
                    if (!order.Contains(name)) order.Add(name);
                    if (state == "off" && why == "ini") continue;
                    configured.Add(name);
                    runs |= state is "on" or "idle";
                    if (state == "on") everOn.Add(name);
                    else if (state == "latched") latched.Add(name);
                    else if (state == "off" && why == "killswitch") killed = true;
                }
                // Off with the switch before any hotkey line was read (a line beyond the read limit, for example).
                if (killed && !off && !suite) { off = true; offSince = at; }
                // Parts that run again without a hotkey line (a suite whose lines were not read): the time off ends here.
                else if (!killed && runs && off) { off = false; if (offSince is { } since) offSeconds += (at - since).TotalSeconds; offSince = null; }
                continue;
            }
            if (EngineHotkeyRegex().Match(text) is { Success: true } h)
            {
                if (h.Groups[1].Value == "OFF") { if (!off) { off = true; offSince = at; } toggles++; }
                else if (off) { off = false; if (offSince is { } since) offSeconds += (at - since).TotalSeconds; offSince = null; }
                continue;
            }
            if (text.StartsWith("==== DcsQvCull test suite ", StringComparison.Ordinal)) { suite = true; continue; }
            if (text.StartsWith("==== suite ", StringComparison.Ordinal)) { suite = false; continue; }
            if (text.StartsWith("warmup: shader variants compiling", StringComparison.Ordinal)) { warming = true; continue; }
            if (WarmupDoneRegex().Match(text) is { Success: true } w)
            {
                warming = false;
                if (Number(w.Groups[1].Value) is { } seconds && seconds is >= 0 and < 86400) { warm += (int)Math.Round(seconds); warmed = true; }
                continue;
            }
            if (WrapperRegex().Match(text) is { Success: true } x)
            {
                wrapper = x.Groups[2].Value.Contains("ReShade", StringComparison.Ordinal) ? GraphicsAddons.ReShade : Path.GetFileName(x.Groups[1].Value);
                continue;
            }
            // What the module says when it does not take a wrapped device (shadow_inst CheckDevice, gb_rec Init).
            if (WrapperRefusedRegex().IsMatch(text)) refused = true;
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
            warmed ? warm : null, warming, emulated && !unavailable && configured.Any(Recorders.Contains),
            refused && Recorders.Any(n => configured.Contains(n) && !everOn.Contains(n)) ? wrapper : null);
    }
    [GeneratedRegex(@"^(\d\d:\d\d:\d\d\.\d{3}) (.*)$")] private static partial Regex ModuleStampRegex();
    [GeneratedRegex(@"^features: (\d+) of (\d+) configured on;(.*)$")] private static partial Regex FeaturesRegex();
    [GeneratedRegex(@"(\w+)=(on|off|latched|idle)(?:\(([^)]*)\))?")] private static partial Regex FeatureStateRegex();
    [GeneratedRegex(@"^hotkey: engine optimizations (?:back )?(ON|OFF)\b")] private static partial Regex EngineHotkeyRegex();
    [GeneratedRegex(@"^d3d proxy: DCS's D3D11 \S+ \S+ is wrapped by (.+?\.dll)( \([^)]*\))?, found by ", RegexOptions.IgnoreCase)] private static partial Regex WrapperRegex();
    [GeneratedRegex(@"^(?:shadow inst: device rejected|gbuffer recorder: .*\b(?:wrapper|ReShade)\b)")] private static partial Regex WrapperRefusedRegex();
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
}
