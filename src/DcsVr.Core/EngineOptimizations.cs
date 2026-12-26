namespace DcsVr.Core;

/// <summary>What the DCS engine optimizations (DcsQvCull) report about themselves: whether the module is installed and
/// loaded, which optimizations found what they need in this DCS build, and the newest test-suite report.</summary>
/// <param name="State">"not-installed", "installed" (DCS has not loaded it since it was written), "loaded" or "failed".</param>
/// <param name="Summary">One line for the page.</param>
/// <param name="Warnings">Conditions the user should act on (a DCS update the module does not recognise).</param>
/// <param name="NoDriverCommandLists">The latest module log says DCS's device has no driver D3D11 command lists
/// (DriverCommandLists=0): the option to run the recorders on emulated lists can matter.</param>
public sealed record EngineStatus(string State, string Summary, IReadOnlyList<string> Warnings, bool TimerCacheAvailable, bool TimerCacheActive,
    bool SceneHooked, bool SuiteRunning, string ModuleDirectory, string? LogPath, string? LastReport, DateTime? LastReportAt, string? LastStats,
    bool NoDriverCommandLists = false, IReadOnlyList<string>? VersionWarnings = null, IReadOnlyList<CpuOptPart>? CpuOpt = null)
{
    /// <summary>The warnings that say a part stayed off because it does not know this DCS build (a subset of
    /// <see cref="Warnings"/>): the Checks page repeats them, as they matter also with Engine Optimizations off.</summary>
    public IReadOnlyList<string> VersionWarnings { get; init; } = VersionWarnings ?? [];
    /// <summary>The CPU optimizations selected, as DcsCpuOpt.log says they started at the last DCS start
    /// (<see cref="EngineOptimizations.ReadCpuOpt"/>); empty when none ran since they were installed.</summary>
    public IReadOnlyList<CpuOptPart> CpuOpt { get; init; } = CpuOpt ?? [];
}

/// <summary>One CPU optimization at the last DCS start.</summary>
/// <param name="Name">As the Engine page names the option.</param>
/// <param name="State">"on", "off" or "waiting" (DCS has not loaded the part it changes yet).</param>
/// <param name="Reason">Why it is off or waiting, short; null when on.</param>
/// <param name="UnknownBuild">Off because this DCS build is not the one it was checked on.</param>
public sealed record CpuOptPart(string Name, string State, string? Reason, bool UnknownBuild = false);

/// <summary>The module's shader warm-up (warmup.json next to its log, native/dcsqvcull/src/warmup_status.h).</summary>
/// <param name="State">"prewarm" (stale variants rechecked, usually in the main menu) or "warming" (the scene's variants
/// compiling).</param>
/// <param name="Done">Variants ready.</param>
/// <param name="Total">Ready plus still to do; it may grow while DCS finds more.</param>
public sealed record EngineWarmup(string State, int Done, int Total, int Hits, int Compiled, int Seconds);

public static class EngineOptimizations
{
    public const string ModuleFolder = "DcsQvCull";
    public const string SuiteFlag = "run_suite.flag";
    public const string WarmupFile = "warmup.json";
    /// <summary>The module rewrites the file every second while it warms up: an older one is from a DCS that has ended.</summary>
    public static readonly TimeSpan WarmupFresh = TimeSpan.FromSeconds(15);

    /// <summary>The warm-up in progress while DCS runs, or null: DCS not running, no file, idle, done, or a file the
    /// module has stopped updating.</summary>
    public static EngineWarmup? ReadWarmup(string module, bool dcsRunning, DateTime? utcNow = null)
    {
        if (!dcsRunning) return null;
        var path = Path.Combine(module, WarmupFile);
        try
        {
            var info = new FileInfo(path);
            if (!info.Exists || info.Length > 4096 || (utcNow ?? DateTime.UtcNow) - info.LastWriteTimeUtc > WarmupFresh) return null;
            using var stream = SharedFile.Open(path);
            using var doc = System.Text.Json.JsonDocument.Parse(stream);
            var root = doc.RootElement;
            var state = root.TryGetProperty("state", out var s) && s.ValueKind == System.Text.Json.JsonValueKind.String ? s.GetString() : null;
            if (state is not ("prewarm" or "warming")) return null;
            int Number(string name) => root.TryGetProperty(name, out var v) && v.TryGetInt32(out var n) && n >= 0 ? n : 0;
            var done = Number("done");
            return new(state, done, Math.Max(done, Number("total")), Number("hits"), Number("compiled"), Number("seconds"));
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException or System.Text.Json.JsonException or InvalidOperationException) { return null; }
    }

    /// <summary>Saved Games\DCS*\Scripts\DcsQvCull for the options.lua in Saved Games\DCS*\Config.</summary>
    public static string ModuleDirectory(string optionsPath) =>
        Path.Combine(Path.GetDirectoryName(Path.GetDirectoryName(Path.GetFullPath(optionsPath))!)!, "Scripts", ModuleFolder);

    /// <summary>The module's log of the latest DCS start: DcsQvCull.log, or DcsQvCull.&lt;pid&gt;.log written by a DCS started
    /// while another one held DcsQvCull.log, whichever was written last (never the kept .prev.log).</summary>
    public static string ModuleLog(string module)
    {
        var log = Path.Combine(module, "DcsQvCull.log");
        try
        {
            if (!Directory.Exists(module)) return log;
            var newest = new DirectoryInfo(module).EnumerateFiles("DcsQvCull.*.log")
                .Where(f => System.Text.RegularExpressions.Regex.IsMatch(f.Name, @"^DcsQvCull\.[0-9]+\.log$"))
                .Append(new FileInfo(log)).Where(f => f.Exists).MaxBy(f => f.LastWriteTimeUtc);
            return newest?.FullName ?? log;
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException) { return log; }
    }

    /// <summary>Reads DcsQvCull.log (rewritten at every DCS start) and the newest report. <paramref name="dcsLog"/> is
    /// DCS's own log, where a module that could not be loaded is reported. <paramref name="appliedUtc"/> is when the
    /// applied profile that installed the module was written (<see cref="AppliedAt"/>): an apply leaves an unchanged
    /// DcsQvCull.dll as it is, so its write time alone can be older than a re-apply that changed only the INI.</summary>
    public static EngineStatus Read(string optionsPath, string? dcsLog, bool dcsRunning, DateTime? appliedUtc = null)
    {
        var module = ModuleDirectory(optionsPath);
        var loader = Path.Combine(module, "DcsQvCull.dll");
        var hook = Path.Combine(Path.GetDirectoryName(module)!, "Hooks", "DcsQvCull.lua");
        var log = ModuleLog(module);
        var (report, reportAt) = NewestReport(module);
        if (!File.Exists(loader) || !File.Exists(hook))
            return new("not-installed", "Launch DCS (or Apply only) installs it when a part of Engine Optimizations, or a feature that uses it, is on.", [], false, false, false, false, module, null, report, reportAt, null);
        var warnings = new List<string>();
        var lines = ReadShared(log);
        var noLists = lines is not null && HasNoDriverCommandLists(lines);
        // The log is written when DCS starts the module; one older than the install (the loader written, or the apply
        // that installed it) belongs to an earlier one.
        var installedUtc = File.GetLastWriteTimeUtc(loader);
        if (appliedUtc is { } applied && applied > installedUtc) installedUtc = applied;
        if (lines is null || File.GetLastWriteTimeUtc(log) < installedUtc)
        {
            var failed = LoadFailure(dcsLog, installedUtc);
            if (failed is not null) return new("failed", "DCS could not load the module: " + failed, [failed], false, false, false, false, module, null, report, reportAt, null, noLists);
            return new("installed", dcsRunning ? "Installed. DCS loads it when its interface starts." : "Installed. DCS loads it at its next start.", [], false, false, false, false, module, null, report, reportAt, null, noLists);
        }
        // A start that could not load the module writes nothing to its log: the log left is of an earlier start then, and only
        // dcs.log, written since, tells.
        if (dcsLog is not null && File.GetLastWriteTimeUtc(dcsLog) > File.GetLastWriteTimeUtc(log).AddSeconds(5) && LoadFailure(dcsLog, installedUtc) is { } notLoaded)
            return new("failed", "DCS could not load the module: " + notLoaded, [notLoaded], false, false, false, false, module, null, report, reportAt, null, noLists);
        bool Has(string text) => lines.Any(l => l.Contains(text, StringComparison.Ordinal));
        // The loader's last outcome counts: a payload that failed to start after an earlier one ran is a failure now.
        var payloadStart = lines.FindLastIndex(l => l.Contains("loader: starting payload", StringComparison.Ordinal));
        var startFailed = lines.FindLastIndex(l => l.Contains("loader: payload start reported an error", StringComparison.Ordinal) || l.Contains("loader: payload exports missing", StringComparison.Ordinal) || l.Contains("loader: payload not loaded (", StringComparison.Ordinal));
        if (startFailed > payloadStart)
        {
            var why = lines[startFailed][(lines[startFailed].IndexOf("loader: ", StringComparison.Ordinal) + 8)..].Trim();
            return new("failed", "The module could not start: " + why + ". See DcsQvCull.log.", [why], false, false, false, false, module, log, report, reportAt, null, noLists);
        }
        var loaded = payloadStart >= 0;
        var timerAvailable = Has("timer cache: dx11backend!ED_get_time redirected");
        var lastStats = lines.LastOrDefault(l => l.Contains("stats: ", StringComparison.Ordinal));
        var timerActive = lastStats?.Contains("timer=cache", StringComparison.Ordinal) == true;
        // engine=off: the in-flight switch has the optimizations off (until it is pressed again or the ini changes); boost= is partition boost.
        var switchedOff = lastStats?.Contains(" engine=off", StringComparison.Ordinal) == true;
        var scene = Has("scene: DCSScene at");
        // Developer mode: the loader names a payload other than the installed one; the module names the settings it reads.
        var source = lines.LastOrDefault(l => l.Contains("loader: payload source ", StringComparison.Ordinal));
        var devPayload = source is not null && !source.TrimEnd().EndsWith(Path.Combine("payload", "DcsQvCullPayload.dll"), StringComparison.OrdinalIgnoreCase)
            ? source[(source.IndexOf("loader: payload source ", StringComparison.Ordinal) + 23)..].Trim() : null;
        var settings = lines.LastOrDefault(l => l.Contains("config: dev mode", StringComparison.Ordinal));
        var devIni = settings is not null && settings.Contains("dev mode, settings from ", StringComparison.Ordinal)
            ? settings[(settings.IndexOf("dev mode, settings from ", StringComparison.Ordinal) + 24)..].Trim() : null;
        var version = new List<string>();
        void Version(string warning) { if (version.Contains(warning)) return; warnings.Add(warning); version.Add(warning); }
        if (Has("partition boost: unexpected scene layout"))
            Version("Culling partition boost is off: it does not support this DCS version. The other optimizations still run.");
        // A graphics driver without D3D11 command lists (common on AMD) cannot run the multi-threaded recorders: not an
        // error, DCS draws shadows and the G-buffer as usual.
        // The module's line names each capability, the device's creation flags and DCS's adapter (before 0.5.7: one
        // "the driver lacks command lists" line).
        if (lines.LastOrDefault(l => l.Contains("the driver lacks command lists", StringComparison.Ordinal) || l.Contains("the D3D11 device lacks what the recorder needs", StringComparison.Ordinal)) is { } missing)
            warnings.Add(NoCommandListsAdvice(missing));
        // The recorders ran on the lists Windows emulates (Multi-threading without driver support, the pilot's choice there): on a PC with an
        // NVIDIA card something takes the driver's own lists from DCS (integrated graphics, MFAA, a hooked program), so say
        // what gives the full gain. The GPU line names DCS's adapter; a recorder's line is the fallback.
        else if ((lines.LastOrDefault(l => l.Contains("DriverCommandLists=0 (recorders on emulated lists)", StringComparison.Ordinal))
                     ?? lines.LastOrDefault(l => l.Contains("recorder: no driver command lists", StringComparison.Ordinal))) is { } emulated
                 && EmulatedListsAdvice(emulated) is { } advice)
            warnings.Add(advice);
        // The newer optimizations check the DCS build first and stay off when it is not the one they were made for. Only
        // a build-match line (the code they patch does not look as on the analysed build) is a DCS version problem for
        // the Checks page; a safety check that latched, a contained exception or a failed allocation is said on the
        // Engine page only.
        var refusedLevers = lines.Select(RefusedLever).OfType<string>().Select(l => LeverNames.FirstOrDefault(n => l.StartsWith(n.Lever, StringComparison.Ordinal)).Name).OfType<string>().ToHashSet(StringComparer.Ordinal);
        foreach (var (prefix, name) in new[] { ("model allocator:", "Model data allocator"), ("triangle counter:", "Lock-free statistics counter"),
                     ("constant buffer skip:", "Skip duplicate effect data"), ("texture binds:", "Skip duplicate texture requests"), ("partition weights:", "Balance culling by object cost"), ("frame heap:", "Frame memory per thread"), ("task-queue clock:", "Task queue clock cache"), ("shadow batching:", "Faster shadow drawing"), ("shadow inst:", "Faster shadow drawing"), ("big model pages:", "Faster shadow drawing"), ("split filter", "Redundant state filter"), ("shadow recorder", "Multi-threaded shadows"), ("gbuffer recorder", "Multi-threaded G-buffer"), ("cascade cache:", "Cache distant shadows") })
        {
            var off = lines.Where(l => l.Contains(prefix, StringComparison.Ordinal) && !l.Contains("not recordable", StringComparison.Ordinal) && !l.Contains("; phase skipped", StringComparison.Ordinal) && !l.Contains("texture classes the table refused", StringComparison.Ordinal) && !l.Contains("the driver lacks command lists", StringComparison.Ordinal) && !l.Contains("the D3D11 device lacks what the recorder needs", StringComparison.Ordinal) && !l.Contains("quad-view filter", StringComparison.Ordinal) && !l.Contains("execution identity", StringComparison.Ordinal) && (BuildMismatch(l) || l.Contains("unknown patch", StringComparison.Ordinal) || l.Contains("could not", StringComparison.Ordinal) || l.Contains("FAILED", StringComparison.Ordinal) || l.Contains("disabled for this session", StringComparison.Ordinal) || l.Contains("off for this session", StringComparison.Ordinal) || l.Contains("NOT SAFE", StringComparison.Ordinal) || l.Contains("latched", StringComparison.Ordinal) || (l.Contains("exception", StringComparison.OrdinalIgnoreCase) && l.Contains("contained", StringComparison.Ordinal)) || l.Contains("DISABLED", StringComparison.Ordinal) || l.EndsWith("; unavailable", StringComparison.Ordinal) || l.Contains("; jobs start at RenderGraph::render entry", StringComparison.Ordinal) || l.EndsWith("; off", StringComparison.Ordinal) || l.EndsWith("; skipped", StringComparison.Ordinal) || l.Contains("not installed", StringComparison.Ordinal) && !l.Contains("counters not installed", StringComparison.Ordinal))).ToList();
            var title = $"{char.ToUpperInvariant(name[0])}{name[1..]}";
            if (off.Any(BuildMismatch) || refusedLevers.Contains(name)) Version($"{title} is off: it does not support this DCS version. The other optimizations still run.");
            else if (off.Count > 0) warnings.Add($"{title} turned itself off: {OffReason(off, lines)}. The other optimizations still run.");
        }
        // The parts that find DCS's shaders by their output, and the water skip, write a status line when it changes
        // ("<part> status: on | partial (...) | off (unknown build: ...) | off (safety: ...)"): the last one counts, as a
        // mission load can find what an earlier one missed.
        foreach (var (prefix, name) in StatusParts)
        {
            var status = lines.LastOrDefault(l => l.Contains(prefix + " status: ", StringComparison.Ordinal));
            if (status is null) continue;
            var value = status[(status.IndexOf(prefix + " status: ", StringComparison.Ordinal) + prefix.Length + 9)..].Trim();
            if (value.StartsWith("off (unknown build", StringComparison.Ordinal)) Version($"{name} is off: it does not support this DCS version. DCS draws that part as usual.");
            else if (value.StartsWith("off", StringComparison.Ordinal)) warnings.Add($"{name} turned itself off: {RefusalReason(value) ?? SafetyChecksFailed}. DCS draws that part as usual.");
        }
        if (TreeCullWarning(lines) is { } trees) warnings.Add(trees);
        if (EmptyItemsWarning(lines) is var (items, unknownBuild)) { if (unknownBuild) Version(items); else warnings.Add(items); }
        // Depth boost's dual camera finds the pilot's own aircraft through a table in NGModel.dll; a DCS build that moved it
        // leaves that matching off (the dual camera itself keeps running).
        if (Has("cockpit ipd: ownship matching off"))
            Version("Own aircraft at true depth is off: it does not support this DCS version. Depth boost still runs.");
        // The frame-timing helpers (frame start, view profile, frame timeline, cockpit outline) know the DCS builds they were
        // analysed on; on another (a newer DCS) they stay off or fall back. One line, whichever said so.
        if (Has("is not an analysed build"))
            Version("Some frame timing helpers are off: they do not support this DCS version. Everything else runs.");
        // Depth boost's dual camera hooks a G-buffer pass of a known build (cockpit_ipd.h Start); Sharp HUD hooks DCS's HUD
        // record render point (symbology.h). On another build each stays off, and said so only in the module's log.
        if (Has("cockpit ipd: build mismatch"))
            Version("Depth boost is off: it does not support this DCS version.");
        if (Has("colour: build mismatch"))
            Version("Color mode is off: it does not support this DCS version.");
        if (lines.LastOrDefault(l => l.Contains("symbology: record render point ", StringComparison.Ordinal)) is { } hud && hud.Contains("NOT hooked", StringComparison.Ordinal))
            Version("Sharp HUD is off: it does not support this DCS version. Frame generation still runs.");
        foreach (var (even, changedDcs) in EvenLightsWarnings(lines)) { if (changedDcs) Version(even); else warnings.Add(even); }
        // Without its collect hook the module runs no engine optimization in this session (worker.inc): the one thing to say.
        if (Has("engine: the collect hook is not installed"))
        {
            if (Has("ERROR: Scene.dll exports not found") || Has("; refusing to patch")) { warnings.Clear(); version.Clear(); Version(AllOffOnThisBuild); }
            else warnings.Add("All engine optimizations are off: a check on DCS's code failed. DCS runs its own code; the other features still run.");
        }
        else if (Has("ERROR: Scene.dll exports not found"))
            Version("Culling partition boost is off: it does not support this DCS version. The other optimizations still run.");
        // A suite is running from its start line until its report line (statistics keep arriving after both).
        var started = lines.FindLastIndex(l => l.Contains("==== DcsQvCull test suite", StringComparison.Ordinal));
        var written = lines.FindLastIndex(l => l.Contains("report written to report_", StringComparison.Ordinal) || l.Contains("==== suite aborted", StringComparison.Ordinal));
        var running = dcsRunning && (File.Exists(Path.Combine(module, SuiteFlag)) || (started >= 0 && started > written));
        if (!loaded) return new("installed", "Installed, but DCS has not started it yet.", warnings, false, false, false, running, module, log, report, reportAt, lastStats, noLists, version);
        var cpuOpt = ReadCpuOpt(module, installedUtc);
        if (cpuOpt.Any(p => p.UnknownBuild))
            Version("Some CPU optimizations are off: DCS Control has not checked them on this DCS version. DCS runs that code as usual.");
        var parts = new List<string> { dcsRunning ? "Loaded in the running DCS" : "Loaded at the last DCS start" };
        if (devPayload is not null) parts.Add("developer payload " + devPayload);
        if (devIni is not null) parts.Add("developer settings " + devIni);
        if (dcsRunning && switchedOff) parts.Add("switched off in flight (press the in-flight switch again)");
        parts.Add(timerAvailable ? (timerActive || lastStats is null ? "streaming timer cache on" : "streaming timer cache off") : "streaming timer cache not available");
        parts.Add(scene ? "culling hook on" : "culling hook not seen yet");
        return new("loaded", string.Join(" · ", parts) + ".", warnings, timerAvailable, timerActive, scene, running, module, log, report, reportAt, lastStats, noLists, version, cpuOpt);
    }

    /// <summary>Cull hidden distant trees, from its last line that says on or off (tree_cull.h LeverStatus and Latch,
    /// diag.inc TreeTick), or null when it runs, waits or was switched off.</summary>
    private static string? TreeCullWarning(IReadOnlyList<string> lines)
    {
        const string name = "Cull hidden distant trees", rest = " DCS draws those trees as usual.";
        static string? Value(string line) =>
            line.IndexOf("tree cull status: ", StringComparison.Ordinal) is >= 0 and var status ? line[(status + 18)..]
            : line.IndexOf("tree cull: ", StringComparison.Ordinal) is >= 0 and var at && line[(at + 11)..] is var said
                && (said.StartsWith("OFF ", StringComparison.Ordinal) || said.StartsWith("a fault", StringComparison.Ordinal) || said.StartsWith("not started: ", StringComparison.Ordinal)
                    || said.StartsWith("lever o", StringComparison.Ordinal)) ? said : null;
        if (lines.Select(Value).LastOrDefault(v => v is not null) is not { } last) return null;
        if (last.StartsWith("not started: ", StringComparison.Ordinal)) return $"{name} did not start: {SafetyChecksFailed}.{rest}";
        if (last.StartsWith("OFF", StringComparison.Ordinal) || last.StartsWith("a fault", StringComparison.Ordinal))
            return $"{name} turned itself off: {(last.Contains("fault", StringComparison.Ordinal) || last.Contains("another image", StringComparison.Ordinal) ? CaughtProblem : SafetyChecksFailed)}.{rest}";
        // Said while it still settles, or of one stretch of the flight: the next line can be "culling". Trees of a map whose
        // shader the cull doesn't know (Caucasus, Nevada, Persian Gulf) are normal: nothing to tell the pilot.
        if (!last.StartsWith("NOT CULLING: ", StringComparison.Ordinal) || last.Contains("has not settled", StringComparison.Ordinal) || last.Contains("though a pair is proven", StringComparison.Ordinal)
            || last.Contains("a vertex shader that the cull does not know", StringComparison.Ordinal)) return null;
        return $"{name} leaves nothing out: DCS draws the trees in a way it doesn't recognise.";
    }

    /// <summary>The light fixes: how their warnings start (the names the interface gives them), and their settings.</summary>
    public static readonly (string Name, string Setting)[] LightFixes = [("Fix city lights ", "evenLightsCity"), ("Fix stars ", "evenLightsStars"), ("Fix sun glare ", "evenLightsSun")];
    /// <summary>Even lights' parts that stayed off (view_fix.h, star_size_build.h): each says why once, and DCS draws its own
    /// picture there. A part switched off, or at work, after that line has nothing to tell. Another program's hook, or a
    /// DCS module not loaded yet, is tried again every second and is not reported.</summary>
    private static IEnumerable<(string Text, bool UnknownBuild)> EvenLightsWarnings(IReadOnlyList<string> lines)
    {
        static (string, bool) Off(string part, bool build, string why = SafetyChecksFailed) =>
            (build ? $"Fix {part} is off: it does not support this DCS version. DCS draws that part as usual."
                   : $"Fix {part} turned itself off: {why}. DCS draws that part as usual.", build);
        int Last(Func<string, bool> of) { for (var i = lines.Count - 1; i >= 0; i--) if (of(lines[i])) return i; return -1; }
        bool Says(string line, string text) => line.Contains(text, StringComparison.Ordinal);
        const string fixes = "view fixes: ";
        // City lights.
        var refused = Last(l => Says(l, fixes + "the lamps left as DCS has it: ") || Says(l, fixes + "lamps left as DCS has them for now: ")
            && (Says(l, "do not match this build") || Says(l, "not where this build knows them")));
        if (refused >= 0 && Last(l => Says(l, fixes + "lamps off") || Says(l, fixes + "lamps: blocks changed periphery") && !Says(l, "periphery L 0 R 0 ")
                || Says(lines[refused], "for now: ") && Says(l, fixes + "lamps on")) < refused)
            yield return Off("city lights", !Says(lines[refused], "the focus is not a closer view"));
        // The sun's glare.
        refused = Last(l => Says(l, fixes + "the sun's glare left as DCS has it: "));
        if (refused >= 0 && Last(l => Says(l, fixes + "lamps ") && Says(l, "sun glare off")) < refused)
            yield return Off("sun glare", Says(lines[refused], "is not the known one"));
        // Stars.
        refused = Last(l => Says(l, "stars: [Color] StarSize stays off") || Says(l, "stars: a fault in our part"));
        if (refused >= 0 && Last(l => Says(l, "stars: [Color] StarSize=0")) < refused)
            yield return Says(lines[refused], "a fault") ? Off("stars", false, CaughtProblem) : Off("stars", Says(lines[refused], "is not the expected text") || Says(lines[refused], "not laid out as expected"));
    }

    /// <summary>Leave out empty terrain items, from its last on, off or not-started line (empty_item_lever.h), or null when
    /// it runs, rests in fast flight or a lasting turn, was switched off, or waits for a mission. "DCS's classes are not where this build knows them"
    /// (empty_item_skip.h Classes) means a DCS build the module does not know, but only from a module that says "not there
    /// yet" while no mission is loaded, or while a mission is drawn: an earlier module wrote the same line at DCS's menu, so
    /// without either nothing is said.</summary>
    private static (string Text, bool UnknownBuild)? EmptyItemsWarning(IReadOnlyList<string> lines)
    {
        const string name = "Leave out empty terrain items", prefix = "empty items lever: ", rest = " DCS draws them as usual.";
        var last = lines.Select(l => l.IndexOf(prefix, StringComparison.Ordinal) is >= 0 and var at ? l[(at + prefix.Length)..].Trim() : "")
            .LastOrDefault(v => v.StartsWith("on,", StringComparison.Ordinal) || v == "off" || v.StartsWith("off: ", StringComparison.Ordinal) || v.StartsWith("not started: ", StringComparison.Ordinal));
        if (last is null || last == "off" || last.StartsWith("on,", StringComparison.Ordinal)) return null;
        if (last.Contains("ended for this session", StringComparison.Ordinal) || last.Contains("ended in this session", StringComparison.Ordinal)) return ($"{name} turned itself off: {CaughtProblem}.{rest}", false);
        if (last.Contains("classes are not where", StringComparison.Ordinal))
            return lines.Any(l => l.Contains(prefix + "not there yet", StringComparison.Ordinal)) || SeenInMission() ? ($"{name} is off: it does not support this DCS version.{rest}", true) : null;
        if (new[] { "unloaded", "not loaded", "being unloaded", "DCS is closing", "at rest in" }.Any(w => last.Contains(w, StringComparison.Ordinal))) return null;
        // Switched on in flight, no "not there yet" line comes: a mission is drawn (its scene is in the log) before the line,
        // and the part never ran on this DCS.
        bool SeenInMission()
        {
            var scene = lines.ToList().FindIndex(l => l.Contains("scene: DCSScene at", StringComparison.Ordinal));
            return scene >= 0 && !lines.Any(l => l.Contains(prefix + "on,", StringComparison.Ordinal)) && lines.Skip(scene).Any(l => l.Contains(prefix, StringComparison.Ordinal) && l.Contains("classes are not where", StringComparison.Ordinal));
        }
        return ($"{name} did not start: {(last.Contains(" is off (", StringComparison.Ordinal) || last.Contains(" is on", StringComparison.Ordinal) ? "another engine setting is in its way" : SafetyChecksFailed)}.{rest}", false);
    }

    /// <summary>The parts with a status line (chain_fast.h, shader_fast.h, early_shaders.h, w1_water.h, vb_spread.h, bb_pack.h, asub_grid.h Status), as the
    /// Engine page names them.</summary>
    private static readonly (string Prefix, string Name)[] StatusParts = [("chain fast", "Faster terrain and shader paths (terrain)"), ("shader fast", "Faster terrain and shader paths (shaders)"),
        ("early shaders", "Skip unused effects"), ("water skip", "Skip hidden water"), ("billboard spread", "Faster distant trees"), ("billboard pack", "Packed distant trees"), ("asub grid", "Faster object culling")];

    private static readonly (string Key, string Name)[] CpuOptKeys = [("zlib", "Faster asset decompression"), ("terrain", "Alternative terrain lookup"),
        ("route", "Faster ground vehicle routes"), ("pacer", "Low-power frame pacing"), ("sound", "Fewer sound updates")];

    /// <summary>The CPU optimizations at the last DCS start, from Scripts\DcsQvCull\cpu-opt\DcsCpuOpt.log
    /// (native/dcs-cpu-opt, appended at every start): its last <c>event=init</c> line (one value per part: on, disabled,
    /// deferred, skip(...) or err(...)), and the <c>event=terrain_init</c> / <c>route_init</c> / <c>zlib_init</c> lines
    /// after it for the parts that waited for DCS to load their DLL. A log not written since <paramref name="installedUtc"/>
    /// is from an earlier install: nothing. Parts not selected (disabled) are left out.</summary>
    public static IReadOnlyList<CpuOptPart> ReadCpuOpt(string module, DateTime installedUtc)
    {
        var path = Path.Combine(module, ConfigurationWriters.CpuOptDirectory, ConfigurationWriters.CpuOptLog);
        try { if (!File.Exists(path) || File.GetLastWriteTimeUtc(path) < installedUtc) return []; }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException) { return []; }
        return ParseCpuOptLog(ReadShared(path) ?? []);
    }

    /// <summary><see cref="ReadCpuOpt"/> for the log's lines.</summary>
    public static IReadOnlyList<CpuOptPart> ParseCpuOptLog(IReadOnlyList<string> lines)
    {
        var start = -1;
        for (var i = lines.Count - 1; i >= 0; i--)
            if (lines[i].StartsWith("event=init ", StringComparison.Ordinal) || lines[i].StartsWith("event=init_error", StringComparison.Ordinal) || lines[i].StartsWith("event=disabled", StringComparison.Ordinal)) { start = i; break; }
        if (start < 0 || lines[start].StartsWith("event=disabled", StringComparison.Ordinal)) return [];
        if (lines[start].StartsWith("event=init_error", StringComparison.Ordinal))
            return [new("CPU optimizations", "off", "could not start. See DcsCpuOpt.log.")];
        var values = new Dictionary<string, string>(StringComparer.Ordinal);
        // A value may hold spaces (a refusal's reason): it runs to the next known key.
        foreach (System.Text.RegularExpressions.Match m in System.Text.RegularExpressions.Regex.Matches(lines[start],
                     @"(?:^| )(sound|pacer|terrain|route|zlib)=(.*?)(?= (?:version|sound|mode|max_hz|cull_div|safe_margin_m|log_interval_s|pacer|terrain|terrain_mode|route|zlib)=|$)"))
            values[m.Groups[1].Value] = m.Groups[2].Value.Trim();
        for (var i = start + 1; i < lines.Count; i++)
            foreach (var key in new[] { "terrain", "route", "zlib" })
                if (lines[i].StartsWith("event=" + key + "_init ", StringComparison.Ordinal)) values[key] = lines[i][("event=" + key + "_init ").Length..].Trim();
        var parts = new List<CpuOptPart>();
        foreach (var (key, name) in CpuOptKeys)
            if (values.TryGetValue(key, out var value) && value != "disabled") parts.Add(CpuOptState(name, value));
        return parts;
    }

    /// <summary>A refusal's reason without the ", thread_id=N, status=0x..." the module appends (older modules after
    /// every reason, newer ones only after the thread-related ones), so the mapping below reads the reason itself.</summary>
    internal static string CpuOptReason(string value) =>
        System.Text.RegularExpressions.Regex.Replace(value, @", thread_id=\d+, status=0x[0-9A-Fa-f]+(?=\)|$)", "");

    /// <summary>A part that did not find its code as analysed (lib.rs: verify_function and the checks and pattern searches next
    /// to it): another DCS build. A DLL not loaded yet, an import another program holds and a failed write are not.</summary>
    private static bool CpuOptCodeDiffers(string value) => System.Text.RegularExpressions.Regex.IsMatch(value,
        @"^skip\((?:(?:snd|update_source|source_worker|lookup|insert|route)_|ambiguous_snd_process_match|edCore_imports_missing|SND_process scan range|could not resolve |multiple .* matches|.* not found\)$)");

    private static CpuOptPart CpuOptState(string name, string value)
    {
        value = CpuOptReason(value);
        if (value == "deferred") return new(name, "waiting", "starts when DCS loads the part it speeds up");
        if (value.StartsWith("skip(unverified", StringComparison.Ordinal) || CpuOptCodeDiffers(value)) return new(name, "off", "not checked on this DCS version", true);
        if (value == "no_monitorx") return new(name, "off", "needs an AMD CPU");
        if (value == "no_visualizer") return new(name, "off", "DCS's renderer was not loaded yet");
        if (value.Contains("refused", StringComparison.Ordinal))
            return new(name, "off", value.Contains("instruction pointer inside patch", StringComparison.Ordinal) ? "DCS was running that code at the time. It tries again at the next start."
                : value.Contains("expected bytes changed", StringComparison.Ordinal) ? "another program has already changed that code"
                : value.Contains("page protection change failed", StringComparison.Ordinal) ? "Windows did not allow the change"
                : "another program kept it from switching on safely (an overlay or a process tool)");
        if (value.StartsWith("skip(", StringComparison.Ordinal) || value.StartsWith("err(", StringComparison.Ordinal) || value.StartsWith("bad_", StringComparison.Ordinal))
            return new(name, "off", "could not switch on. See DcsCpuOpt.log.");
        return new(name, "on", null);
    }

    /// <summary>Said alone when the module's one hook that every engine optimization needs found no place in this DCS version.</summary>
    internal const string AllOffOnThisBuild = "All engine optimizations are off: they do not support this DCS version. DCS runs its own code; the other features still run.";

    /// <summary>The reason said when the module's line names none (GitHub #67: the fallback).</summary>
    internal const string SafetyChecksFailed = "one of its safety checks failed";
    private const string CaughtProblem = "it caught a problem while running and stopped";

    /// <summary>Why a part turned itself off, in plain words, from its refusal lines in the module log (GitHub #67): the
    /// last line that names a reason; else, when the module's relocation missed a location in a DLL that is not the
    /// analysed build, that the build is not recognised; else <see cref="SafetyChecksFailed"/>.</summary>
    internal static string OffReason(IReadOnlyList<string> off, IReadOnlyList<string> lines)
    {
        for (var i = off.Count - 1; i >= 0; i--)
            if (RefusalReason(off[i]) is { } reason) return reason;
        // "reloc: NGModel.dll is not the analysed build (...): 16 locations, 10 unchanged, 5 relocated, 1 not found": a
        // location the parts need was not found in this build. Every location found (2.9.32: "0 not found") says nothing.
        return lines.Any(l => l.Contains("reloc: ", StringComparison.Ordinal) && l.Contains("is not the analysed build", StringComparison.Ordinal)
                              && System.Text.RegularExpressions.Regex.IsMatch(l, @"\b[1-9][0-9]* not found\b"))
            ? BuildNotRecognised : SafetyChecksFailed;
    }

    private const string BuildNotRecognised = "this DCS build isn't recognised";

    /// <summary>The reason a module refusal line gives, in plain words, or null when it names none the pilot can use. The
    /// line's own outcome at its end ("; unavailable", "; off", "; skipped", "; not installed", ...) is not a reason.</summary>
    internal static string? RefusalReason(string line)
    {
        var text = System.Text.RegularExpressions.Regex.Replace(line,
            @";\s*(unavailable|off|skipped|not installed|off for this session|jobs start at .*|lists run one by one)\s*$", "");
        bool Any(params string[] words) => words.Any(w => text.Contains(w, StringComparison.OrdinalIgnoreCase));
        // Whole words: "fault" is not in "default", "exception" not in "exceptional".
        bool Word(string words) => System.Text.RegularExpressions.Regex.IsMatch(text, @"(?<![A-Za-z])(?:" + words + @")(?![A-Za-z])",
            System.Text.RegularExpressions.RegexOptions.IgnoreCase | System.Text.RegularExpressions.RegexOptions.CultureInvariant);
        if (RefusedLever(line) is not null) return BuildNotRecognised;
        if (Any("unknown patch", "expected bytes changed")) return "another program had already changed DCS's code there";
        if (Any("not as analysed", "not the analysed build", "not an analysed build", "does not match", "do not match", "unexpected bytes",
                "build mismatch", "unknown build", "unverified", "another build", "not the proven one"))
            return BuildNotRecognised;
        if (Any("no memory", "out of memory", "could not allocate", "allocation failed")) return "there wasn't enough memory for it";
        if (Word("access violation|faults?|faulted|exceptions?|latched|mismatch|mismatched|mismatches|differs|differed")) return CaughtProblem;
        if (Any("could not", "not hooked", "hook unavailable", "not found", "not matched", "not safe", "checks incomplete", "not granted"))
            return "a check on DCS's code failed";
        if (Any("not installed")) return "a part it needs is off";
        return null;
    }

    /// <summary>The lever a line of the module's resolver refuses: "resolve: &lt;lever&gt; off: &lt;dep&gt; changed: ... (Visualizer.dll 0x...)"
    /// (resolver.h Lever), bare or after a module's own prefix. Null for any other line, and when the DLL was only not loaded
    /// yet, which says nothing about the DCS version.</summary>
    internal static string? RefusedLever(string line) =>
        System.Text.RegularExpressions.Regex.Match(line, @"\bresolve: (?<lever>.+?) off: .*? (?:missing|ambiguous|changed|forbidden)\b") is { Success: true } m ? m.Groups["lever"].Value : null;

    /// <summary>The resolver's levers (manifest_gen.h kLevers, by how their names start) that are one of the page's parts. Levers
    /// of counters and other diagnostics are left out.</summary>
    private static readonly (string Lever, string Name)[] LeverNames = [("model allocator slabs", "Model data allocator"), ("plain triangle counter", "Lock-free statistics counter"),
        ("FX constant buffer skip", "Skip duplicate effect data"), ("partition weights", "Balance culling by object cost"), ("frame heap slabs", "Frame memory per thread"), ("task-queue clock", "Task queue clock cache"),
        ("shadow batching (DX11Renderer)", "Faster shadow drawing"), ("shadow instancing", "Faster shadow drawing"), ("big model pages", "Faster shadow drawing"), ("split filter", "Redundant state filter"),
        ("shadow recorder Scene sort sites", "Multi-threaded shadows"), ("cascade cache", "Cache distant shadows")];

    /// <summary>A module line that says the code a part patches does not look as on the DCS build it was analysed on (as
    /// opposed to a safety check that latched in flight): the Checks page's "DCS version" line.</summary>
    internal static bool BuildMismatch(string line) =>
        RefusedLever(line) is not null || line.Contains("does not match", StringComparison.Ordinal) || line.Contains("unexpected bytes", StringComparison.Ordinal)
        || line.Contains("is not an analysed build", StringComparison.Ordinal) || line.Contains("is not the analysed build", StringComparison.Ordinal)
        || line.Contains("build mismatch", StringComparison.Ordinal)
        || line.Contains("NOT hooked", StringComparison.Ordinal) || line.Contains("exports not found", StringComparison.Ordinal);

    /// <summary>Why the test suite cannot run in the DCS started from <paramref name="applied"/>, or null. The module runs it
    /// only with Engine Optimizations running (<see cref="VrProfile.EngineRuns"/>): installed for another feature alone, or
    /// with no part on (GitHub #34), it runs Perception-only and ignores the request. Null without an applied profile
    /// (<see cref="StartSuite"/> still needs the installed module).</summary>
    public static string? SuiteRefusal(VrProfile? applied) => applied is null || applied.EngineRuns ? null
        : applied.EngineNothingToRun ? "Engine Optimizations have nothing to run: turn a part on and start DCS with Launch DCS first."
        : "The test suite compares Engine Optimizations off and on: turn them on and start DCS with Launch DCS first.";

    /// <summary>Starts the in-game test suite: DcsQvCull checks for run_suite.flag next to its DLL every second.</summary>
    public static string StartSuite(string optionsPath, bool dcsRunning)
    {
        if (!dcsRunning) throw new InvalidOperationException("Start a flight in DCS first. In VR, keep the headset on and awake.");
        var module = ModuleDirectory(optionsPath);
        if (!File.Exists(Path.Combine(module, "DcsQvCull.dll"))) throw new InvalidOperationException("Engine Optimizations are not installed yet. Turn them on and start DCS with Launch DCS first.");
        File.WriteAllBytes(Path.Combine(module, SuiteFlag), []);
        return "Test started. It takes about 2 minutes. Stay in a busy scene and keep the view still; in VR, keep the headset on. The report appears here when it is done.";
    }

    /// <summary>The module's log says DCS's device has no driver command lists: its GPU line or a recorder's line with
    /// DriverCommandLists=0, a recorder's line when it ran on emulated lists, or the line of a module before 0.5.7.</summary>
    public static bool HasNoDriverCommandLists(IEnumerable<string> lines) =>
        lines.Any(l => l.Contains("DriverCommandLists=0", StringComparison.Ordinal) || l.Contains("the driver lacks command lists", StringComparison.Ordinal)
            || l.Contains("recorder: no driver command lists", StringComparison.Ordinal));

    /// <summary>The PC's graphics are AMD only (no NVIDIA adapter), so DCS runs on an AMD driver, which has no D3D11 command
    /// lists. An AMD integrated GPU next to an NVIDIA card does not count: DCS runs on the NVIDIA card.</summary>
    public static bool AmdOnly(IReadOnlyList<GpuAdapter> adapters) =>
        adapters.Any(a => a.Vendor == "AMD") && !adapters.Any(a => a.Vendor == "NVIDIA");

    /// <summary>"Multi-threading without driver support" left automatic (VrProfile.EngineRecordersEmulatedLists null) is
    /// on: AMD-only graphics, where it was tested (Radeon RX 7900 XTX, GitHub #27), and Intel-only graphics (<see cref="AutoEmulatedLists"/>). Off elsewhere, as in 0.7.0: on an
    /// NVIDIA PC whose device lacks command lists it has not been tested, so the Engine page gives the advice and the
    /// pilot can turn it on. Unknown adapters: off (the option is hidden there too).</summary>
    public static bool EmulatedListsAutoOn() => AutoEmulatedLists(GpuInfo.Adapters());

    /// <summary>Automatic "Multi-threading without driver support" is on: no NVIDIA adapter and an AMD or Intel one. Intel-only
    /// graphics count as AMD-only do: no better path exists there (on NVIDIA the fix is to give DCS the card's own lists),
    /// the lists are the D3D11 runtime's, the same on any driver, and the module ignores the key where the driver has
    /// command lists (the ini gets it only once a module log says DriverCommandLists=0, <see cref="EmulatedListsMatter(IReadOnlyList{GpuAdapter}, bool)"/>).</summary>
    public static bool AutoEmulatedLists(IReadOnlyList<GpuAdapter> adapters) =>
        AmdOnly(adapters) || (adapters.Any(a => a.Vendor == "Intel") && !adapters.Any(a => a.Vendor is "NVIDIA" or "AMD"));

    /// <summary>The Engine page shows "Multi-threading without driver support" only where it can matter: the GPU is AMD,
    /// or the latest module log says DriverCommandLists=0. Hidden on NVIDIA with command lists, where the module ignores
    /// it (on by default, so showing it while on would show it on every PC). The interface applies the same rule
    /// (ui/fields.js, emulatedListsHidden).</summary>
    public static bool ShowsEmulatedListsOption(IReadOnlyList<GpuAdapter> adapters, bool logNoDriverCommandLists) =>
        logNoDriverCommandLists || AmdOnly(adapters);

    /// <summary>Whether DcsQvCull.ini gets [Model] RecordersEmulatedLists=1 when the option is on: where the option shows
    /// (<see cref="ShowsEmulatedListsOption"/>), or when the adapters could not be read. With driver command lists the
    /// module ignores the key (deferred_rec.h RecorderMode picks the offset ring whenever DriverCommandLists=1), so a PC
    /// with them keeps the file earlier versions wrote. An NVIDIA PC whose device lacks the lists (MFAA On, the integrated
    /// GPU, a hooking program) gets it, when the pilot turned the option on (it is not automatic there,
    /// <see cref="EmulatedListsAutoOn"/>), from the launch after the module first logs DriverCommandLists=0.</summary>
    public static bool EmulatedListsMatter(IReadOnlyList<GpuAdapter> adapters, bool logNoDriverCommandLists) =>
        adapters.Count == 0 || ShowsEmulatedListsOption(adapters, logNoDriverCommandLists);

    /// <summary><see cref="EmulatedListsMatter(IReadOnlyList{GpuAdapter}, bool)"/> for this PC's adapters and the module's
    /// latest log in <paramref name="module"/> (Scripts\DcsQvCull); null: no module folder known.</summary>
    public static bool EmulatedListsMatter(string? module)
    {
        var adapters = GpuInfo.Adapters();
        if (adapters.Count == 0 || AmdOnly(adapters)) return true;
        return module is not null && LogSaysNoDriverCommandLists(ModuleLog(module));
    }

    private static readonly Lock LogCacheLock = new();
    private static (string Path, DateTime Written, long Length, bool NoLists)? _logCache;
    /// <summary><see cref="HasNoDriverCommandLists"/> for a module log, read again only when it changed (every Launch and
    /// preview plans the ini).</summary>
    private static bool LogSaysNoDriverCommandLists(string log)
    {
        try
        {
            var info = new FileInfo(log);
            if (!info.Exists) return false;
            lock (LogCacheLock)
                if (_logCache is { } c && c.Path == info.FullName && c.Written == info.LastWriteTimeUtc && c.Length == info.Length) return c.NoLists;
            var noLists = ReadShared(log) is { } lines && HasNoDriverCommandLists(lines);
            lock (LogCacheLock) _logCache = (info.FullName, info.LastWriteTimeUtc, info.Length, noLists);
            return noLists;
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException or ArgumentException) { return false; }
    }

    /// <summary>Why DCS's device has no D3D11 command lists, and what to do. NVIDIA's Threaded optimization is not named:
    /// Off did not remove them in a live test (RTX 5090, driver 32.0.16.2114, the module logged DriverCommandLists=1).</summary>
    public static string NoCommandListsAdvice(string? line = null)
    {
        const string start = "Multi-threaded G-buffer and Multi-threaded shadows are off: DCS got no support for them from the graphics driver. The other optimizations still run. ";
        if (line is not null && !line.Contains("DriverCommandLists=0", StringComparison.Ordinal) && line.Contains("DriverCommandLists=1", StringComparison.Ordinal))
            return "Multi-threaded G-buffer and Multi-threaded shadows are off: DCS's graphics device lacks something they need (" + Capabilities(line) + "). The other optimizations still run. Please send a diagnostic package.";
        // On NVIDIA it stays off unless the pilot turns it on (untested there, EmulatedListsAutoOn), as in 0.7.0.
        return start + (NvidiaCause(line) is { } cause
            ? cause + " Or turn on Multi-threading without driver support, on this page, to run them with a smaller gain. It is not tested on NVIDIA cards."
            : "This is normal on AMD cards. Turn on Multi-threading without driver support, on this page, to run them with a smaller gain.");
    }

    /// <summary>The recorders run on the command lists Windows emulates (Multi-threading without driver support) on a PC
    /// with an NVIDIA card, whose driver has its own lists: something takes them from DCS, and fixing it gives the full
    /// gain. <paramref name="line"/>: the module's GPU line or a recorder's "no driver command lists" line. Null on a PC
    /// without an NVIDIA card (AMD: emulated lists are as good as it gets).</summary>
    public static string? EmulatedListsAdvice(string? line = null) =>
        GpuInfo.Adapters().Any(a => a.Vendor == "NVIDIA")
            ? "Multi-threaded G-buffer and Multi-threaded shadows run without driver support, with a smaller gain. " + NvidiaCause(line)
            : null;

    /// <summary>Why a PC with an NVIDIA card gives DCS no command lists, and what to do; null without an NVIDIA card (and
    /// no other cause in <paramref name="line"/>).</summary>
    private static string? NvidiaCause(string? line)
    {
        if (line?.Contains("PREVENT_INTERNAL_THREADING_OPTIMIZATIONS", StringComparison.Ordinal) == true)
            return "A program attached to DCS turned driver support off: an overlay, ReShade or an OpenXR layer. Fly once without it.";
        // DCS on integrated graphics while the PC has an NVIDIA card: the line names DCS's adapter (vendor 0x1002 AMD, 0x8086 Intel).
        if (line is not null && (line.Contains("vendor 0x1002", StringComparison.OrdinalIgnoreCase) || line.Contains("vendor 0x8086", StringComparison.OrdinalIgnoreCase)) && GpuInfo.Adapters().Any(a => a.Vendor == "NVIDIA"))
            return "DCS runs on " + Adapter(line) + ", not on the NVIDIA card. Set DCS to High performance in Windows Settings → System → Display → Graphics, or disable the integrated graphics, then start DCS again.";
        if (NvidiaSettings.MfaaForDcs() is { On: true } mfaa)
            return $"NVIDIA's Antialiasing - MFAA is On in {mfaa.Where}. {mfaa.Fix}, then start DCS again.";
        if (GpuInfo.Adapters().Any(a => a.Vendor == "NVIDIA"))
            return "In NVIDIA Control Panel, under Global settings and under DCS World, check that Antialiasing - MFAA is Off. Check too that DCS runs on the NVIDIA card, not on integrated graphics, and that ReShade, Special K or an overlay is not attached to DCS.";
        return null;
    }
    private static string Capabilities(string line) =>
        string.Join(", ", System.Text.RegularExpressions.Regex.Matches(line, @"(DriverCommandLists|ConstantBufferOffsetting|ID3D11DeviceContext1)=0").Select(m => m.Groups[1].Value + " missing")) is { Length: > 0 } list ? list : "see DcsQvCull.log";
    // A recorder's line: "... on <name> (vendor 0x...)"; the module's GPU line: "env: GPU <name> (DCS's device, vendor 0x...)".
    private static string Adapter(string line) =>
        System.Text.RegularExpressions.Regex.Match(line, @" on (?<name>.+?) \(vendor ") is { Success: true } m ? m.Groups["name"].Value
        : System.Text.RegularExpressions.Regex.Match(line, @"GPU (?<name>.+?) \([^)]*vendor ") is { Success: true } g ? g.Groups["name"].Value : "integrated graphics";

    private static (string? Path, DateTime? At) NewestReport(string module)
    {
        try
        {
            if (!Directory.Exists(module)) return (null, null);
            var newest = new DirectoryInfo(module).EnumerateFiles("report_*.txt").OrderByDescending(f => f.LastWriteTimeUtc).FirstOrDefault();
            return newest is null ? (null, null) : (newest.FullName, newest.LastWriteTime);
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException) { return (null, null); }
    }

    /// <summary>The lines of a file DCS may still be writing; null when it is missing or unreadable. Up to
    /// <see cref="ReadHeadChars"/> characters plus <see cref="ReadTailBytes"/> bytes it is the whole file; a longer one is
    /// its first <see cref="ReadHeadChars"/> characters and its last <see cref="ReadTailBytes"/> bytes, and of the
    /// part between only the lines that say a part went off or on (<see cref="Tells"/>): the rest is statistics.</summary>
    internal static List<string>? ReadShared(string path)
    {
        try
        {
            if (!File.Exists(path)) return null;
            using var stream = SharedFile.Open(path);
            // The Engine page asks every 5 s while it is open and DCS appends a statistics line every 2 s: a file that only
            // grew since the last read is read from where that read ended (the same lines as reading it whole, or its head
            // and tail). A long session's log is no longer read again in full (head and tail) at every ask (audit 2026-12-14).
            if (GrownLines(path, stream) is { } grown) return grown;
            return ReadWhole(stream);
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException) { return null; }
    }

    private const int ReadHeadChars = 256 * 1024, ReadTailBytes = 1024 * 1024;
    /// <summary>The most lines kept of the part between the head and the tail: the newest.</summary>
    internal const int ReadMiddleLines = 2000;

    /// <summary>What the lines <see cref="Read"/> judges by hold: the parts' refusals and status lines, and those that take
    /// one back. Not the statistics: their last line is always in the tail.</summary>
    private static readonly System.Buffers.SearchValues<string> TellingWords = System.Buffers.SearchValues.Create([
        "loader: ", "ED_get_time redirected", "scene: DCSScene at", "config: dev mode", "lacks command lists", "device lacks what the recorder needs", "DriverCommandLists=0",
        "no driver command lists", "resolve: ", "reloc: ", " status: ", "tree cull: ", "empty items lever: ", "ownship matching off", "not an analysed build",
        "not the analysed build", "build mismatch", "does not match", "do not match", "unexpected bytes", "unexpected scene layout", "refusing to patch", "record render point ", "collect hook", "exports not found",
        "==== ", "report written to", "view fixes: ", "stars: [Color]", "stars: a fault", "unknown patch", "could not", "FAILED", "DISABLED", "for this session", "NOT SAFE",
        "NOT hooked", "; unavailable", "jobs start at", "not installed"], StringComparison.Ordinal);
    private static bool Tells(string line) =>
        line.AsSpan().ContainsAny(TellingWords) || line.EndsWith("; off", StringComparison.Ordinal) || line.EndsWith("; skipped", StringComparison.Ordinal)
        // The statistics count these too: "latched 0", "faults contained 0".
        || line.Contains("latched", StringComparison.Ordinal) && !line.Contains("latched 0", StringComparison.Ordinal)
        || line.Contains("contained", StringComparison.Ordinal) && line.Contains("exception", StringComparison.OrdinalIgnoreCase);

    /// <summary><see cref="ReadShared"/> without the incremental reading and the lines between: what it reads for a file with
    /// a byte order mark other than UTF-8's, and the tests' reference for the head and the tail.</summary>
    internal static List<string>? ReadSharedWhole(string path)
    {
        try
        {
            if (!File.Exists(path)) return null;
            using var stream = SharedFile.Open(path);
            return ReadWhole(stream);
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException) { return null; }
    }

    private static List<string> ReadWhole(FileStream stream)
    {
        using var reader = new StreamReader(stream);
        if (stream.Length <= ReadHeadChars + ReadTailBytes) return Split(reader.ReadToEnd());
        var head = new char[ReadHeadChars]; var read = reader.Read(head, 0, ReadHeadChars);
        stream.Seek(-ReadTailBytes, SeekOrigin.End); reader.DiscardBufferedData();
        return Split(new string(head, 0, read) + "\n" + reader.ReadToEnd());
        static List<string> Split(string text) => [.. text.Split('\n').Select(l => l.TrimEnd('\r'))];
    }

    /// <summary>One line of a file read so far: its text (without the '\r' before the line break), where it starts and
    /// where its line break is in the file's bytes, where it starts in the decoded text and its length there with any '\r'.</summary>
    private readonly record struct ReadLine(string Text, long ByteStart, long ByteBreak, long CharStart, int RawChars)
    {
        /// <summary>Its first <paramref name="chars"/> characters (at most its length), as a split of the cut text gives them.</summary>
        public string Prefix(long chars) => chars >= Text.Length ? Text : Text[..(int)chars].TrimEnd('\r');
    }

    /// <summary>What was read of a file so far (<see cref="GrownLines"/>): its identity (volume and file index), its first
    /// bytes (a file written again from the start, as DcsQvCull.log at every DCS start, differs there: its first line has
    /// the time), its last bytes read, how far it was read, the lines that can still be part of the answer (those that
    /// start in the first <see cref="ReadHeadChars"/> characters, then those whose line break is in the last
    /// <see cref="ReadTailBytes"/> bytes, and the telling ones between), the text after the last line break and the decoder's
    /// state. Bounded by the head, the tail and <see cref="ReadMiddleLines"/>, however long the file grows.</summary>
    private sealed class ReadSoFar
    {
        public required byte[] Start; public required (uint Volume, ulong Index)? Id; public byte[] End = []; public long Length;
        public readonly List<ReadLine> Head = [], Tail = []; public int TailFirst;
        public readonly Queue<string> Middle = new();
        public readonly System.Text.StringBuilder Pending = new(); public long PendingByteStart, PendingCharStart, Chars;
        public readonly System.Text.Decoder Decoder = new System.Text.UTF8Encoding(false).GetDecoder();
        public void Add(ReadLine line)
        {
            if (line.CharStart <= ReadHeadChars) Head.Add(line); else Tail.Add(line);
        }
        /// <summary>Drops the lines that ended before the last <see cref="ReadTailBytes"/> bytes: the window only moves on.</summary>
        public void Trim()
        {
            var from = Length - ReadTailBytes;
            for (; TailFirst < Tail.Count && Tail[TailFirst].ByteBreak < from; TailFirst++)
            {
                if (!Tells(Tail[TailFirst].Text)) continue;
                Middle.Enqueue(Tail[TailFirst].Text);
                if (Middle.Count > ReadMiddleLines) Middle.Dequeue();
            }
            if (TailFirst > 1024 && TailFirst * 2 > Tail.Count) { Tail.RemoveRange(0, TailFirst); TailFirst = 0; }
        }
        public IEnumerable<ReadLine> Lines(ReadLine pending)
        {
            foreach (var line in Head) yield return line;
            for (var i = TailFirst; i < Tail.Count; i++) yield return Tail[i];
            yield return pending;
        }
    }
    private static readonly Lock ReadSoFarLock = new();
    private static readonly Dictionary<string, ReadSoFar> ReadsSoFar = new(StringComparer.OrdinalIgnoreCase);
    /// <summary>The complete lines kept for a file read so far; -1 for none (tests: the cache stays bounded).</summary>
    internal static int CachedLineCount(string path) { lock (ReadSoFarLock) return ReadsSoFar.TryGetValue(path, out var so) ? so.Head.Count + so.Middle.Count + so.Tail.Count - so.TailFirst : -1; }
    private const int StartBytes = 256;

    /// <summary>The lines of <paramref name="stream"/> (at position 0) as <see cref="ReadWhole"/> gives them, reading only
    /// the bytes added since the last call for the same file when it only grew. Null (the stream back at 0) for a file
    /// with a byte order mark other than UTF-8's, which the caller reads as before.</summary>
    private static List<string>? GrownLines(string path, FileStream stream)
    {
        var start = new byte[(int)Math.Min(StartBytes, stream.Length)];
        stream.ReadExactly(start);
        if (start is [0xFE, 0xFF, ..] or [0xFF, 0xFE, ..] || start is [0, 0, 0xFE, 0xFF, ..]) { stream.Position = 0; return null; }
        var id = FileIdentity(stream);
        lock (ReadSoFarLock)
        {
            ReadsSoFar.TryGetValue(path, out var so);
            // A file shorter than before, another file under the same name, or one whose start or last bytes read differ,
            // was written again: read from the start.
            bool SameEnd(ReadSoFar s)
            {
                if (s.End.Length == 0) return true;
                stream.Position = s.Length - s.End.Length;
                var end = new byte[s.End.Length];
                stream.ReadExactly(end);
                return end.AsSpan().SequenceEqual(s.End);
            }
            if (so is null || stream.Length < so.Length || (id is not null && so.Id is not null && id != so.Id)
                || !start.AsSpan(0, Math.Min(start.Length, so.Start.Length)).SequenceEqual(so.Start.AsSpan(0, Math.Min(start.Length, so.Start.Length))) || !SameEnd(so))
            {
                so = new ReadSoFar { Start = start, Id = id };
                ReadsSoFar[path] = so;
                if (ReadsSoFar.Count > 8) foreach (var other in ReadsSoFar.Keys.Where(k => k != path).Take(ReadsSoFar.Count - 8).ToArray()) ReadsSoFar.Remove(other);
            }
            else if (so.Start.Length < start.Length) so.Start = start;
            stream.Position = so.Length;
            var bytes = new byte[64 * 1024]; var chars = new char[bytes.Length + 1]; var breaks = new List<long>();
            int count;
            while ((count = stream.Read(bytes, 0, bytes.Length)) > 0)
            {
                var at = so.Length;
                // A UTF-8 byte order mark at the very start is not text (StreamReader drops it).
                var skip = so.Length == 0 && count >= 3 && bytes[0] == 0xEF && bytes[1] == 0xBB && bytes[2] == 0xBF ? 3 : 0;
                so.Length += count;
                // The last bytes read, to tell a file that grew from one written again with the same start.
                var keep = Math.Min(StartBytes, so.End.Length + count);
                var end = new byte[keep];
                var fromNew = Math.Min(count, keep);
                Array.Copy(so.End, so.End.Length - (keep - fromNew), end, 0, keep - fromNew);
                Array.Copy(bytes, count - fromNew, end, keep - fromNew, fromNew);
                so.End = end;
                // A '\n' byte is a '\n' character in UTF-8 (never part of another character), and the decoder gives every
                // one of a block in that block: the n-th line break decoded is at the n-th '\n' byte.
                breaks.Clear();
                for (var b = skip; b < count; b++) if (bytes[b] == (byte)'\n') breaks.Add(at + b);
                var n = so.Decoder.GetChars(bytes, skip, count - skip, chars, 0, flush: false);
                var next = 0;
                for (var i = 0; i < n; i++)
                {
                    so.Chars++;
                    if (chars[i] != '\n') { so.Pending.Append(chars[i]); continue; }
                    var lineBreak = breaks[next++];
                    so.Add(new(so.Pending.ToString().TrimEnd('\r'), so.PendingByteStart, lineBreak, so.PendingCharStart, so.Pending.Length));
                    so.Pending.Clear(); so.PendingByteStart = lineBreak + 1; so.PendingCharStart = so.Chars;
                }
                so.Trim();
            }
            var pending = new ReadLine(so.Pending.ToString().TrimEnd('\r'), so.PendingByteStart, so.Length, so.PendingCharStart, so.Pending.Length);
            if (so.Length <= ReadHeadChars + ReadTailBytes) return [.. so.Lines(pending).Select(l => l.Text)];
            // Head: the first ReadHeadChars characters, split; the line they end in is cut there.
            var lines = new List<string>();
            foreach (var line in so.Lines(pending))
            {
                var room = ReadHeadChars - line.CharStart;
                if (room < 0) break;
                if (room > line.RawChars) { lines.Add(line.Text); continue; }
                lines.Add(line.Prefix(room));
                break;
            }
            lines.AddRange(so.Middle);
            // Tail: the last ReadTailBytes bytes, split; the first piece is the end of the line the window starts in, decoded
            // from there (as a reader that seeks there does).
            var from = so.Length - ReadTailBytes;
            var first = true;
            foreach (var line in so.Lines(pending))
            {
                if (line.ByteBreak < from) continue;
                if (first && line.ByteStart < from && !Tells(line.Text))
                {
                    var piece = new byte[line.ByteBreak - from];
                    stream.Position = from; stream.ReadExactly(piece);
                    // A fresh decoder, not flushed: bytes of a character cut by the window's start are what a reader that
                    // seeks there makes of them, and those of one still being written wait, as in the pending line.
                    var decoder = new System.Text.UTF8Encoding(false).GetDecoder();
                    var text = new char[piece.Length + 1];
                    var decoded = decoder.GetChars(piece, 0, piece.Length, text, 0, flush: false);
                    lines.Add(new string(text, 0, decoded).TrimEnd('\r'));
                }
                else lines.Add(line.Text);
                first = false;
            }
            return lines;
        }
    }

    /// <summary>The volume and file index of an open file (another file under the same name is another file); null when
    /// Windows does not say.</summary>
    private static (uint Volume, ulong Index)? FileIdentity(FileStream stream)
    {
        try { return GetFileInformationByHandle(stream.SafeFileHandle, out var info) ? (info.VolumeSerialNumber, ((ulong)info.FileIndexHigh << 32) | info.FileIndexLow) : null; }
        catch (Exception e) when (e is EntryPointNotFoundException or DllNotFoundException) { return null; }
    }

    [System.Runtime.InteropServices.StructLayout(System.Runtime.InteropServices.LayoutKind.Sequential)]
    private struct ByHandleFileInformation
    {
        public uint FileAttributes; public long CreationTime, LastAccessTime, LastWriteTime;
        public uint VolumeSerialNumber, FileSizeHigh, FileSizeLow, NumberOfLinks, FileIndexHigh, FileIndexLow;
    }
    [System.Runtime.InteropServices.DllImport("kernel32.dll", SetLastError = true)]
    private static extern bool GetFileInformationByHandle(Microsoft.Win32.SafeHandles.SafeFileHandle file, out ByHandleFileInformation info);

    /// <summary>When the applied profile was written, if it installed this options.lua's engine module (its journal lists
    /// DcsQvCull.dll), else null. Live edits keep the applied profile, so they do not move this time.</summary>
    public static DateTime? AppliedAt(TransactionJournal? current, string optionsPath)
    {
        if (current is null) return null;
        var loader = Path.Combine(ModuleDirectory(optionsPath), "DcsQvCull.dll");
        return current.Entries.Any(e => e.Applied && !e.Deleted && string.Equals(Path.GetFullPath(e.Path), loader, StringComparison.OrdinalIgnoreCase))
            ? current.CreatedAt.UtcDateTime : null;
    }

    /// <summary>DCS's own report that the Lua hook could not load the module, from a dcs.log written after the install.</summary>
    private static string? LoadFailure(string? dcsLog, DateTime installedUtc)
    {
        if (dcsLog is null || !File.Exists(dcsLog) || File.GetLastWriteTimeUtc(dcsLog) < installedUtc) return null;
        var line = ReadShared(dcsLog)?.LastOrDefault(l => l.Contains("DcsQvCull", StringComparison.Ordinal) && l.Contains("failed to load native module", StringComparison.Ordinal));
        if (line is null) return null;
        var at = line.IndexOf("failed to load native module", StringComparison.Ordinal);
        return line[at..].Trim();
    }
}
