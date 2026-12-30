using System.Diagnostics;
using System.Globalization;
using System.Text;
using System.Text.Json;
using System.Text.RegularExpressions;
using Microsoft.Win32;

namespace DcsVr.Core;

/// <summary>Which build of DCS Control made a report: the version and commit it carries, its release record
/// (installation.json of an installation, release-manifest.json of an unzipped release) and whether its files are
/// still the ones that record lists (the CLI's app-verify, for the installed folder).</summary>
/// <param name="Verify">"passed", "failed" or "not-checked" (no release record: a developer build).</param>
/// <param name="Problems">The first files that are missing or changed.</param>
public sealed record AppIdentity(string Version, string? Commit, string? ManifestVersion, string? ManifestCommit, string Verify, int Files, IReadOnlyList<string> Problems);

/// <summary>The bundled Quad Views layer's own log of the last DCS start (Quad-Views-Foveated.log, rewritten at each start).</summary>
/// <param name="State">"ran" (it used the runtime), "bypassed" (the layer stepped aside: DCS did not ask for quad views
/// with D3D11), "started" (loaded, nothing more logged), "other-app" (the log's instances are another program's, named
/// in Application) or "no-log".</param>
public sealed record QuadViewsRun(string State, string? Application, string? Runtime, bool? EyeTracking, DateTime? LogTime, bool NoGaze = false);

/// <summary>Whether the last DCS session was started with Launch DCS (app.log's "DCS launch:" line).</summary>
/// <param name="State">"launch-dcs", "other" (DCS started without Launch DCS shortly before), "no-session".</param>
/// <param name="In2D">That launch was Launch in 2D (<see cref="Diagnostics.LaunchIn2DNote"/>): DCS ran on the monitor, so
/// the VR layers were not expected to run.</param>
public sealed record LaunchEvidence(string State, DateTimeOffset? LaunchedAt, DateTimeOffset? SessionStart, bool In2D = false)
{
    /// <summary>The first launch line too late for this session: a newer Launch DCS, or this one's line held up.</summary>
    public DateTimeOffset? Later { get; init; }
    /// <summary>app.log was read and goes back to before the session, so a missing launch line means no Launch DCS.</summary>
    public bool Covered { get; init; }
}

/// <summary>One line of the "configured vs ran" table: what the applied profile asks for and what the logs of the
/// last DCS start say actually ran.</summary>
/// <param name="Mismatch">The two disagree (on in the profile, not running; or the other way round).</param>
public sealed record RanRow(string Part, string Configured, string Ran, bool Mismatch)
{
    /// <summary>The page's words where they differ from the report's: the part's name, what was set, what the logs say.</summary>
    [System.Text.Json.Serialization.JsonIgnore] public string? Name { get; init; }
    [System.Text.Json.Serialization.JsonIgnore] public string? Set { get; init; }
    [System.Text.Json.Serialization.JsonIgnore] public string? Said { get; init; }

    /// <summary>The row as Last flight shows and copies it: plain words, no log names. The report ZIP keeps the row itself.</summary>
    public RanRow Shown() => new(Name ?? Part, Sentence(Set ?? Configured), Sentence(Said ?? Ran), Mismatch);
    private static string Sentence(string text) => text.Length == 0 ? "Off" : char.ToUpperInvariant(text[0]) + text[1..];
}

/// <summary>An OpenXR API layer registered on this PC, read from its manifest.</summary>
public sealed record LayerManifest(string Hive, string Kind, bool Enabled, string ManifestPath, string? Name, string? Version, string? ImplementationVersion,
    string? Library, string? DisableEnvironment, string? EnableEnvironment, string? Problem);

public static partial class Diagnostics
{
    // ---- Build identity -------------------------------------------------------------------------------------------

    /// <summary>The build that runs and its release record in <paramref name="appRoot"/>, with its files checked.</summary>
    public static AppIdentity ReadAppIdentity(string? appRoot)
    {
        string? manifestPath = null;
        foreach (var name in new[] { "installation.json", "release-manifest.json" })
            if (appRoot is not null && File.Exists(Path.Combine(appRoot, name))) { manifestPath = Path.Combine(appRoot, name); break; }
        if (manifestPath is null) return new(ProductInfo.Version, ProductInfo.Commit, null, null, "not-checked", 0, []);
        ReleaseManifest manifest;
        try { manifest = JsonData.Deserialize<ReleaseManifest>(File.ReadAllText(manifestPath)); }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException or JsonException or InvalidDataException)
        { return new(ProductInfo.Version, ProductInfo.Commit, null, null, "failed", 0, [Path.GetFileName(manifestPath) + " unreadable: " + e.Message]); }
        var problems = new List<string>();
        var checkedFiles = 0;
        foreach (var file in manifest.Files ?? [])
        {
            // The command at the top of a downloaded release is not copied into an installation.
            if (file.Path.Equals(ApplicationInstaller.InstallCommand, StringComparison.OrdinalIgnoreCase) && Path.GetFileName(manifestPath) == "installation.json") continue;
            checkedFiles++;
            try
            {
                var path = PathPolicy.UnderRoot(appRoot!, file.Path);
                if (!File.Exists(path)) { if (problems.Count < 10) problems.Add("missing: " + file.Path); else problems.Add(""); continue; }
                if (new FileInfo(path).Length != file.Bytes || Hashing.FileSha256(path) != file.Sha256) { if (problems.Count < 10) problems.Add("changed: " + file.Path); else problems.Add(""); }
            }
            catch (Exception e) when (e is IOException or UnauthorizedAccessException or InvalidDataException or ArgumentException) { if (problems.Count < 10) problems.Add("unreadable: " + file.Path); else problems.Add(""); }
        }
        var shown = problems.Where(p => p.Length > 0).ToList();
        if (problems.Count > shown.Count) shown.Add($"and {problems.Count - shown.Count} more");
        return new(ProductInfo.Version, ProductInfo.Commit, manifest.Version, manifest.Commit, problems.Count == 0 ? "passed" : "failed", checkedFiles, shown);
    }

    // ---- What ran -------------------------------------------------------------------------------------------------

    /// <summary>Reads the bundled Quad Views layer's log (<see cref="ParseQuadViewsLog"/>).</summary>
    public static QuadViewsRun ReadQuadViewsLog(string? path)
    {
        if (path is null || !File.Exists(path)) return new("no-log", null, null, null, null);
        try { return ParseQuadViewsLog(Tail(path, 4L * 1024 * 1024).Split('\n'), File.GetLastWriteTime(path)); }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException) { return new("no-log", null, null, null, null); }
    }

    /// <summary>The last OpenXR instance of DCS in the layer's log: "Application: … (DCS.exe)", then either "… layer will be
    /// bypassed" (it stepped aside) or "Using OpenXR runtime: …" (it ran), and "Eye tracking is supported / not
    /// supported", up to the next instance. Another program's instances (a layer registered in Windows writes this log
    /// for every OpenXR game) are never read as DCS's.</summary>
    public static QuadViewsRun ParseQuadViewsLog(IEnumerable<string> raw, DateTime? logTime = null)
    {
        var lines = raw.Select(l => l.TrimEnd('\r')).ToList();
        static string? App(string line) => line.IndexOf("Application: ", StringComparison.Ordinal) is var at and >= 0 ? line[(at + 13)..].Trim() : null;
        var instances = Enumerable.Range(0, lines.Count).Where(i => App(lines[i]) is not null).ToList();
        if (instances.Count == 0 && lines.Count == 0) return new("no-log", null, null, null, logTime);
        var start = instances.LastOrDefault(i => IsDcsApplication(App(lines[i])!), -1);
        if (instances.Count > 0 && start < 0) return new("other-app", App(lines[instances[^1]]), null, null, logTime);
        var end = instances.FirstOrDefault(i => i > start, lines.Count);
        var block = lines.Skip(Math.Max(0, start)).Take(end - Math.Max(0, start)).ToList();
        string? application = start >= 0 ? App(lines[start]) : null;
        string? runtime = null; bool? eye = null; bool bypassed = false; var gaze = new LastFlight.GazeEvidence();
        foreach (var line in block)
        {
            if (line.Contains("layer will be bypassed", StringComparison.Ordinal)) bypassed = true;
            if (line.IndexOf("Using OpenXR runtime: ", StringComparison.Ordinal) is var r and >= 0) runtime = line[(r + 22)..].Trim();
            if (line.Contains("Eye tracking is supported", StringComparison.Ordinal)) eye = true;
            else if (line.Contains("Eye tracking is not supported", StringComparison.Ordinal)) eye = false;
            gaze.Add(line);
        }
        return new(bypassed ? "bypassed" : runtime is not null ? "ran" : "started", application, runtime, eye, logTime, eye == true && gaze.NeverCame);
    }

    /// <summary>"DCS (DCS.exe)": the layer writes the executable's name in brackets after the application name.</summary>
    internal static bool IsDcsApplication(string application)
    {
        var open = application.LastIndexOf('(');
        var executable = open >= 0 && application.EndsWith(')') ? application[(open + 1)..^1].Trim() : null;
        return executable is not null ? executable.Equals("DCS.exe", StringComparison.OrdinalIgnoreCase)
            : application.StartsWith("DCS", StringComparison.OrdinalIgnoreCase);
    }

    [GeneratedRegex(@"^(?<time>\d{4}-\d\d-\d\d \d\d:\d\d:\d\d\.\d{3}) \S+ DCS launch: (?<what>.*)$")] private static partial Regex LaunchLineRegex();

    /// <summary>What app.log's "DCS launch:" line says for Launch in 2D (a VR launch names the headset software there).</summary>
    public const string LaunchIn2DNote = "in 2D (--force_disable_VR)";

    /// <summary>One app.log line as the app and the CLI write it (local time, version, text): what
    /// <see cref="LaunchLineRegex"/> reads.</summary>
    public static string AppLogLine(string text, DateTimeOffset at) => $"{LogClock.Milliseconds(at)} {ProductInfo.Version} {text}";

    /// <summary>An error as app.log may keep it when its message can name what is on the PC (a process, a path): only
    /// its type and HResult, e.g. "Win32Exception 0x80004005".</summary>
    public static string ErrorKind(Exception error) => $"{error.GetType().Name} 0x{error.HResult:X8}";

    /// <summary>Appends <paramref name="text"/> to app.log at <paramref name="path"/>, which goes to app.log.old past 1 MB.
    /// Throws on IO errors; callers that must never fail catch them.</summary>
    public static void AppendAppLog(string path, string text)
    {
        Directory.CreateDirectory(Path.GetDirectoryName(Path.GetFullPath(path))!);
        var info = new FileInfo(path);
        if (info.Exists && info.Length > 1024 * 1024) File.Move(path, path + ".old", overwrite: true);
        File.AppendAllText(path, AppLogLine(text, DateTimeOffset.Now) + Environment.NewLine);
    }

    /// <summary>Whether the DCS session that started at <paramref name="sessionStart"/> was started with Launch DCS: an
    /// app.log "DCS launch:" line (local time) from 5 minutes before to 2 minutes after the session's start. A line with
    /// <see cref="LaunchIn2DNote"/> was Launch in 2D.</summary>
    public static LaunchEvidence ParseLastLaunch(IEnumerable<string> appLog, DateTimeOffset? sessionStart, TimeZoneInfo? zone = null)
    {
        zone ??= TimeZoneInfo.Local;
        var launches = new List<(DateTimeOffset At, bool In2D)>();
        foreach (var line in appLog)
            if (LaunchLineRegex().Match(line.TrimEnd('\r')) is { Success: true } m
                && DateTime.TryParseExact(m.Groups["time"].Value, "yyyy-MM-dd HH:mm:ss.fff", CultureInfo.InvariantCulture, DateTimeStyles.None, out var local))
                launches.Add((new DateTimeOffset(local, zone.GetUtcOffset(local)), m.Groups["what"].Value.StartsWith(LaunchIn2DNote, StringComparison.Ordinal)));
        if (sessionStart is not { } start)
        {
            if (launches.Count == 0) return new("no-session", null, null);
            var last = launches.MaxBy(l => l.At);
            return new("no-session", last.At, null, last.In2D);
        }
        var matches = launches.Where(l => l.At >= start.AddMinutes(-5) && l.At <= start.AddMinutes(2)).OrderByDescending(l => l.At).ToList();
        if (matches.Count > 0) return new("launch-dcs", matches[0].At, start, matches[0].In2D);
        var before = launches.Where(l => l.At <= start).OrderByDescending(l => l.At).Select(l => (DateTimeOffset?)l.At).FirstOrDefault();
        return new("other", before, start) { Later = launches.Where(l => l.At > start).OrderBy(l => l.At).Select(l => (DateTimeOffset?)l.At).FirstOrDefault() };
    }

    private static DateTimeOffset? LogTime(string line) =>
        line.Length > 23 && DateTime.TryParseExact(line[..23], "yyyy-MM-dd HH:mm:ss.fff", CultureInfo.InvariantCulture, DateTimeStyles.None, out var local)
            ? new DateTimeOffset(local, TimeZoneInfo.Local.GetUtcOffset(local)) : null;

    /// <summary><see cref="ParseLastLaunch"/> from the app's app.log (and app.log.old, which it rolls over to) in <paramref name="stateRoot"/>.</summary>
    public static LaunchEvidence ReadLaunchEvidence(string? stateRoot, DateTimeOffset? sessionStart)
    {
        var lines = new List<string>(); var readable = true; DateTimeOffset? from = null;
        if (stateRoot is not null)
            foreach (var name in new[] { "app.log.old", "app.log" })
            {
                var path = Path.Combine(stateRoot, name);
                try
                {
                    if (!File.Exists(path)) continue;
                    var all = Tail(path, 2L * 1024 * 1024).Split('\n');
                    lines.AddRange(all.Where(l => l.Contains("DCS launch: ", StringComparison.Ordinal)));
                    from ??= all.Select(LogTime).FirstOrDefault(t => t is not null);
                }
                catch (Exception e) when (e is IOException or UnauthorizedAccessException) { readable = false; }
            }
        return ParseLastLaunch(lines, sessionStart) with { Covered = readable && sessionStart is { } start && from <= start.AddMinutes(-5) };
    }

    /// <summary>The applied profile against the logs of the last DCS start, one row per part. Every input is optional:
    /// a part without its log says so.</summary>
    /// <param name="appliedAt">When the profile was applied. After the DCS start the flight never had it: a row says so and
    /// no difference counts as a mismatch.</param>
    /// <param name="panelLayer">Whether dcs.log lists the headset panel's layer (<see cref="PanelLayerListed"/>).</param>
    public static IReadOnlyList<RanRow> ConfiguredVsRan(VrProfile? applied, FlightSummary? flight, EngineStatus? engine, PupilShiftStatus? pupil,
        QuadViewsRun? quadViews, LaunchEvidence? launch, string? appliedAppVersion = null, bool? panelLayer = null, DateTimeOffset? appliedAt = null)
    {
        var rows = RanRows(applied, flight, engine, pupil, quadViews, launch, appliedAppVersion, panelLayer);
        if (applied is null || appliedAt is not { } at || (flight?.Start ?? launch?.SessionStart) is not { } began || at <= began) return rows;
        var time = LogClock.Minutes(at.LocalDateTime);
        // The files installed now are no matter of that flight: their row stays as it is.
        return [new("Settings", $"applied {time}, after this DCS start", "not used yet: they start with the next DCS start", false) { Set = "Applied " + time + ", after this start", Said = "Not used yet: they start with the next launch" },
            .. rows.Select(r => r.Part == "Installed files" ? r : r with { Mismatch = false })];
    }
    private static List<RanRow> RanRows(VrProfile? applied, FlightSummary? flight, EngineStatus? engine, PupilShiftStatus? pupil,
        QuadViewsRun? quadViews, LaunchEvidence? launch, string? appliedAppVersion, bool? panelLayer)
    {
        var rows = new List<RanRow>();
        var p = applied?.ForLaunch();
        string OnOff(bool on) => on ? "on" : "off";
        var noProfile = "no profile applied";
        // The page's words (RanRow.Shown); what the report ZIP says stays as the logs name it.
        const string noLog = "No log from this flight";
        static string Say(string state, string summary) => state == "not-installed" ? "Not installed" : summary;
        static string Span(double seconds) => string.Create(CultureInfo.InvariantCulture, $"{(seconds < 60 ? seconds : seconds / 60):0} {(seconds < 60 ? "s" : "min")}");
        // Launch in 2D: DCS ran on the monitor and opened no OpenXR session, so the VR layers (Quad Views, pupil shift and
        // Depth boost, OFXR, Cheeky) had nothing to do. Their rows say so instead of a mismatch; their logs, if any, are
        // from an earlier VR flight. Engine Optimizations, the CPU optimizations and 3D audio run on the monitor too.
        var in2D = launch is { State: "launch-dcs", In2D: true };
        void AddVr(string part, string configured, string ran, bool mismatch, string? said = null, string? name = null, string? set = null) =>
            rows.Add((in2D ? new RanRow(part, configured, NotExpectedIn2D, false) : new RanRow(part, configured, ran, mismatch)) with { Name = name, Set = set, Said = in2D ? "Not used: DCS ran in 2D" : said });
        // A layer that was not loaded leaves its last log as it was: one from before this DCS start says nothing about it.
        bool Old(DateTime? written) => launch?.SessionStart is { } began && written is { } at && FlightFeatures.Before(began, at);
        static string Clock(DateTimeOffset at) => LogClock.Minutes(at.LocalDateTime);
        rows.Add(new("DCS start", "Launch DCS (gives DCS the profile's OpenXR settings)", launch?.State switch
        {
            "launch-dcs" when in2D => $"Launch in 2D at {Clock(launch.LaunchedAt!.Value)} (DCS on the monitor)",
            "launch-dcs" => $"Launch DCS at {Clock(launch.LaunchedAt!.Value)}",
            "other" => $"not with Launch DCS (DCS started {Clock(launch.SessionStart!.Value)}{(launch.LaunchedAt is { } before ? $", last Launch DCS {Clock(before)}" : "")})",
            _ => "no DCS session in dcs.log",
        }, launch?.State == "other" && p is not null)
        {
            Set = "With Launch DCS",
            Said = launch?.State switch { "launch-dcs" => null, "other" => $"Without Launch DCS, {Clock(launch.SessionStart!.Value)}{(launch.LaunchedAt is { } last ? $" (last Launch DCS: {Clock(last)})" : "")}", _ => "No DCS start found" },
        });
        // The files Launch DCS installed: by this version, or by an earlier one whose engine and layers a DCS started any
        // other way still runs (GitHub #72: updated, then DCS started from its own shortcut a minute later).
        if (p is not null && appliedAppVersion is not null && appliedAppVersion != ProductInfo.Version)
            rows.Add(new("Installed files", $"this version ({ProductInfo.Version}), at the next Launch DCS or Apply", $"installed by DCS Control {appliedAppVersion}", true));

        // Engine Optimizations: the module's own log of the flight, else the Engine page's reading.
        var engineOn = p?.EngineOptimizations;
        var engineRan = flight?.Engine is { } e
            ? $"{e.On} of {e.Configured} on" + (e.TurnedOff.Count > 0 ? "; turned off for safety: " + string.Join(", ", e.TurnedOff) : "") + (e.NotStarted.Count > 0 ? "; never started: " + string.Join(", ", e.NotStarted) : "")
                + (e.WrapperNote is { } w ? "; " + w : "") + (e.OffAtExit ? "; off with the in-flight key at the end" : "")
            : engine is not null ? $"{engine.State}: {engine.Summary}" : "no module log";
        var engineSaid = flight?.Engine is { } es
            ? $"{es.On} of {es.Configured} parts on" + (es.TurnedOff.Count > 0 ? "; turned off for safety: " + string.Join(", ", es.TurnedOff) : "") + (es.NotStarted.Count > 0 ? "; not started: " + string.Join(", ", es.NotStarted) : "")
                + (es.WrapperNote is { } wrapped ? "; " + wrapped : "") + (es.OffAtExit ? "; off with the key at the end" : "")
            : engine is not null ? Say(engine.State, engine.Summary) : noLog;
        // On with no part on (GitHub #34): launched as with them off, so a module not loaded for them is no mismatch.
        if (applied?.EngineNothingToRun == true)
            rows.Add(new("Engine Optimizations", "on, no part on", "nothing to run (installed as with them off)", false) { Said = "Nothing to run" });
        else rows.Add(new("Engine Optimizations", engineOn is null ? noProfile : OnOff(engineOn.Value), engineRan,
            engineOn == true && (flight?.Engine is { On: 0 } || flight?.Engine is null && engine?.State is "not-installed" or "waiting" or "failed")) { Said = engineSaid });

        // CPU optimizations (DcsCpuOpt.log).
        var cpuWanted = p is null ? null : new[] { (p.EngineCpuOptInflate, "Faster asset decompression"), (p.EngineCpuOptTerrain, "Alternative terrain lookup"),
            (p.EngineCpuOptGroundRoutes, "ground routes"), (p.EngineCpuOptLowPowerPacer, "low-power pacer"), (p.UsesCpuOptSoundCull, "sound culling") }.Where(x => x.Item1).Select(x => x.Item2).ToList();
        var cpuParts = engine?.CpuOpt ?? [];
        rows.Add(new("CPU optimizations", cpuWanted is null ? noProfile : cpuWanted.Count == 0 ? "off" : string.Join(", ", cpuWanted),
            cpuParts.Count == 0 ? "no DcsCpuOpt.log since install" : string.Join("; ", cpuParts.Select(c => c.Name + ": " + c.State + (c.Reason is null ? "" : " (" + c.Reason + ")"))),
            cpuWanted is { Count: > 0 } && cpuParts.Count > 0 && cpuParts.All(c => c.State != "on")) 
        {
            Set = cpuWanted is null ? null : string.Join(", ", cpuWanted.Select(PageName)),
            Said = cpuParts.Count == 0 ? "No log since the install" : string.Join("; ", cpuParts.Select(c => PageName(c.Name) + ": " + c.State + (c.Reason is null ? "" : " (" + c.Reason + ")"))),
        });
        static string PageName(string name) => name switch { "ground routes" => "Faster ground vehicle routes", "low-power pacer" => "Low-power frame pacing", "sound culling" => "Fewer sound updates", _ => name };

        // Quad Views: the bundled layer's own log; another provider has no log here. With Quad Views off an older log is
        // shown as it is, with its time.
        var quadOld = p is not null && p.QuadViews != QuadProvider.None && Old(quadViews?.LogTime) ? quadViews!.LogTime : null;
        if (quadOld is not null) quadViews = new("no-log", null, null, null, null);
        var quadWanted = p is null ? noProfile : p.QuadViews switch
        {
            QuadProvider.None => "off",
            QuadProvider.PimaxNative => "Pimax's own Quad Views",
            _ => p.UsesBundledQuadViews ? "bundled Quad Views" : "Quad Views from another folder",
        };
        var quadRan = quadViews?.State switch
        {
            "ran" => "ran" + (quadViews.Runtime is { } rt ? " on " + rt : "") + (quadViews.EyeTracking is { } et ? et ? quadViews.NoGaze ? ", eye tracking supported, but NO gaze arrived" : ", eye tracking supported" : ", eye tracking NOT supported" : ""),
            "bypassed" => "bypassed (\"layer will be bypassed\": DCS did not ask for quad views with D3D11)",
            "started" => "loaded, no runtime line",
            "other-app" => "no DCS start in Quad-Views-Foveated.log (last written for " + quadViews.Application + ")",
            _ => quadOld is { } last ? $"no log from this DCS start (Quad-Views-Foveated.log is from {LogClock.Minutes(last)})" : "no Quad-Views-Foveated.log",
        } + (quadViews?.LogTime is { } qt ? $" [log {LogClock.Minutes(qt)}]" : "");
        // Quad Views off in the profile, yet the layer wrote its log for this DCS start: the pilot's own install ran (a VR
        // profile with none of our layers leaves it on, GitHub #65).
        if (p?.QuadViews == QuadProvider.None && quadViews?.State is "ran" or "started" or "bypassed"
            && quadViews?.LogTime is { } written && launch?.SessionStart is { } session && written >= session.LocalDateTime.AddMinutes(-1))
            quadRan = "your own Quad Views: " + quadRan;
        AddVr("Quad Views", quadWanted, quadRan, p?.QuadViews == QuadProvider.QuadViewsFoveated && quadViews?.State is "bypassed" or "no-log" or "other-app"
            || p?.QuadViews == QuadProvider.QuadViewsFoveated && p.Gaze == GazeMode.EyeTracked && (quadViews?.EyeTracking == false || quadViews?.NoGaze == true),
            (quadRan.StartsWith("your own", StringComparison.Ordinal) ? "Your own Quad Views: " : "") + quadViews?.State switch
            {
                "ran" => "Ran" + (quadViews.Runtime is { } runtime ? " on " + runtime : "") + (quadViews.EyeTracking is { } eyes ? quadViews.NoGaze ? ", no gaze from the headset" : eyes ? ", eye tracking available" : ", no eye tracking" : ""),
                "bypassed" => "Not used: DCS did not ask for Quad Views",
                "started" => "Loaded, nothing more recorded",
                "other-app" => "No DCS start recorded (last used by " + quadViews.Application + ")",
                _ => noLog,
            } + (quadViews?.LogTime is { } seen ? $" ({LogClock.Minutes(seen)})" : ""));

        // Even lights: only when a part of it stayed off.
        if (p?.UsesEvenLights == true && engine?.Warnings.Where(w => EngineOptimizations.LightFixes.Any(f => w.StartsWith(f.Name, StringComparison.Ordinal))).ToArray() is { Length: > 0 } even)
            AddVr("Light fixes", "on", string.Join(" ", even), true);

        // Pupil shift and Depth boost: the pupil shift layer's log.
        var pupilOld = Old(pupil?.LogTime); if (pupilOld) pupil = null;
        var pupilWanted = p?.UsesPupilShift;
        AddVr("Pupil shift", pupilWanted is null ? noProfile : OnOff(pupilWanted.Value), pupil is null ? pupilOld ? "no layer log from this DCS start" : "no layer log" : $"{pupil.State}: {pupil.Summary}",
            pupilWanted == true && pupil?.State is not ("working" or "waiting") || pupilWanted == false && pupil?.State == "working", pupil is null ? noLog : Say(pupil.State, pupil.Summary));
        var depthWanted = p?.UsesDepthBoost;
        AddVr("Depth boost", depthWanted is null ? noProfile : OnOff(depthWanted.Value), pupil?.Depth is { } d ? $"{d.State}: {d.Summary}" : pupilOld ? "no layer log from this DCS start" : "no depth line in the layer log",
            depthWanted == true && pupil?.Depth is null or { State: "off" or "no-gaze" or "no-engine" or "engine-stopped" }, pupil?.Depth is { } depth ? Say(depth.State, depth.Summary) : noLog);

        // Frame generation (OFXR flight log of the session).
        var fgWanted = p is null ? noProfile : p.FrameGen == FrameGeneration.Off ? "off" : p.FrameGen + (p.FrameGenFactor == VrProfile.FrameGenAuto ? ", Auto" : p.FrameGenFactor == VrProfile.FrameGenNative ? ", Native" : $", {p.FrameGenFactor}x");
        var fgLogOff = p is { DiagnosticRecorder: false } && p.FrameGen != FrameGeneration.Off;
        // A flight all in Native leaves the log without a second to count: nothing was generated, as asked.
        var fgNative = p is { StartsNative: true } && flight is { Framegen: null, FramegenLog: true };
        var fgRan = fgNative ? "Native, no generated frames" : flight?.Framegen is { } fg ? (fg.SecondsNative > 0 ? $"Native {fg.SecondsNative} s, " : "") + $"1x {fg.Seconds1x} s, 2x {fg.Seconds2x} s, 3x {fg.Seconds3x} s, {fg.Switches} switches" + (fg.Cadence ? ", only when needed" : "") : fgLogOff ? "not known: the frame generation log is off"
            : "no OFXR flight log for this session";
        AddVr("Frame generation (OFXR)", fgWanted, fgRan, p is { DiagnosticRecorder: true } && p.FrameGen != FrameGeneration.Off && flight is not null && flight.Framegen is null && !fgNative,
            fgNative ? fgRan : flight?.Framegen is { } g ? (g.SecondsNative > 0 ? $"Native {Span(g.SecondsNative)}, " : "") + $"1× {Span(g.Seconds1x)}, 2× {Span(g.Seconds2x)}, 3× {Span(g.Seconds3x)}, changed {g.Switches} {(g.Switches == 1 ? "time" : "times")}" + (g.Cadence ? ", only when needed" : "") : fgLogOff ? "Not known: the frame generation log is off" : noLog,
            "Frame generation", fgWanted.Replace("Nvidia", "NVIDIA", StringComparison.Ordinal).Replace("2x", "2×", StringComparison.Ordinal).Replace("3x", "3×", StringComparison.Ordinal));

        // Headset panel (GitHub #90): OFXR draws it and writes no log when it runs for the panel alone, so what is known is
        // whether DCS had its layer, from the list in dcs.log.
        var panelKey = p is not null && NeuralHotkeys.Bound(p.DiagnosticOverlayKey, NeuralHotkeys.DiagnosticDefault);
        var panelOn = p?.UsesHeadsetPanel == true;
        AddVr("Headset panel", p is null ? noProfile : !panelOn ? "off" : "on, " + (panelKey ? "key " + NeuralHotkeys.Label(p.DiagnosticOverlayKey) : "no key") + (p.DiagnosticOverlayAtStart ? ", shown at start" : ""),
            panelLayer switch { true when !panelOn && p?.UsesHeadTurnCompensation == true => "off (OFXR was loaded for Fast head-turn compensation)", true => "its layer (OFXR) was loaded", false => panelOn ? "not loaded: DCS had no panel layer (OFXR) at this start" : "not loaded", _ => "no OpenXR layer list in dcs.log" },
            panelOn && panelLayer == false, panelLayer switch { true when !panelOn && p?.UsesHeadTurnCompensation == true => "Off", true => "Loaded", false => "Not loaded", _ => noLog });

        // Fast head-turn compensation, while it is on: the same layer.
        if (p?.UsesHeadTurnCompensation == true)
            AddVr("Fast head-turn compensation", "on", panelLayer switch { true => "its layer (OFXR) was loaded", false => "not loaded: DCS had no OFXR layer at this start", _ => "no OpenXR layer list in dcs.log" },
                panelLayer == false, panelLayer switch { true => "Loaded", false => "Not loaded", _ => noLog });

        // DLSS 5 / Foveated SR (Cheeky).
        var cheekyWanted = p is null ? noProfile : p.NeuralRendering ? "DLSS 5" + (p.UsesQuadFocus ? " on the focus area" : "") : p.UsesFoveatedDlss ? "Foveated SR" : p.NeuralStandby ? "DLSS 5 off, loaded to turn on in flight" : "off";
        var cheekyRan = flight?.Dlss5 is { } n ? n.State + (n.Version is { } v ? " " + v : "") + (n.Error is { } err ? ": " + err : "") + (n.Rejected > 0 ? ", some frames skipped" : "") + (n.OnAtExit is { } on ? on ? ", on at exit" : ", off at exit" : "") : "no Cheeky log for this session";
        AddVr("DLSS 5 / Foveated SR (Cheeky)", cheekyWanted, cheekyRan, p?.UsesCheeky == true && flight is not null && (p.NeuralStandby ? flight.Dlss5?.State == "failed" : flight.Dlss5?.State != "ran"),
            flight?.Dlss5 is null ? noLog : cheekyRan.Replace("not-started", "not started", StringComparison.Ordinal),
            p?.NeuralRendering == true ? "DLSS 5" : p?.UsesFoveatedDlss == true ? "Foveated Super Resolution" : "DLSS 5 and Foveated Super Resolution",
            p?.NeuralRendering != true && p?.UsesFoveatedDlss == true ? "on" : p?.NeuralRendering == true ? p.UsesQuadFocus ? "on, focus area" : "on" : null);

        // DLSS improvements: both columns name the parts by the page's labels (Configured in the page's order); Ran comes
        // from the module's "dlss repair: summary" lines, auto exposure from its DLSS creation lines (the flags DLSS was
        // created with: DCS takes it at mission start).
        var dlssOn = p is null ? null : DlssParts.All.OrderBy(x => !x.Live).Where(x => p.UsesDlssImprovements && x.Get(p)).ToList();
        var summarized = dlssOn?.Count(x => x.SummaryName is not null) ?? 0;
        var autoExposure = dlssOn?.FirstOrDefault(x => x.SummaryName is null);
        var dr = flight?.DlssRepair;
        static string Labels(IEnumerable<string> names) => string.Join(", ", names.Select(n => DlssParts.All.FirstOrDefault(x => x.SummaryName == n)?.Label ?? n));
        var noSummary = dr is null || dr.Summaries == 0;
        var dlssRan = summarized == 0 ? ""
            : noSummary ? "no DLSS summary in the module log"
            : (dr!.Worked.Count > 0 ? "worked: " + Labels(dr.Worked) : "nothing worked")
              + (dr.Idle.Count > 0 ? "; on, idle: " + Labels(dr.Idle) : "")
              + string.Create(CultureInfo.InvariantCulture, $"; {dr.Repaired} repairs, {dr.Injected} motion fixes")
              + (dr.Toned + dr.ToneMissed > 0 ? string.Create(CultureInfo.InvariantCulture, $", {dr.Toned} in DLSS 5 tones") + (dr.ToneMissed > 0 ? $", {dr.ToneMissed} left to DLSS 5" : "") : "")
              + (dr.Faults is { } fault ? "; " + fault : dr.FaultCount > 0 ? $"; {dr.FaultCount} faults" : "");
        var exposureMissing = autoExposure is not null && dr is { Created: > 0, CreatedWithAutoExposure: 0 };
        if (autoExposure is not null)
            dlssRan += (dlssRan.Length > 0 ? "; " : "") + autoExposure.Label + ": " + (dr is not { Created: > 0 } c ? "not checked"
                : c.CreatedWithAutoExposure == c.Created ? "on" : c.CreatedWithAutoExposure == 0 ? "not applied"
                : string.Create(CultureInfo.InvariantCulture, $"on in {c.CreatedWithAutoExposure} of {c.Created} DLSS creations"));
        AddVr("DLSS improvements", dlssOn is null ? noProfile : dlssOn.Count == 0 ? "off" : string.Join(", ", dlssOn.Select(x => x.Label)), dlssRan,
            exposureMissing || summarized > 0 && flight is not null && (noSummary ? flight.Engine is not null : dr!.Worked.Count == 0 || dr.Faults is not null),
            dlssRan.Replace("no DLSS summary in the module log", noLog, StringComparison.Ordinal));

        // 3D audio (the module's audio lines).
        var audioWanted = p?.UsesBinauralAudio;
        rows.Add(new("3D audio", audioWanted is null ? noProfile : OnOff(audioWanted.Value), flight?.Audio is { } a ? $"{a.State}: {a.Summary}" : "no audio line in the module log",
            audioWanted == true && flight is not null && flight.Audio?.State != "running" || audioWanted == false && flight?.Audio?.State == "running") { Said = flight?.Audio is { } heard ? Say(heard.State, heard.Summary) : noLog });
        return rows;
    }

    /// <summary>Whether the DCS that wrote <paramref name="dcsLog"/> had the layer that draws the headset panel (OFXR), from
    /// the OpenXR layer list DCS logs when it starts VR; null when it lists none (on the monitor) or cannot be read.</summary>
    public static bool? PanelLayerListed(string? dcsLog)
    {
        try
        {
            if (dcsLog is null || !File.Exists(dcsLog)) return null;
            var head = SharedFile.ReadHead(dcsLog, 256 * 1024);
            return head.Contains("OpenXR: Available Layers:", StringComparison.Ordinal) ? head.Contains("Name=XR_APILAYER_XRFrameBridge_", StringComparison.Ordinal) : null;
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException) { return null; }
    }

    /// <summary>The "Ran" cell of a VR layer's row after Launch in 2D.</summary>
    public const string NotExpectedIn2D = "not expected to run: DCS was started in 2D";

    /// <summary>The table as text (summary.txt, the Copy button): one aligned line per part, "!!" before a mismatch.</summary>
    public static string FormatRanTable(IReadOnlyList<RanRow> rows, string set = "Configured", string ran = "Ran at the last DCS start")
    {
        var part = Math.Max(4, rows.Count == 0 ? 0 : rows.Max(r => r.Part.Length));
        var configured = Math.Min(40, Math.Max(set.Length, rows.Count == 0 ? 0 : rows.Max(r => r.Configured.Length)));
        var text = new StringBuilder();
        text.Append("   ").Append("Part".PadRight(part)).Append("  ").Append(set.PadRight(configured)).Append("  ").Append(ran).Append('\n');
        foreach (var r in rows) text.Append(r.Mismatch ? "!! " : "   ").Append(r.Part.PadRight(part)).Append("  ").Append(r.Configured.PadRight(configured)).Append("  ").Append(r.Ran).Append('\n');
        return text.ToString();
    }

    // ---- Other tools, OpenXR layers, XR_* variables ---------------------------------------------------------------

    /// <summary>Programs that hook DCS, the headset or OpenXR, by process name (without .exe), with the name shown.</summary>
    internal static readonly IReadOnlyDictionary<string, string> KnownTools = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase)
    {
        ["OpenKneeboard"] = "OpenKneeboard", ["OpenKneeboardApp"] = "OpenKneeboard",
        ["ProcessLasso"] = "Process Lasso", ["ProcessGovernor"] = "Process Lasso",
        ["SR-ClientRadio"] = "SRS (SimpleRadio)", ["SR-Server"] = "SRS server",
        ["VAICOMPRO"] = "VAICOM", ["VoiceAttack"] = "VoiceAttack",
        ["obs64"] = "OBS Studio", ["obs32"] = "OBS Studio", ["Streamlabs OBS"] = "Streamlabs",
        ["RTSS"] = "RivaTuner Statistics Server", ["RTSSHooksLoader64"] = "RivaTuner Statistics Server", ["MSIAfterburner"] = "MSI Afterburner",
        ["SimHubWPF"] = "SimHub", ["TrackIR5"] = "TrackIR", ["opentrack"] = "opentrack",
        ["Tacview"] = "Tacview", ["Tacview64"] = "Tacview",
        ["SimShaker for Aviators"] = "SimShaker for Aviators", ["SimShakerForAviators"] = "SimShaker for Aviators", ["SimShaker"] = "SimShaker", ["SimHaptic"] = "SimHaptic",
        ["XRNeckSafer"] = "XRNeckSafer", ["companion"] = "OpenXR Toolkit companion (companion.exe)",
        ["VirtualDesktop.Streamer"] = "Virtual Desktop Streamer", ["VirtualDesktop.Service"] = "Virtual Desktop Service",
        ["steamlink"] = "Steam Link", ["SteamLink"] = "Steam Link", ["vrserver"] = "SteamVR", ["vrcompositor"] = "SteamVR compositor",
        ["OVRServer_x64"] = "Meta Quest Link (Oculus runtime)", ["OculusClient"] = "Meta Quest Link app",
        ["PimaxClient"] = "Pimax Play", ["pi_server"] = "Pimax runtime (pi_server)", ["PiServiceLauncher"] = "Pimax service",
        ["VarjoHome"] = "Varjo Base", ["Varjo.HomeService"] = "Varjo Base", ["MixedRealityPortal"] = "Windows Mixed Reality",
        ["LeapSvc"] = "Ultraleap tracking service", ["VectorXR"] = "VectorXR",
        ["joystick_gremlin"] = "Joystick Gremlin", ["SimAppPro"] = "WinWing SimAppPro", ["VKBDevCfg-C"] = "VKB device config",
        ["StreamDeck"] = "Elgato Stream Deck", ["Discord"] = "Discord (overlay)", ["Overwolf"] = "Overwolf (overlay)",
        ["NVIDIA Share"] = "NVIDIA overlay", ["NVIDIA app"] = "NVIDIA app", ["fpsVR"] = "fpsVR", ["XSOverlay"] = "XSOverlay", ["OVR Toolkit"] = "OVR Toolkit",
        ["OVRToolkit"] = "OVR Toolkit", ["Bandicam"] = "Bandicam", ["Medal"] = "Medal", ["XSplit.Core"] = "XSplit", ["Fraps"] = "Fraps",
        ["OpenXR-MotionCompensation"] = "OpenXR Motion Compensation", ["OXRMC_Tracker"] = "OpenXR Motion Compensation",
        ["Helios.ControlCenter"] = "Helios", ["ControlCenter"] = "Helios Control Center", ["DCS-BIOS"] = "DCS-BIOS",
        ["DCS"] = "DCS",
    };

    /// <summary>Process names of this PC, without command lines (tests replace it).</summary>
    internal static Func<IEnumerable<string>> ProcessNames { get; set; } = () =>
    {
        var names = new List<string>();
        foreach (var process in Process.GetProcesses()) using (process) try { names.Add(process.ProcessName); } catch (InvalidOperationException) { }
        return names;
    };

    /// <summary>The known VR-related tools among <paramref name="processNames"/>, by name only: "OpenKneeboard (OpenKneeboardApp.exe)".</summary>
    internal static IReadOnlyList<string> RunningTools(IEnumerable<string> processNames, Func<string, string>? rights = null) =>
        processNames.Where(n => KnownTools.ContainsKey(n)).Distinct(StringComparer.OrdinalIgnoreCase)
            .Select(n => $"{KnownTools[n]} ({n}.exe){rights?.Invoke(n)}").Order(StringComparer.OrdinalIgnoreCase).ToList();

    /// <summary>Whether a program runs as administrator, by process name; null when Windows does not say (tests replace it).</summary>
    internal static Func<string, bool?> RunsElevated { get; set; } = ReadElevated;

    /// <summary>The elevation Windows gives for the processes of that name: true when one runs as administrator, null when
    /// none can be read (a service, or none runs).</summary>
    internal static bool? ReadElevated(string name)
    {
        bool? result = null;
        foreach (var process in Process.GetProcessesByName(name))
            using (process)
            {
                var handle = IntPtr.Zero; var token = IntPtr.Zero;
                try
                {
                    handle = OpenProcess(0x1000 /* PROCESS_QUERY_LIMITED_INFORMATION */, false, (uint)process.Id);
                    if (handle == IntPtr.Zero || !OpenProcessToken(handle, 8 /* TOKEN_QUERY */, out token)
                        || !GetTokenInformation(token, 20 /* TokenElevation */, out var elevated, sizeof(int), out _)) continue;
                    if (elevated != 0) return true;
                    result = false;
                }
                finally { if (token != IntPtr.Zero) CloseHandle(token); if (handle != IntPtr.Zero) CloseHandle(handle); }
            }
        return result;
    }
    [System.Runtime.InteropServices.DllImport("kernel32.dll", SetLastError = true)] private static extern IntPtr OpenProcess(uint access, bool inherit, uint processId);
    [System.Runtime.InteropServices.DllImport("kernel32.dll")] private static extern bool CloseHandle(IntPtr handle);
    [System.Runtime.InteropServices.DllImport("advapi32.dll", SetLastError = true)] private static extern bool OpenProcessToken(IntPtr process, uint access, out IntPtr token);
    [System.Runtime.InteropServices.DllImport("advapi32.dll", SetLastError = true)] private static extern bool GetTokenInformation(IntPtr token, int kind, out int value, int length, out int needed);

    /// <summary>The known tools with their rights: a program that runs as administrator may not be reached by a DCS that does
    /// not (GitHub #75, a head tracker DCS no longer saw).</summary>
    internal static string ToolsText()
    {
        IReadOnlyList<string> tools;
        try { tools = RunningTools(ProcessNames(), name => RunsElevated(name) switch { true => ", as administrator", false => "", null => ", rights not readable" }); }
        catch (Exception e) when (e is InvalidOperationException or System.ComponentModel.Win32Exception or UnauthorizedAccessException) { return "Running programs could not be listed: " + e.Message + "\n"; }
        return "VR-related programs running when the package was made (process names and administrator rights, never command lines):\n"
            + (tools.Count == 0 ? "  none of the known ones\n" : string.Concat(tools.Select(t => "  " + t + "\n")))
            + "Launch DCS always starts DCS without administrator rights.\n"
            + "Known ones: " + string.Join(", ", KnownTools.Values.Distinct().Order(StringComparer.OrdinalIgnoreCase)) + ".\n";
    }

    /// <summary>The OpenXR layers registered for all users and this user (tests replace it).</summary>
    internal static Func<IEnumerable<(string Hive, string Kind, string Manifest, bool Enabled)>> RegisteredLayers { get; set; } = () =>
    {
        var layers = new List<(string, string, string, bool)>();
        foreach (var (hive, name) in new[] { (Registry.LocalMachine, "HKLM"), (Registry.CurrentUser, "HKCU") })
            foreach (var kind in new[] { "Implicit", "Explicit" })
                try
                {
                    using var key = hive.OpenSubKey(@"SOFTWARE\Khronos\OpenXR\1\ApiLayers\" + kind);
                    foreach (var manifest in key?.GetValueNames() ?? []) layers.Add((name, kind, manifest, Equals(key!.GetValue(manifest), 0)));
                }
                catch (Exception e) when (e is System.Security.SecurityException or UnauthorizedAccessException or IOException) { }
        return layers;
    };

    /// <summary>A layer manifest's name, versions, library (as written, and resolved next to the manifest when
    /// relative) and the variables that switch it off or on.</summary>
    internal static LayerManifest DescribeLayerManifest(string hive, string kind, bool enabled, string manifest)
    {
        if (!File.Exists(manifest)) return new(hive, kind, enabled, manifest, null, null, null, null, null, null, "file missing");
        try
        {
            using var document = JsonDocument.Parse(File.ReadAllText(manifest), new JsonDocumentOptions { AllowTrailingCommas = true, CommentHandling = JsonCommentHandling.Skip });
            if (!document.RootElement.TryGetProperty("api_layer", out var layer) || layer.ValueKind != JsonValueKind.Object)
                return new(hive, kind, enabled, manifest, null, null, null, null, null, null, "no api_layer object");
            string? Text(JsonElement parent, string name) => parent.TryGetProperty(name, out var v) ? v.ValueKind == JsonValueKind.String ? v.GetString() : v.ToString() : null;
            string? Variable(string name) => layer.TryGetProperty(name, out var v) ? v.ValueKind == JsonValueKind.Object ? string.Join(", ", v.EnumerateObject().Select(p => p.Name + (p.Value.ToString() is { Length: > 0 } value ? "=" + value : ""))) : v.ToString() : null;
            var library = Text(layer, "library_path");
            if (library is not null && !Path.IsPathRooted(library) && Path.GetDirectoryName(manifest) is { } folder) library = Path.GetFullPath(Path.Combine(folder, library));
            var problem = library is not null && !File.Exists(library) ? "library missing" : null;
            return new(hive, kind, enabled, manifest, Text(layer, "name"), Text(layer, "api_version"), Text(layer, "implementation_version"), library,
                Variable("disable_environment"), Variable("enable_environment"), problem);
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException or JsonException) { return new(hive, kind, enabled, manifest, null, null, null, null, null, null, "unreadable: " + e.Message); }
    }

    internal static string LayersText(IEnumerable<LayerManifest> layers)
    {
        var text = new StringBuilder("OpenXR API layers (the manifests' contents; paths have the user folder removed):\n");
        var any = false;
        foreach (var l in layers)
        {
            any = true;
            text.Append(CultureInfo.InvariantCulture, $"- {l.Hive} {l.Kind} {(l.Enabled ? "enabled" : "disabled")}: {l.Name ?? "(no name)"}");
            if (l.ImplementationVersion is not null) text.Append(" version ").Append(l.ImplementationVersion);
            if (l.Version is not null) text.Append(" (API ").Append(l.Version).Append(')');
            text.Append('\n').Append("    manifest ").Append(l.ManifestPath).Append('\n');
            if (l.Library is not null) text.Append("    library ").Append(l.Library).Append('\n');
            if (l.DisableEnvironment is not null) text.Append("    disable_environment ").Append(l.DisableEnvironment).Append('\n');
            if (l.EnableEnvironment is not null) text.Append("    enable_environment ").Append(l.EnableEnvironment).Append('\n');
            if (l.Problem is not null) text.Append("    problem: ").Append(l.Problem).Append('\n');
        }
        if (!any) text.Append("  none registered\n");
        return text.ToString();
    }

    /// <summary>The XR_* environment variables: this user's, the machine's (registry) and the ones DCS Control itself
    /// runs with (tests replace it).</summary>
    internal static Func<IEnumerable<(string Scope, string Name, string Value)>> XrEnvironment { get; set; } = () =>
    {
        var found = new List<(string, string, string)>();
        foreach (var (scope, target) in new[] { ("user", EnvironmentVariableTarget.User), ("system", EnvironmentVariableTarget.Machine), ("this app", EnvironmentVariableTarget.Process) })
            try
            {
                foreach (System.Collections.DictionaryEntry v in Environment.GetEnvironmentVariables(target))
                    if (v.Key is string name && name.StartsWith("XR_", StringComparison.OrdinalIgnoreCase)) found.Add((scope, name, v.Value as string ?? ""));
            }
            catch (Exception e) when (e is System.Security.SecurityException or UnauthorizedAccessException) { }
        return found;
    };

    internal static string XrEnvironmentText(IEnumerable<(string Scope, string Name, string Value)> variables)
    {
        var list = variables.OrderBy(v => v.Scope, StringComparer.Ordinal).ThenBy(v => v.Name, StringComparer.OrdinalIgnoreCase).ToList();
        return "XR_* environment variables (an XR_RUNTIME_JSON or XR_ENABLE_API_LAYERS set here changes what DCS loads):\n"
            + (list.Count == 0 ? "  none\n" : string.Concat(list.Select(v => $"  {v.Scope}: {v.Name}={v.Value}\n")));
    }

    // ---- Windows events --------------------------------------------------------------------------------------------

    /// <summary>Runs one event query (log name, XPath) and returns the events as wevtutil's XML (<c>/f:RenderedXml</c>: the
    /// language-neutral System and EventData fields, with the message in the PC's language next to them), newest first;
    /// null when it cannot run (tests replace it). wevtutil reads only.</summary>
    internal static Func<string, string, string?> EventQuery { get; set; } = (log, query) =>
    {
        try
        {
            var start = new ProcessStartInfo(Path.Combine(Environment.SystemDirectory, "wevtutil.exe")) { UseShellExecute = false, RedirectStandardOutput = true, RedirectStandardError = true, CreateNoWindow = true, StandardOutputEncoding = Encoding.UTF8 };
            foreach (var argument in new[] { "qe", log, "/q:" + query, "/f:RenderedXml", "/c:300", "/rd:true" }) start.ArgumentList.Add(argument);
            using var process = Process.Start(start);
            if (process is null) return null;
            var error = process.StandardError.ReadToEndAsync();
            var output = process.StandardOutput.ReadToEndAsync();
            if (!process.WaitForExit(20000)) { try { process.Kill(true); } catch (InvalidOperationException) { } return null; }
            return process.ExitCode == 0 ? output.Result : null;
        }
        catch (Exception e) when (e is System.ComponentModel.Win32Exception or IOException or InvalidOperationException) { return null; }
    };

    private const string LastWeek = "TimeCreated[timediff(@SystemTime) <= 604800000]";
    /// <summary>The two queries: graphics driver and display events of the System log; crashes, hangs and error reports
    /// of the Application log.</summary>
    internal static readonly (string Log, string Query)[] EventQueries =
    [
        ("System", $"*[System[(Provider[@Name='nvlddmkm'] or Provider[@Name='amdkmdag'] or Provider[@Name='amdwddmg'] or Provider[@Name='Display']) and {LastWeek}]]"),
        ("Application", $"*[System[(Provider[@Name='Application Error'] or Provider[@Name='Application Hang'] or Provider[@Name='Windows Error Reporting']) and {LastWeek}]]"),
    ];
    [GeneratedRegex(@"\bS-1-5-21(?:-\d+){3,4}\b")] private static partial Regex SidRegex();

    /// <summary>One event as wevtutil writes it in XML: the provider (never translated), the event id, its time and level,
    /// its insertion strings (EventData / UserData, in order) and the rendered message when there is one. The computer
    /// and the user's SID (System/Security) are not kept.</summary>
    internal sealed record WindowsEvent(string Provider, string Id, string? Time, string? Level, IReadOnlyList<string> Data, string? Message);

    /// <summary>The events of wevtutil's XML output (one &lt;Event&gt; after another, no root), in order. What does not
    /// parse ends the list.</summary>
    internal static IReadOnlyList<WindowsEvent> ParseEvents(string? xml)
    {
        var events = new List<WindowsEvent>();
        if (string.IsNullOrWhiteSpace(xml)) return events;
        var settings = new System.Xml.XmlReaderSettings { ConformanceLevel = System.Xml.ConformanceLevel.Fragment, DtdProcessing = System.Xml.DtdProcessing.Prohibit, XmlResolver = null, CheckCharacters = false, IgnoreComments = true };
        static System.Xml.Linq.XElement? Child(System.Xml.Linq.XElement? parent, string name) => parent?.Elements().FirstOrDefault(e => e.Name.LocalName == name);
        try
        {
            using var reader = System.Xml.XmlReader.Create(new StringReader(xml), settings);
            reader.MoveToContent();
            while (!reader.EOF)
            {
                if (reader.NodeType != System.Xml.XmlNodeType.Element || reader.LocalName != "Event") { reader.Read(); continue; }
                var element = (System.Xml.Linq.XElement)System.Xml.Linq.XNode.ReadFrom(reader);
                var system = Child(element, "System");
                var data = new List<string>();
                // EventData's Data items in order; UserData holds one provider-defined element with the values inside.
                foreach (var part in element.Elements().Where(e => e.Name.LocalName is "EventData" or "UserData"))
                    foreach (var value in part.Descendants().Where(e => !e.HasElements && e.Name.LocalName != "Binary"))
                        data.Add(value.Value.Trim());
                var message = Child(Child(element, "RenderingInfo"), "Message")?.Value.Trim();
                events.Add(new(Child(system, "Provider")?.Attribute("Name")?.Value ?? "", Child(system, "EventID")?.Value.Trim() ?? "",
                    Child(system, "TimeCreated")?.Attribute("SystemTime")?.Value, Child(system, "Level")?.Value.Trim(), data, string.IsNullOrEmpty(message) ? null : message));
            }
        }
        catch (System.Xml.XmlException) { }
        return events;
    }

    /// <summary>A LiveKernelEvent 141 / 117 report of Windows Error Reporting (a GPU that stopped responding): its event
    /// name is LiveKernelEvent and P1, three insertion strings later (after the response and the cab id), 141 or 117.</summary>
    internal static bool IsGpuLiveKernelEvent(WindowsEvent e)
    {
        var name = e.Data.ToList().FindIndex(d => d.Equals("LiveKernelEvent", StringComparison.OrdinalIgnoreCase));
        return name >= 0 && name + 3 < e.Data.Count && e.Data[name + 3] is "141" or "117";
    }

    /// <summary>The events of one query's XML that matter, newest first, at most <paramref name="keep"/>: every graphics
    /// driver and display event of the System log (nvlddmkm, amdkmdag, Display 4101: a driver reset); of the Application
    /// log the crashes and hangs of DCS.exe and the LiveKernelEvent 141 / 117 reports (a GPU that stopped responding).
    /// Decided on the language-neutral fields only (provider, insertion strings), never on the translated message. The
    /// user, the user's SID and the PC are left out.</summary>
    internal static IReadOnlyList<string> FilterEvents(string log, string? xml, int keep = 60)
    {
        var kept = new List<string>();
        foreach (var e in ParseEvents(xml))
        {
            var forDcs = e.Data.Any(d => d.Contains("DCS.exe", StringComparison.OrdinalIgnoreCase));
            var matters = log == "System" || e.Provider switch
            {
                "Application Error" or "Application Hang" => forDcs,
                "Windows Error Reporting" => forDcs || IsGpuLiveKernelEvent(e),
                _ => false,
            };
            if (!matters) continue;
            var text = new StringBuilder();
            text.Append(CultureInfo.InvariantCulture, $"Event[{kept.Count}]\n  Log Name: {log}\n  Source: {e.Provider}\n");
            if (e.Time is not null) text.Append("  Date: ").Append(e.Time).Append('\n');
            text.Append("  Event ID: ").Append(e.Id).Append('\n');
            if (e.Level is not null) text.Append("  Level: ").Append(e.Level).Append('\n');
            for (var i = 0; i < e.Data.Count; i++)
                if (e.Data[i].Length > 0) text.Append(CultureInfo.InvariantCulture, $"  Data {i + 1}: {e.Data[i]}\n");
            if (e.Message is not null) text.Append("  Description:\n").Append(e.Message.Replace("\r\n", "\n")).Append('\n');
            kept.Add(SidRegex().Replace(text.ToString(), "<sid>"));
            if (kept.Count >= keep) break;
        }
        return kept;
    }

    private static string EventsText()
    {
        var text = new StringBuilder("Windows events of the last 7 days: graphics driver and display (System log: nvlddmkm, amdkmdag, Display 4101 = the driver reset the GPU), crashes and hangs of DCS.exe and LiveKernelEvent 141 / 117 reports (Application log). Newest first.\n");
        foreach (var (log, query) in EventQueries)
        {
            var events = FilterEvents(log, EventQuery(log, query));
            text.Append(CultureInfo.InvariantCulture, $"\n==== {log}: {events.Count} event(s) ====\n");
            foreach (var e in events) text.Append(e).Append('\n');
        }
        return text.ToString();
    }

    // ---- Crash files ----------------------------------------------------------------------------------------------

    /// <summary>The crash files DCS keeps in its Logs folder that are not text (minidumps, the zipped logs of crashed
    /// sessions): name, size and time only.</summary>
    internal static string CrashFileList(string? logs)
    {
        var text = new StringBuilder("DCS crash files in Saved Games\\DCS\\Logs (listed only, not included):\n");
        try
        {
            var files = logs is not null && Directory.Exists(logs)
                ? new DirectoryInfo(logs).EnumerateFiles().Where(f => f.Extension.Equals(".dmp", StringComparison.OrdinalIgnoreCase) || f.Name.StartsWith("dcs.log-", StringComparison.OrdinalIgnoreCase) && f.Extension.Equals(".zip", StringComparison.OrdinalIgnoreCase))
                    .OrderByDescending(f => f.LastWriteTimeUtc).Take(50).ToList()
                : [];
            if (files.Count == 0) text.Append("  none\n");
            foreach (var f in files) text.Append(CultureInfo.InvariantCulture, $"  {f.Name}  {f.Length:N0} bytes  {f.LastWriteTime:yyyy-MM-dd HH:mm:ss}\n");
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException) { text.Append("  unreadable: ").Append(e.Message).Append('\n'); }
        return text.ToString();
    }

    /// <summary>The newest Windows Error Reporting reports of DCS.exe (crashes and hangs), for all users and this user:
    /// each report folder's Report.wer.</summary>
    internal static IReadOnlyList<(string Name, string Path)> DcsWerReports(IEnumerable<string?> werRoots, int newest = 4)
    {
        var reports = new List<(string Name, string Path, DateTime Time)>();
        foreach (var root in werRoots.OfType<string>())
            foreach (var kind in new[] { "ReportArchive", "ReportQueue" })
            {
                var folder = Path.Combine(root, kind);
                try
                {
                    if (!Directory.Exists(folder)) continue;
                    foreach (var report in new DirectoryInfo(folder).EnumerateDirectories("App*_DCS.exe_*"))
                        if (File.Exists(Path.Combine(report.FullName, "Report.wer"))) reports.Add((kind + "/" + report.Name, Path.Combine(report.FullName, "Report.wer"), report.LastWriteTimeUtc));
                }
                catch (Exception e) when (e is IOException or UnauthorizedAccessException) { }
            }
        return reports.OrderByDescending(r => r.Time).Take(newest).Select(r => (r.Name, r.Path)).ToList();
    }

    // ---- Package size ---------------------------------------------------------------------------------------------

    /// <summary>GitHub's limit for a file attached to an issue or comment.</summary>
    public const long GitHubAttachmentLimit = 25L * 1000 * 1000;

    /// <summary>The status line after the package was saved: its size, and a plain note when GitHub would not take it.</summary>
    public static string PackageStatus(string fileName, int files, long bytes) =>
        string.Create(CultureInfo.InvariantCulture, $"Diagnostic package saved: {fileName} ({files} files, {bytes / 1048576.0:0.0} MB). ")
        + (bytes > GitHubAttachmentLimit
            ? "It is larger than the 25 MB GitHub accepts as an attachment: share it through a file host (OneDrive, Google Drive, Dropbox) and post the link."
            : "Attach it to your report.");
}
