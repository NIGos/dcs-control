using System.Diagnostics;
using System.Globalization;
using System.IO.Compression;
using System.Text;
using System.Text.RegularExpressions;
using Microsoft.Win32;

namespace DcsVr.Core;

/// <summary>Why DLSS 5 did or did not reach the Quad Views focus area in the last DCS session, from Cheeky's log.</summary>
/// <param name="State">applied, not-applied, no-dlss (DCS sent no DLSS frame), no-session (no Cheeky log for a session).</param>
/// <param name="Reason">The dominant rejection, as Cheeky names it ("no-proof/output-not-focus-size"), when nothing was accepted.</param>
/// <param name="DlssSize">The size DCS ran DLSS at in the rejections ("816x804").</param>
/// <param name="FocusSize">The focus views' size Quad Views published ("1520x1480").</param>
public sealed record DlssFocusReport(string State, string Summary, string? Explanation, string? Reason, int Accepted, int Rejected,
    string? DlssSize, string? FocusSize, string? Version, IReadOnlyList<string> Evidence);

/// <summary>An entry of the diagnostic package: where it came from and what it holds.</summary>
public sealed record DiagnosticEntry(string Name, string Source, long Bytes, bool Truncated);

/// <summary>Where the diagnostic package reads from. Null members are skipped.</summary>
public sealed record DiagnosticSources(string? StateRoot, string? ManagedProfile, string? OptionsPath, string? DcsExecutable, RuntimeKind Runtime,
    string? LocalAppData = null, string? RoamingAppData = null, string? SteamVrSettings = null, string? ProgramData = null, bool SteamVrHeadset = false, VrProfile? Applied = null)
{
    /// <summary>SteamVR's files, Pimax's files: those of the headset chosen on the page and of the one DCS last started with
    /// (<see cref="Applied"/>), which may be another by the time the package is made.</summary>
    public bool TakesSteamVr => Runtime == RuntimeKind.SboysSteamVr || Applied?.Runtime == RuntimeKind.SboysSteamVr;
    public bool TakesPimax => Runtime != RuntimeKind.VirtualDesktop && !SteamVrHeadset || Applied?.OnPimaxHeadset == true;
}

/// <summary>The Diagnostics page: DLSS 5 focus diagnosis and the diagnostic package (a ZIP of the logs and settings
/// needed to understand a problem, with the Windows user and PC names removed).</summary>
public static partial class Diagnostics
{
    // ---- DLSS 5 on the focus area -------------------------------------------------------------------------------

    [GeneratedRegex(@"DCS quad focus: reject handle=0x[0-9A-F]+ count=\d+ reason=(?<reason>[\w-]+)(?:.*?size_route=(?<route>[\w-]+))?(?:.*?ngx=\(\d+,\d+ (?<ngx>\d+x\d+)\))?")] private static partial Regex RejectRegex();
    [GeneratedRegex(@"focusL=\(-?\d+,-?\d+ (?<size>\d+x\d+)")] private static partial Regex FocusSizeRegex();
    /// <summary>Cheeky gave up on DLSS-NR for the session: "DLSS-NR stopped for this session after 30 consecutive failed
    /// evaluations view=… result=0xBAD00005 …; the game's DLSS image is used without DLSS 5".</summary>
    [GeneratedRegex(@"DLSS-NR stopped for this session after (?<count>\d+) consecutive failed evaluations(?:.*?result=(?<result>0x[0-9A-Fa-f]+))?(?:.*?deviceRemovedReason=(?<removed>0x[0-9A-Fa-f]+))?")] private static partial Regex NeuralStoppedRegex();
    /// <summary>NVIDIA's result when the loaded nvngx_dlssnr.dll created the feature but cannot evaluate it: in GitHub #56
    /// the file was nvngx_dlss.dll (Super Resolution) renamed.</summary>
    internal const string WrongRuntimeResult = "0xBAD00005";
    internal const string WrongRuntimeHint = "The selected file is not the DLSS 5 runtime. Under DLSS 5, select NVIDIA's nvngx_dlssnr.dll, a file of 170–270 MB.";

    /// <summary>Reads the last session of CheekyFoveatedDLSS-Standalone.log in <paramref name="dcsBin"/>\CheekyFoveatedDLSS.</summary>
    public static DlssFocusReport DiagnoseDlssFocus(string? dcsBin)
    {
        var log = dcsBin is null ? null : Path.Combine(dcsBin, "CheekyFoveatedDLSS", "CheekyFoveatedDLSS-Standalone.log");
        if (log is null || !File.Exists(log))
            return new("no-session", "No DLSS 5 session found yet. It appears after DCS starts with DLSS 5 on.", null, null, 0, 0, null, null, null, []);
        List<string> lines;
        try { lines = Tail(log, 16L * 1024 * 1024).Split('\n').Select(l => l.TrimEnd('\r')).ToList(); }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException) { return new("no-session", "DLSS 5's log could not be read: " + e.Message, null, null, 0, 0, null, null, null, []); }
        return DiagnoseDlssFocus(lines, NativeBinary.DeployedNeuralVersion(dcsBin));
    }

    /// <summary>The diagnosis from the log lines; only the lines after the last session start count.
    /// <paramref name="runtimeVersion"/> is the deployed runtime file's version when known: Cheeky's log names only the
    /// contract ("DLSS-NR 310.8"), which is not the file's version, so without it no version is reported.</summary>
    public static DlssFocusReport DiagnoseDlssFocus(IReadOnlyList<string> all, string? runtimeVersion = null)
    {
        var start = -1;
        for (var i = all.Count - 1; i >= 0; i--)
            if (all[i].Contains(" initializing; runtime remains resident", StringComparison.Ordinal)) { start = i; break; }
        var lines = all.Skip(start + 1).ToList();
        int accepted = 0, rejected = 0;
        var reasons = new Dictionary<string, int>();
        var dlssSizes = new Dictionary<string, int>();
        string? focusSize = null, version = runtimeVersion, stoppedLine = null, failedLine = null;
        Match? stopped = null;
        var evidence = new List<string>();
        foreach (var line in lines)
        {
            if (stopped is null && NeuralStoppedRegex().Match(line) is { Success: true } stop) { stopped = stop; stoppedLine = line.Trim(); }
            if (failedLine is null && line.Contains("DLSS-NR", StringComparison.Ordinal) && LastFlight.IsNeuralFatal(line)) failedLine = line.Trim();
            if (line.Contains("DCS quad focus: mapped focus accepted", StringComparison.Ordinal)) { accepted++; if (evidence.Count < 12) evidence.Add(line.Trim()); continue; }
            if (FocusSizeRegex().Match(line) is { Success: true } f) focusSize = f.Groups["size"].Value;
            if (RejectRegex().Match(line) is not { Success: true } r) continue;
            rejected++;
            var key = r.Groups["reason"].Value + (r.Groups["route"].Success && r.Groups["reason"].Value == "no-proof" ? "/" + r.Groups["route"].Value : "");
            reasons[key] = reasons.GetValueOrDefault(key) + 1;
            if (r.Groups["ngx"].Success) dlssSizes[r.Groups["ngx"].Value] = dlssSizes.GetValueOrDefault(r.Groups["ngx"].Value) + 1;
            if (evidence.Count < 12) evidence.Add(line.Trim());
        }
        var dlssSize = dlssSizes.OrderByDescending(p => p.Value).Select(p => p.Key).FirstOrDefault();
        // The focus views may have been found, but NVIDIA's runtime refused every frame and Cheeky stopped DLSS 5: never "Applied".
        if (stopped is not null)
        {
            var result = stopped.Groups["result"].Success ? stopped.Groups["result"].Value.ToUpperInvariant().Replace("0X", "0x") : null;
            // Cheeky's latch closes after 30 failures in a row (also after good frames) or at once on a lost device.
            var removed = stopped.Groups["removed"].Success ? stopped.Groups["removed"].Value.ToUpperInvariant().Replace("0X", "0x") : null;
            static bool Lost(string? code) => code is "0x887A0005" or "0x887A0006" or "0x887A0007" or "0x887A0020";
            var deviceLost = Lost(result) || Lost(removed);
            var lostCode = Lost(removed) ? removed : result;
            var explanation = result == WrongRuntimeResult
                ? $"NVIDIA's runtime answered {result} to every frame. " + WrongRuntimeHint
                : deviceLost
                    ? $"The graphics driver stopped responding ({lostCode}), so DLSS 5 stopped for the session and DCS's own DLSS image was shown. Send the diagnostic package."
                    : $"NVIDIA's runtime answered {result ?? "an error"} to {stopped.Groups["count"].Value} frames in a row, so DLSS 5 stopped and DCS's own DLSS image was shown. Send the diagnostic package.";
            var headline = result == WrongRuntimeResult
                ? "DLSS 5 failed: NVIDIA's runtime rejected every frame."
                : deviceLost ? "DLSS 5 stopped: the graphics driver stopped responding." : "DLSS 5 stopped: NVIDIA's runtime kept failing.";
            return new("failed", headline, explanation, "dlss-nr-stopped", accepted, rejected, dlssSize, focusSize, version,
                [stoppedLine!, .. evidence.Take(11)]);
        }
        // DLSS 5 never started; Cheeky's latch above closes only after failed frames.
        if (failedLine is not null)
            return new("failed", "DLSS 5 failed to start.", "NVIDIA's runtime could not be started, so DCS's own DLSS image was shown. Send the diagnostic package.",
                "dlss-nr-failed", accepted, rejected, dlssSize, focusSize, version, [failedLine, .. evidence.Take(11)]);
        if (accepted > 0)
            // Rejections of the peripheral views are normal: DLSS 5 works on the focus views only.
            return new("applied", $"Applied: DCS's DLSS on the focus views was identified{(version is null ? "" : $" (DLSS 5 runtime {version})")}.", rejected > 0 ? "The rejections in the log are DCS's DLSS on the peripheral views, which DLSS 5 leaves alone. That is expected." : null,
                null, accepted, rejected, dlssSize, focusSize, version, evidence);
        if (rejected == 0)
            return new("no-dlss", "Not applied: DCS sent no DLSS frame in the last session.", "DLSS 5 needs DCS's own DLSS. In DCS set Upscaling to DLSS, then load a mission in VR. Nothing shows in the main menu.",
                null, 0, 0, null, focusSize, version, evidence);
        var reason = reasons.OrderByDescending(p => p.Value).First().Key;
        return new("not-applied", $"Not applied: the focus views were not identified ({reason}, {rejected} times).", Explain(reason, dlssSize, focusSize), reason, 0, rejected, dlssSize, focusSize, version, evidence);
    }

    /// <summary>What a Cheeky focus rejection means for the pilot.</summary>
    public static string Explain(string reason, string? dlssSize, string? focusSize) => reason switch
    {
        "snapshot-unavailable" => "DLSS 5 could not find the focus area. Choose Bundled under Quad Views and turn off any other Quad Views layer, such as a separately installed Quad-Views-Foveated.",
        "snapshot-not-ready" => "Quad Views did not report the focus area in time. This is normal for a moment after loading. If it lasts, check that the headset is awake and shows DCS.",
        "ambiguous-match" => "More than one image matched the focus area, so none was used. Please send a diagnostic package.",
        "no-proof/output-not-focus-size" => "DCS did not run DLSS on the focus area, so DLSS 5 had nothing to work on. Choose Bundled under Quad Views and remove any other Quad Views layer."
            + (dlssSize is null ? "" : $" DCS ran DLSS on {dlssSize.Replace('x', '×')} images.") + (focusSize is null ? "" : $" The focus area is {focusSize.Replace('x', '×')}."),
        "no-proof/handle-census" => "DCS used DLSS on more images than the four of Quad Views, such as a mirror or a second view, so the focus area could not be told apart. Turn off DLSS anywhere else DCS uses it, or send a diagnostic package.",
        "no-proof/handle-census-eyes" => "DLSS 5 saw two images of one eye and none of the other, so it waited. This is normal for a moment when a mission loads. If it lasts, please send a diagnostic package.",
        "no-proof/layout-unavailable" or "no-proof/layout-stale" or "no-proof/layout-session-mismatch" => "Quad Views did not tell DLSS 5 where the focus area is. Choose Bundled under Quad Views and turn off any other Quad Views layer.",
        "no-proof/layout-invalid" => "Another OpenXR layer changed the focus images, so DLSS 5 could not use them. Keep Bundled Quad Views as the only Quad Views layer and turn off layers that change the image.",
        "no-proof/eye-identity-required" => "DCS's images could not be matched to the left and right eye. Please send a diagnostic package.",
        // From 0.7.7 on only an empty image gives these two; before, also eyes of different sizes (GitHub #78).
        "no-proof/focus-pair-size-mismatch" or "no-proof/peripheral-pair-size-mismatch" => "Your headset's two eyes have images of different sizes, which DLSS 5 could not handle before 0.7.7. Start DCS once with Launch DCS and fly again. If it stays, please send a diagnostic package.",
        "no-proof/peripheral-equals-focus-size" => "The focus area and the periphery could not be told apart: they have the same size. Lower the periphery resolution or raise the focus resolution.",
        "no-proof/snapshot-layout-mismatch" => "DLSS 5 and Quad Views disagreed about the focus area. Please send a diagnostic package.",
        _ => "Please send a diagnostic package.",
    };

    // ---- Diagnostic package --------------------------------------------------------------------------------------

    private const long TextLimit = 8L * 1024 * 1024;
    /// <summary>A long log keeps its start too (the engine optimizations log their setup there, then grow every 10 s).</summary>
    private const long HeadLimit = 512L * 1024;
    private static readonly string[] TextExtensions = [".log", ".txt", ".json", ".ini", ".lua", ".cfg", ".csv", ".vrsettings", ".xml"];
    /// <summary>All text in the package; the files after it are listed only.</summary>
    internal const long PackageLimit = 150L * 1024 * 1024;
    /// <summary>Each kind's share of the package (the key logs have only <see cref="PackageLimit"/>): a kind whose share is
    /// full has its remaining files listed only.</summary>
    internal static readonly IReadOnlyDictionary<string, long> DefaultKindBudgets = new Dictionary<string, long>(StringComparer.Ordinal)
    {
        ["crash"] = 16L * 1024 * 1024, ["dcs"] = 40L * 1024 * 1024, ["dcs-control"] = 16L * 1024 * 1024, ["profile"] = 40L * 1024 * 1024,
        ["components"] = 20L * 1024 * 1024, ["headset"] = 30L * 1024 * 1024, ["other"] = 20L * 1024 * 1024,
    };
    /// <summary><see cref="DefaultKindBudgets"/>; tests lower it.</summary>
    internal static IReadOnlyDictionary<string, long> KindBudgets { get; set; } = DefaultKindBudgets;

    [GeneratedRegex(@"^ofxr-bridge-flight-\d{8}-\d{6}-pid\d+(?:\.prev)?\.log$", RegexOptions.IgnoreCase)] private static partial Regex OfxrFlightLogRegex();
    internal static bool IsOfxrFlightLog(string name) => OfxrFlightLogRegex().IsMatch(name);
    /// <summary>The newest <paramref name="keep"/> OFXR flight logs of the applied profile, with their .prev segments.</summary>
    /// <summary>The profile folder the last flight wrote its frame generation or pupil shift log in, when that is not
    /// <paramref name="applied"/>: another set of features applied after the flight has a folder of its own. Null when the
    /// applied one has the flight's logs, or no folder has a log of the session in dcs.log.</summary>
    public static string? FlownProfile(string? applied, string? dcsLog)
    {
        try
        {
            if (applied is null || dcsLog is null || !File.Exists(dcsLog) || Path.GetDirectoryName(Path.TrimEndingDirectorySeparator(applied)) is not { } profiles
                || !Path.GetFileName(profiles).Equals("profiles", StringComparison.OrdinalIgnoreCase) || !Directory.Exists(profiles)) return null;
            // Both logs are written until DCS closes, as dcs.log is.
            var since = File.GetLastWriteTimeUtc(dcsLog).AddMinutes(-10);
            DateTime Written(string folder) => OfxrFlightLogs(folder).Select(f => f.LastWriteTimeUtc)
                .Append(File.GetLastWriteTimeUtc(PupilShiftStatus.LogFile(Path.Combine(folder, PupilShiftStatus.FolderName)))).Max();
            if (Written(applied) >= since) return null;
            return Directory.EnumerateDirectories(profiles).Select(d => (Folder: d, At: Written(d))).Where(x => x.At >= since).OrderByDescending(x => x.At).FirstOrDefault().Folder;
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException) { return null; }
    }
    internal static HashSet<string> NewestOfxrLogs(string? profile, int keep)
    {
        var kept = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        foreach (var log in OfxrFlightLogs(profile).Where(f => !f.Name.EndsWith(".prev.log", StringComparison.OrdinalIgnoreCase)).Take(keep))
        {
            kept.Add(log.FullName);
            kept.Add(LastFlight.OfxrPreviousSegment(log.FullName));
        }
        return kept;
    }
    internal static IEnumerable<string> OlderOfxrLogs(string profile, HashSet<string> kept) => OfxrFlightLogs(profile).Select(f => f.FullName).Where(f => !kept.Contains(f)).ToList();
    private static List<FileInfo> OfxrFlightLogs(string? profile)
    {
        try
        {
            return profile is not null && Directory.Exists(profile)
                ? new DirectoryInfo(profile).EnumerateFiles("ofxr-bridge-flight-*.log", SearchOption.AllDirectories).Where(f => IsOfxrFlightLog(f.Name)).OrderByDescending(f => f.LastWriteTimeUtc).ToList()
                : [];
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException) { return []; }
    }

    /// <summary>Writes the package to <paramref name="zipPath"/>: <paramref name="report"/> (the app's own report as
    /// JSON) plus logs and settings from the sources. Text only, each file cut to its last 8 MB, user and PC names removed.</summary>
    public static IReadOnlyList<DiagnosticEntry> CreatePackage(DiagnosticSources sources, string report, string zipPath, HeadsetRuntimeInfo? headset = null, string? ranTable = null, string? ofxrSession = null)
    {
        var entries = new List<DiagnosticEntry>();
        // Serial numbers are learnt from every file first, then removed everywhere: a serial is labelled in one log
        // (Pimax's, written last) and bare in others.
        var serials = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        var pilot = Redactor(Environment.UserName, Environment.GetFolderPath(Environment.SpecialFolder.UserProfile), Environment.MachineName, serials);
        // The pilot's own HRTF sets are named by the pilot (often after a person): every name becomes "personal set N".
        var savedGamesForNames = sources.OptionsPath is { } namesOptions ? Path.GetDirectoryName(Path.GetDirectoryName(Path.GetFullPath(namesOptions))) : null;
        // Names the redaction patterns find in one file (an older log's "Hrtf=x", a removed set's path) go from every file.
        var learnedNames = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        // The patterns that name a set always run: a profile, a message or originals.log can still name a set the pilot
        // has deleted. Only the free-word pass needs a set of the pilot's own (in the library or deployed next to the
        // module); without one it stays off, and nothing is learnt for it.
        var personalSets = sources.StateRoot is { } namesState && HasPersonalSets(namesState, savedGamesForNames);
        var hrtfNames = HrtfNameRedactor(sources.StateRoot, savedGamesForNames, learnedNames, freeWords: personalSets);
        Func<string, string> redactor = text => hrtfNames(pilot(text));
        var temp = zipPath + ".tmp";
        var learning = true;
        var scanned = new HashSet<string>(StringComparer.Ordinal);
        ZipArchive? zip = null;
        try
        {
            void Text(string name, string source, string content, bool truncated = false)
            {
                if (learning) { LearnSerials(content, serials); if (personalSets) LearnHrtfNames(content, learnedNames); return; }
                var bytes = Encoding.UTF8.GetBytes(redactor(content));
                // A file's own name can carry the user name or a serial (a log named after its device, a sub-folder).
                name = EntryName(name, redactor);
                var entry = zip!.CreateEntry(name, CompressionLevel.Optimal);
                using (var output = entry.Open()) output.Write(bytes);
                entries.Add(new(name, redactor(source), bytes.Length, truncated));
            }
            // Each kind of file has its own share of the package, so one kind (OFXR's large flight logs) can never push
            // another (dcs.log) out: once a kind's share is full its remaining (older) files are listed only. The key
            // logs go in first and have only the overall limit.
            var used = new Dictionary<string, long>(StringComparer.Ordinal);
            void File_(string name, string? path, long head = HeadLimit, long tail = TextLimit, string kind = "other")
            {
                if (path is null || !File.Exists(path)) return;
                if (learning ? !scanned.Add(name) : EntryName(name, redactor) is var written && entries.Any(e => e.Name == written)) return;
                // The package stays small enough to attach: once 150 MB of text is in, the remaining (older) files are listed only.
                if (!learning && entries.Sum(e => e.Bytes) > PackageLimit) { entries.Add(new(EntryName(name, redactor) + " (left out: package size limit)", redactor(path), 0, true)); return; }
                if (!learning && KindBudgets.TryGetValue(kind, out var budget) && used.GetValueOrDefault(kind) > budget) { entries.Add(new(EntryName(name, redactor) + $" (left out: {kind} share of the package is full)", redactor(path), 0, true)); return; }
                try
                {
                    var length = new FileInfo(path).Length;
                    var before = entries.Count;
                    Text(name, path, HeadAndTail(path, head, tail), length > head + tail);
                    if (entries.Count > before) used[kind] = used.GetValueOrDefault(kind) + entries[^1].Bytes;
                }
                catch (Exception e) when (e is IOException or UnauthorizedAccessException) { Text(name + ".unreadable.txt", path, e.Message); }
            }
            void Folder(string prefix, string? folder, string pattern = "*", int newest = 20, SearchOption option = SearchOption.TopDirectoryOnly, string? except = null, string kind = "other", Func<FileInfo, bool>? include = null)
            {
                if (folder is null || !Directory.Exists(folder)) return;
                IEnumerable<FileInfo> files;
                try { files = new DirectoryInfo(folder).EnumerateFiles(pattern, option).Where(f => TextExtensions.Contains(f.Extension, StringComparer.OrdinalIgnoreCase) && !string.Equals(f.Name, except, StringComparison.OrdinalIgnoreCase) && (include?.Invoke(f) ?? true)).OrderByDescending(f => f.LastWriteTimeUtc).Take(newest).ToList(); }
                catch (Exception e) when (e is IOException or UnauthorizedAccessException) { return; }
                foreach (var file in files) File_(prefix + "/" + Path.GetRelativePath(folder, file.FullName).Replace('\\', '/'), file.FullName, kind: kind);
            }

            // Two passes over the same sources: the first only learns serial numbers, the second writes the package.
            Collect();
            learning = false;
            using (var stream = new FileStream(temp, FileMode.Create, FileAccess.Write))
            using (zip = new ZipArchive(stream, ZipArchiveMode.Create))
                Collect();
            File.Move(temp, zipPath, true);

            void Collect()
            {
            Text("report.json", "DCS Control", report);
            var local = sources.LocalAppData ?? Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData);
            var roaming = sources.RoamingAppData ?? Environment.GetFolderPath(Environment.SpecialFolder.ApplicationData);
            var savedGamesRoot = sources.OptionsPath is { } o ? Path.GetDirectoryName(Path.GetDirectoryName(Path.GetFullPath(o))) : null;
            var quadViewsLog = Path.Combine(local, "Quad-Views-Foveated", "Quad-Views-Foveated.log");
            var pupilLog = sources.ManagedProfile is null ? null : PupilShiftStatus.LogFile(Path.Combine(sources.ManagedProfile, PupilShiftStatus.FolderName));
            Text("summary.txt", "DCS Control", Summary(headset, ToggleLines(
            [
                ("DcsQvCull.prev.log", savedGamesRoot is null ? null : Path.Combine(savedGamesRoot, "Scripts", "DcsQvCull", "DcsQvCull.prev.log")),
                ("DcsQvCull.log", savedGamesRoot is null ? null : Path.Combine(savedGamesRoot, "Scripts", "DcsQvCull", "DcsQvCull.log")),
                (pupilLog is null ? PupilShiftStatus.LogName : Path.GetFileName(pupilLog), pupilLog),
                ("Quad-Views-Foveated.log", quadViewsLog),
            ]), ranTable, ofxrSession));

            // The key logs first, so nothing else can push them out: DCS's, the engine module's, the app's, Pupil shift's,
            // the Quad Views layer's (whether it ran or stepped aside, "layer will be bypassed", GitHub #20) and the CPU
            // optimizations'.
            var cpuOpt = Path.Combine("Scripts", "DcsQvCull", ConfigurationWriters.CpuOptDirectory);
            if (savedGamesRoot is not null)
            {
                File_("dcs/Logs/dcs.log", Path.Combine(savedGamesRoot, "Logs", "dcs.log"), kind: "key");
                File_("dcs/Scripts/DcsQvCull/DcsQvCull.log", Path.Combine(savedGamesRoot, "Scripts", "DcsQvCull", "DcsQvCull.log"), kind: "key");
            }
            if (sources.StateRoot is { } keyState) File_("dcs-control/app.log", Path.Combine(keyState, "app.log"), kind: "key");
            File_("dcs-control/applied-profile/" + PupilShiftStatus.FolderName + "/" + (pupilLog is null ? PupilShiftStatus.LogName : Path.GetFileName(pupilLog)), pupilLog, kind: "key");
            File_("quad-views/Quad-Views-Foveated.log", quadViewsLog, kind: "key");
            if (savedGamesRoot is not null) File_("dcs/" + Path.Combine(cpuOpt, ConfigurationWriters.CpuOptLog).Replace('\\', '/'), Path.Combine(savedGamesRoot, cpuOpt, ConfigurationWriters.CpuOptLog), kind: "key");

            // Crashes: DCS's own crash reports (text, the newest 3), its minidumps and zipped crash logs by name only,
            // Windows Error Reporting's reports of DCS.exe, and the Windows events of a graphics driver reset.
            if (savedGamesRoot is not null)
            {
                var logs = Path.Combine(savedGamesRoot, "Logs");
                try
                {
                    if (Directory.Exists(logs))
                        foreach (var crash in new DirectoryInfo(logs).EnumerateFiles("*.crash").OrderByDescending(f => f.LastWriteTimeUtc).Take(3).ToList())
                            File_("dcs/Logs/" + crash.Name, crash.FullName, kind: "crash");
                }
                catch (Exception e) when (e is IOException or UnauthorizedAccessException) { }
                Text("dcs/Logs/crash-files.txt", logs, learning ? "" : CrashFileList(logs));
            }
            var werRoots = new[] { sources.ProgramData ?? (sources.LocalAppData is null ? Environment.GetFolderPath(Environment.SpecialFolder.CommonApplicationData) : null), local }
                .OfType<string>().Select(r => Path.Combine(r, "Microsoft", "Windows", "WER")).Distinct(StringComparer.OrdinalIgnoreCase);
            foreach (var (werName, werPath) in DcsWerReports(werRoots)) File_("windows/wer/" + werName + "/Report.wer", werPath, kind: "crash");
            // Cheeky's crash log in DCS's %TEMP% (faults it contained, open item 7) and the copy it rolls over at 1 MiB:
            // a fault storm repeats one line thousands of times, so only its start and last 1 MB.
            var tempDir = sources.LocalAppData is { } fixedLocal ? Path.Combine(fixedLocal, "Temp") : Path.GetTempPath();
            foreach (var name in new[] { "CheekyFoveatedDLSS_crash.log", "CheekyFoveatedDLSS_crash.prev.log" })
                File_("temp/" + name, Path.Combine(tempDir, name), 64 * 1024, 1024 * 1024, kind: "crash");
            if (!learning)
            {
                Text("windows/events.txt", "Windows event logs", EventsText());
                Text("windows/tools.txt", "Windows", ToolsText());
                Text("openxr.txt", "Windows registry", OpenXrRegistry() + "\n" + LayersText(RegisteredLayers().Select(l => DescribeLayerManifest(l.Hive, l.Kind, l.Enabled, l.Manifest))) + "\n" + XrEnvironmentText(XrEnvironment()));
            }

            // DCS: its other logs, settings, the engine optimizations' reports, the hooks it loads.
            if (sources.OptionsPath is { } options && savedGamesRoot is { } savedGames)
            {
                File_("dcs/Logs/dcs.log.old", Path.Combine(savedGames, "Logs", "dcs.log.old"), kind: "dcs");
                File_("dcs/Config/options.lua", options, kind: "dcs");
                File_("dcs/Config/autoexec.cfg", Path.Combine(savedGames, "Config", "autoexec.cfg"), kind: "dcs");
                // The module's log of the session before the last DCS start (kept by it at each start), as for dcs.log.old.
                foreach (var name in new[] { "DcsQvCull.prev.log", "DcsQvCullPrefetch.log", "DcsQvCullPrefetch.prev.log" })
                    File_("dcs/Scripts/DcsQvCull/" + name, Path.Combine(savedGames, "Scripts", "DcsQvCull", name), kind: "dcs");
                File_("dcs/" + Path.Combine(cpuOpt, ConfigurationWriters.CpuOptIni).Replace('\\', '/'), Path.Combine(savedGames, cpuOpt, ConfigurationWriters.CpuOptIni), kind: "dcs");
                // A second DCS started while the first held the log writes DcsQvCull.<pid>.log.
                Folder("dcs/Scripts/DcsQvCull", Path.Combine(savedGames, "Scripts", "DcsQvCull"), "DcsQvCull.*.log", 4, kind: "dcs");
                Folder("dcs/Scripts/DcsQvCull", Path.Combine(savedGames, "Scripts", "DcsQvCull"), "*", 10, kind: "dcs");
                var hooks = Path.Combine(savedGames, "Scripts", "Hooks");
                try { if (Directory.Exists(hooks)) Text("dcs/Scripts/Hooks.txt", hooks, string.Join("\n", Directory.EnumerateFiles(hooks).Select(Path.GetFileName))); }
                catch (Exception e) when (e is IOException or UnauthorizedAccessException) { }
            }

            // DCS Control: its own state, the setup's and the uninstaller's last logs, then the applied profile's deployed
            // settings and component logs (only the newest 2 OFXR flight logs: about 8 MB each).
            if (sources.StateRoot is { } state)
            {
                foreach (var name in new[] { "draft.json", "app.log.old" }) File_("dcs-control/" + name, Path.Combine(state, name), kind: "dcs-control");
                // Never the record of programs Free VRAM closed: it holds their full command lines.
                Folder("dcs-control/boost", Path.Combine(state, "boost"), except: "closed.json", kind: "dcs-control");
                Folder("dcs-control/bindings", Path.Combine(state, "bindings"), kind: "dcs-control");
                // What the app changed and how restoring went; never the backed-up files themselves.
                File_("dcs-control/originals/baseline.json", Path.Combine(state, "originals", "baseline.json"), kind: "dcs-control");
                File_("dcs-control/originals/originals.log", Path.Combine(state, "originals", "originals.log"), kind: "dcs-control");
            }
            foreach (var name in new[] { "DcsControl-Setup.log", "DcsControl-Uninstall.log" }) File_("temp/" + name, Path.Combine(tempDir, name), kind: "dcs-control");
            var ofxrKept = NewestOfxrLogs(sources.ManagedProfile, 2);
            Folder("dcs-control/applied-profile", sources.ManagedProfile, "*", 60, SearchOption.AllDirectories, kind: "profile",
                include: f => !IsOfxrFlightLog(f.Name) || ofxrKept.Contains(f.FullName));
            if (!learning && sources.ManagedProfile is { } managedProfile)
                foreach (var left in OlderOfxrLogs(managedProfile, ofxrKept))
                    entries.Add(new(EntryName("dcs-control/applied-profile/" + Path.GetRelativePath(managedProfile, left).Replace('\\', '/'), redactor) + " (left out: only the newest 2 OFXR flight logs go in)", redactor(left), 0, true));

            // Another set of features applied after the flight: its logs are in the folder of the profile it was flown with.
            if (FlownProfile(sources.ManagedProfile, savedGamesRoot is null ? null : Path.Combine(savedGamesRoot, "Logs", "dcs.log")) is { } flown)
            {
                var flownKept = NewestOfxrLogs(flown, 1);
                Folder("dcs-control/flight-profile", flown, "*", 10, SearchOption.AllDirectories, kind: "profile",
                    include: f => flownKept.Contains(f.FullName) || f.Name.Equals("profile.json", StringComparison.OrdinalIgnoreCase) || f.Name.StartsWith("PupilShift", StringComparison.OrdinalIgnoreCase));
            }

            // The applied profile with every setting: profile.json leaves out what is at its default, and which value that
            // was depends on the version (the helmet symbols in GitHub #79).
            if (sources.ManagedProfile is { } applied && Path.Combine(applied, "profile.json") is var saved && File.Exists(saved))
                try { Text("dcs-control/applied-settings.json", saved, JsonData.ProfileNode(JsonData.Deserialize<VrProfile>(File.ReadAllText(saved))).ToJsonString(JsonData.Options)); }
                catch (Exception e) when (e is IOException or UnauthorizedAccessException or System.Text.Json.JsonException or InvalidDataException or NotSupportedException) { }
            // 3D headphone audio: the HRTF sets in the library (names and facts; never a SOFA file or where it was) and the
            // module's audio lines of the last DCS start. The deployed .dcshrtf files are binary and stay out. Not written when
            // 3D audio never ran (the module logs no audio line while it is off) and the pilot has no set of their own.
            if (sources.StateRoot is { } audioState && AudioSummary(audioState, savedGamesRoot, personalSets) is { } audio) Text("dcs-control/audio.txt", "DCS Control", learning ? "" : audio);
            if (sources.DcsExecutable is { } exe && Path.GetDirectoryName(exe) is { } bin)
            {
                Folder("dcs/bin/CheekyFoveatedDLSS", Path.Combine(bin, "CheekyFoveatedDLSS"), kind: "components");
                File_("dcs/bin/CheekyFoveatedDLSS-Loader.log", Path.Combine(bin, "CheekyFoveatedDLSS-Loader.log"), kind: "components");
                Text("dcs/bin/modules.txt", bin, learning ? "" : BinaryVersions(bin));
            }

            // Headset software.
            if (sources.TakesSteamVr)
            {
                File_("steamvr/steamvr.vrsettings", sources.SteamVrSettings, kind: "headset");
                if (sources.SteamVrSettings is { } settings && Path.GetDirectoryName(Path.GetDirectoryName(settings)) is { } steam)
                    foreach (var name in new[] { "vrserver.txt", "vrcompositor.txt", "vrclient_DCS.txt" }) File_("steamvr/logs/" + name, Path.Combine(steam, "logs", name), kind: "headset");
            }
            // Pimax's logs, except on the Quest 3 VD route: there they come from other sessions (a Pimax used another day)
            // and would mislead; nor with another headset on SteamVR. Virtual Desktop's own logs are not collected (their
            // location is not known here), nor Meta's (they name the pilot's account).
            if (sources.TakesPimax)
            {
                Folder("pimax/runtime", Path.Combine(local, "Pimax", "runtime"), "pvr_srv_log_*", 1, kind: "headset");
                File_("pimax/runtime/pvr_client_DCS_log.txt", Path.Combine(local, "Pimax", "runtime", "pvr_client_DCS_log.txt"), kind: "headset");
                File_("pimax/runtime/profile.json", Path.Combine(local, "Pimax", "runtime", "profile.json"), kind: "headset");
                Folder("pimax/PiService", Path.Combine(local, "Pimax", "PiService", "Log"), "PiService__*", 2, kind: "headset");
                File_("pimax/AppConfig/global.json", Path.Combine(roaming, "Pimax", "AppConfig", "global.json"), kind: "headset");
            }

            if (learning) return;
            Text("system.txt", "Windows", SystemSummary());
            Text("README.txt", "DCS Control", Readme(entries));
            }
        }
        catch
        {
            // No half-written package next to the one the pilot asked for.
            try { File.Delete(temp); } catch (Exception e) when (e is IOException or UnauthorizedAccessException) { }
            throw;
        }
        return entries;
    }

    /// <summary>A package entry's name with the same names removed as in its text; the markers' angle brackets, which no
    /// Windows file name can hold, become round ones ("logs/(user)-notes.txt").</summary>
    internal static string EntryName(string name, Func<string, string> redactor) => redactor(name).Replace('<', '(').Replace('>', ')');

    [GeneratedRegex(@"^(?<time>\d\d:\d\d:\d\d\.\d{3}) (?<what>(?:hotkey|toggle): (?!switch took).*?)\s*$")] private static partial Regex ToggleRegex();

    /// <summary>The in-flight switches in the logs, in order: the engine kill switch with the module's "the 10 s
    /// before / after" performance lines, the other engine keys, Pupil shift's keys and Quad Views' Far depth key.
    /// At most 200 lines, the newest kept.</summary>
    internal static IReadOnlyList<string> ToggleLines(IEnumerable<(string Name, string? Path)> logs)
    {
        var lines = new List<string>();
        foreach (var (name, path) in logs)
        {
            if (path is null || !File.Exists(path)) continue;
            string text;
            try { text = Tail(path, TextLimit); }
            catch (Exception e) when (e is IOException or UnauthorizedAccessException) { continue; }
            foreach (var raw in text.Split('\n'))
            {
                var line = raw.TrimEnd('\r');
                if (ToggleRegex().Match(line) is { Success: true } m) lines.Add($"[{name}] {m.Groups["time"].Value} {m.Groups["what"].Value}");
                else if (line.Contains("DCSVR Far depth: switched", StringComparison.Ordinal)) lines.Add($"[{name}] {line.Trim()}");
            }
        }
        return lines.Count > 200 ? lines[^200..] : lines;
    }

    /// <summary>summary.txt: the headset software and the in-flight switches, so a reader starts there.</summary>
    internal static string Summary(HeadsetRuntimeInfo? headset, IReadOnlyList<string> toggles, string? ranTable = null, string? ofxrSession = null) =>
        $"DCS Control {ProductInfo.VersionAndCommit} diagnostic summary\n"
        + (headset?.Line ?? "Headset/runtime: not read") + "\n\n"
        + (ranTable is null ? "" : "Configured vs ran (the applied profile against the logs of the last DCS start; !! = they disagree):\n" + ranTable + "\n")
        + (ofxrSession is null ? "" : ofxrSession + "\n")
        + "In-flight switches (DcsQvCull.prev.log is the DCS session before DcsQvCull.log):\n"
        + (toggles.Count == 0 ? "  none in these logs\n" : string.Concat(toggles.Select(t => "  " + t + "\n")));

    /// <summary>The package's audio.txt: the HRTF library (each set as "personal set N", never its name) and the "audio:"
    /// lines of the module's newest log. Null when there is neither a set of the pilot's own nor an audio line.</summary>
    internal static string? AudioSummary(string stateRoot, string? savedGamesRoot, bool personalSets = true)
    {
        var sets = new HrtfLibrary(stateRoot).List();
        var audioLines = 0;
        var text = new StringBuilder($"3D headphone audio\n\nHRTF sets in the library: {sets.Count} of the pilot's own (named \"personal set 1\" and so on here; the generic KU100 set is inside the engine module):\n");
        if (sets.Count == 0) text.Append("  none\n");
        for (var i = 0; i < sets.Count; i++)
        {
            var s = sets[i];
            text.Append(CultureInfo.InvariantCulture, $"  personal set {i + 1}: {s.Directions} directions, {s.SampleRate} Hz, {s.Taps} taps, head radius {s.HeadRadiusMm:0.0} mm, {s.Bytes} bytes{(s.Imported is { } at ? ", imported " + at.ToString("yyyy-MM-dd", CultureInfo.InvariantCulture) : "")}{(s.Warnings.Count > 0 ? "; " + string.Join(" ", s.Warnings) : "")}\n");
        }
        text.Append("\naudio: lines of the module's newest log (DcsQvCull.log):\n");
        if (savedGamesRoot is not null)
        {
            var log = EngineOptimizations.ModuleLog(Path.Combine(savedGamesRoot, "Scripts", EngineOptimizations.ModuleFolder));
            try
            {
                var lines = File.Exists(log) ? LastFlight.ReadLines(log, Binaural.AudioLogWindow, l => l.Contains("audio: ", StringComparison.Ordinal) || l.Contains("loader started", StringComparison.Ordinal)) : [];
                var start = lines.FindLastIndex(l => l.Contains("loader started", StringComparison.Ordinal));
                var audio = lines.Skip(start + 1).ToList();
                foreach (var line in audio.Take(40).Concat(audio.Count > 80 ? ["  …"] : []).Concat(audio.Skip(Math.Max(40, audio.Count - 40)))) text.Append("  ").Append(line.Trim()).Append('\n');
                if (audio.Count == 0) text.Append("  none\n");
                audioLines = audio.Count;
            }
            catch (Exception e) when (e is IOException or UnauthorizedAccessException) { text.Append("  unreadable: ").Append(e.Message).Append('\n'); }
        }
        if (sets.Count == 0 && audioLines == 0) return null;
        return HrtfNameRedactor(stateRoot, savedGamesRoot, freeWords: personalSets)(text.ToString());
    }

    /// <summary>The pilot has a set of their own: in the library, or deployed next to the module.</summary>
    internal static bool HasPersonalSets(string stateRoot, string? savedGamesRoot)
    {
        if (new HrtfLibrary(stateRoot).List().Count > 0) return true;
        if (savedGamesRoot is null) return false;
        try
        {
            var deployed = Path.Combine(savedGamesRoot, "Scripts", EngineOptimizations.ModuleFolder, "hrtf");
            return Directory.Exists(deployed) && Directory.EnumerateFiles(deployed, "*" + Binaural.HrtfExtension).Any();
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException) { return false; }
    }

    /// <summary>Replaces the names of the pilot's HRTF sets (the library's file names and the titles inside them, and the
    /// sets deployed next to the module) with "personal set N" (N: the set's place in the library, by name), and any other
    /// set name where a log, DcsQvCull.ini or a profile names one ("HRTF x: ...", "Hrtf=x", "binauralHrtf": "x", HRTF set
    /// "x", "HRTF imported: x (", hrtf\x.dcshrtf) with "personal set". "default" (the generic set) and "personal" (the
    /// module's own word for any of the pilot's sets) stay. The patterns that name a set run first; then the library's
    /// names, and the names the patterns found (<paramref name="learned"/>, filled from every file of a package first), are
    /// replaced as whole words elsewhere, except names under three characters and generic ones ("HRTF", "SOFA file",
    /// "Subject 3": every word a common term or a number), which would rewrite ordinary text.
    /// <paramref name="freeWords"/> false (the pilot has no set of their own): only the patterns run, so a deleted set's
    /// name still goes where a profile, a message or a path names it. Without <paramref name="stateRoot"/> there is no
    /// library: the patterns label every name "personal set".</summary>
    internal static Func<string, string> HrtfNameRedactor(string? stateRoot, string? savedGamesRoot, HashSet<string>? learned = null, bool freeWords = true)
    {
        var labels = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase);
        IReadOnlyList<HrtfSet> sets = stateRoot is null ? [] : new HrtfLibrary(stateRoot).List();
        for (var i = 0; i < sets.Count; i++)
            foreach (var name in new[] { sets[i].Name, sets[i].Title }) if (name.Trim().Length > 0) labels.TryAdd(name.Trim(), "personal set " + (i + 1));
        if (savedGamesRoot is not null)
        {
            try
            {
                var deployed = Path.Combine(savedGamesRoot, "Scripts", EngineOptimizations.ModuleFolder, "hrtf");
                if (Directory.Exists(deployed))
                    foreach (var file in Directory.EnumerateFiles(deployed, "*" + Binaural.HrtfExtension)) labels.TryAdd(Path.GetFileNameWithoutExtension(file), "personal set");
            }
            catch (Exception e) when (e is IOException or UnauthorizedAccessException) { }
        }
        foreach (var kept in labels.Keys.Where(KeptHrtfName).ToArray()) labels.Remove(kept);
        var found = learned ?? new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        string Label(string name)
        {
            var key = name.Trim();
            if (KeptHrtfName(key)) return name;
            found.Add(key);
            return labels.TryGetValue(key, out var l) ? l : "personal set";
        }
        var cacheCount = -1;
        (Regex Regex, string Label)[] cache = [];
        (Regex Regex, string Label)[] Words()
        {
            if (!freeWords) return [];
            if (cacheCount == found.Count) return cache;
            var all = new Dictionary<string, string>(labels, StringComparer.OrdinalIgnoreCase);
            foreach (var name in found) all.TryAdd(name, "personal set");
            cache = all.Where(p => p.Key.Length >= 3 && !KeptHrtfName(p.Key) && !GenericHrtfName(p.Key)).OrderByDescending(p => p.Key.Length)
                .Select(p => (new Regex(@"(?<![\w])" + Regex.Escape(p.Key) + @"(?![\w])", RegexOptions.IgnoreCase | RegexOptions.CultureInvariant), p.Value)).ToArray();
            cacheCount = found.Count;
            return cache;
        }
        return text =>
        {
            if (string.IsNullOrEmpty(text)) return text;
            // Where a set is named first (the free-text pass would otherwise rewrite part of a name these patterns need).
            text = HrtfLogNameRegex().Replace(text, m => m.Groups[1].Value + Label(m.Groups[2].Value));
            text = HrtfIniNameRegex().Replace(text, m => m.Groups[1].Value + Label(m.Groups[2].Value));
            text = HrtfJsonNameRegex().Replace(text, m => m.Groups[1].Value + Label(m.Groups[2].Value) + "\"");
            text = HrtfQuotedNameRegex().Replace(text, m => m.Groups[1].Value + Label(m.Groups[2].Value) + m.Groups[3].Value);
            text = HrtfImportedRegex().Replace(text, m => m.Groups[1].Value + Label(m.Groups[2].Value));
            text = HrtfPathRegex().Replace(text, m => m.Groups[1].Value + Label(m.Groups[2].Value) + m.Groups[3].Value);
            text = SofaPathRegex().Replace(text, "<SOFA file>");
            foreach (var (regex, label) in Words()) text = regex.Replace(text, label);
            return text;
        };
    }

    /// <summary>Collects the set names the redaction patterns find in <paramref name="text"/> (the package's first pass,
    /// like <see cref="LearnSerials"/>): a name seen where a pattern names it in one file goes from every file.</summary>
    internal static void LearnHrtfNames(string text, HashSet<string> names)
    {
        if (string.IsNullOrEmpty(text)) return;
        foreach (var regex in new[] { HrtfLogNameRegex(), HrtfIniNameRegex(), HrtfJsonNameRegex(), HrtfQuotedNameRegex(), HrtfImportedRegex(), HrtfPathRegex() })
            foreach (Match m in regex.Matches(text))
                if (m.Groups[2].Value.Trim() is { Length: > 0 } name && !KeptHrtfName(name)) names.Add(name);
    }

    /// <summary>The module's log calls each of the pilot's sets "personal", never by its name.</summary>
    internal const string ModulePersonalWord = "personal";
    private static bool KeptHrtfName(string name) =>
        name.Length == 0 || name.Equals(Binaural.DefaultHrtf, StringComparison.OrdinalIgnoreCase) || name.Equals(ModulePersonalWord, StringComparison.OrdinalIgnoreCase)
        || name.StartsWith("personal set", StringComparison.Ordinal);
    // Words a set's title often is (SOFA titles such as "HRTF", "SOFA file", "KEMAR subject 3"): a name made only of these
    // and numbers is replaced only where a pattern names it as a set, never as a free word.
    private static readonly HashSet<string> GenericHrtfWords = new(StringComparer.OrdinalIgnoreCase)
    {
        "hrtf", "hrtfs", "hrir", "hrirs", "sofa", "file", "files", "set", "sets", "audio", "binaural", "default", "generic", "personal",
        "kemar", "ku100", "neumann", "sadie", "ii", "dummy", "head", "measurement", "measurements", "measured", "subject", "database",
        "data", "dataset", "simplefreefieldhrir", "freefield", "free", "field", "test", "the", "of", "and", "a",
    };
    private static bool GenericHrtfName(string name) =>
        Regex.Split(name, @"[^\p{L}\p{N}]+").Where(w => w.Length > 0).All(w => GenericHrtfWords.Contains(w) || w.All(char.IsAsciiDigit));
    // "HRTF My ears: 2562 directions", "HRTF My ears (crossfading)", "HRTF My ears not usable (" (the module's log).
    [GeneratedRegex(@"(\bHRTF )([\w .-]+?)(?=: \d+ directions| \(crossfading\)| not usable \()")] private static partial Regex HrtfLogNameRegex();
    // DcsQvCull.ini "Hrtf=My ears" (to the line's end or a comment), and the module's config line of earlier builds,
    // "audio: config: Binaural=1 Hrtf=My ears HeadCircumferenceCm=57.0 ...", anywhere in a line.
    [GeneratedRegex(@"(?m)(\bHrtf\s*=\s*)([^\r\n;=]*?)(?=\s+HeadCircumferenceCm=|\s*;|\s*\r?$)")] private static partial Regex HrtfIniNameRegex();
    // A profile's JSON: "binauralHrtf": "My ears".
    [GeneratedRegex(@"(""binauralHrtf""\s*:\s*"")((?:[^""\\]|\\.)*)""")] private static partial Regex HrtfJsonNameRegex();
    // Checks and messages: ear profile "My ears" (HRTF set and HRTF profile in earlier builds; also JSON-escaped: ear profile \"My ears\").
    [GeneratedRegex(@"((?:\bHRTF (?:set |profile )?|\bear profile )(?:\\)?"")([^""\\]*)((?:\\)?"")")] private static partial Regex HrtfQuotedNameRegex();
    // app.log of earlier builds: "HRTF imported: My ears (2562 directions, 48000 Hz)".
    [GeneratedRegex(@"(\bHRTF imported: )([^\r\n(]+?)(?= \(\d+ directions)")] private static partial Regex HrtfImportedRegex();
    // A set's file, in the library or next to the module: hrtf\My ears.dcshrtf (also / and JSON's \\).
    [GeneratedRegex(@"(\bhrtf(?:\\\\|[\\/]))([^\\/:*?""<>|\r\n]+?)(\.dcshrtf\b)", RegexOptions.IgnoreCase)] private static partial Regex HrtfPathRegex();
    // Where a pilot's own SOFA file is ("The process cannot access the file 'D:\...\x.sofa' ..." in app.log of 0.8.1 and earlier).
    [GeneratedRegex(@"(?:(?<![A-Za-z])[A-Za-z]:|\\)[\\/][^""<>|\r\n:*?]*?\.sofa\b", RegexOptions.IgnoreCase)] private static partial Regex SofaPathRegex();

    private static string Readme(IReadOnlyList<DiagnosticEntry> entries) =>
        $"DCS Control {ProductInfo.VersionAndCommit} diagnostic package, {DateTimeOffset.Now.ToString("yyyy-MM-dd HH:mm zzz", CultureInfo.InvariantCulture)}.\n"
        + "Logs and settings of DCS, DCS Control's components and the headset software, DCS's crash reports, Windows Error Reporting's reports of DCS.exe and the graphics driver's Windows events. The Windows user name, PC name and e-mail addresses are replaced by <user>, <pc> and <e-mail>; account tokens, account ids and Steam IDs by <token>, <id> and <steam id>; the serial numbers of the headset and of SteamVR controllers, trackers and base stations by <serial>; network addresses (IPv4 and IPv6) and MAC addresses by <ip> and <mac>; Windows account SIDs by <sid>; the names of your own HRTF sets by \"personal set 1\" and so on.\n"
        + "Not replaced: a name that differs from your Windows user name (your full name, a company name in a OneDrive folder), other players' names in a multiplayer log, and passwords or keys another program wrote into its own log. Look the files over before you post the package.\n"
        + "Start with summary.txt: the headset software, what the profile asks for against what ran, frame generation in the last session, and the in-flight switches of these logs.\n"
        + "Large logs are cut to their last 8 MB (marked below). The key logs go in first; each other kind of file has its own share of the package, and files past it are listed only.\n\n"
        + string.Join("\n", entries.Select(e => string.Create(CultureInfo.InvariantCulture, $"{e.Name}  ({e.Bytes:N0} bytes{(e.Truncated ? ", last part" : "")})  from {e.Source}")));

    /// <summary>Writes a report the pilot may attach to an issue (Diagnostic report, the CLI's <c>diagnostic</c>) with the
    /// same names removed as in the diagnostic package. With <paramref name="stateRoot"/>, the names of the pilot's own
    /// HRTF sets (in the library, or deployed under <paramref name="savedGamesRoot"/>) go too, as in the package.</summary>
    public static void WriteReport(string path, string text, string? stateRoot = null, string? savedGamesRoot = null) => AtomicFile.WriteText(path, ReportText(text, stateRoot, savedGamesRoot));

    internal static string ReportText(string text, string? stateRoot = null, string? savedGamesRoot = null)
    {
        var redacted = Redactor()(text);
        // The set-naming patterns always run (a deleted set is still named in a profile or a message); the free-word pass
        // only with a set of the pilot's own.
        return HrtfNameRedactor(stateRoot, savedGamesRoot, freeWords: stateRoot is not null && HasPersonalSets(stateRoot, savedGamesRoot))(redacted);
    }

    /// <summary>The Saved Games\DCS folder above an options.lua (Config\options.lua); null without one.</summary>
    public static string? SavedGamesFromOptions(string? optionsPath)
    {
        if (string.IsNullOrWhiteSpace(optionsPath)) return null;
        try { return Path.GetDirectoryName(Path.GetDirectoryName(Path.GetFullPath(optionsPath))); }
        catch (Exception e) when (e is ArgumentException or NotSupportedException or PathTooLongException) { return null; }
    }

    /// <summary>Replaces the Windows user name (also in the user's profile folder), the PC name, e-mail addresses and SIDs.</summary>
    internal static Func<string, string> Redactor() => Redactor(Environment.UserName, Environment.GetFolderPath(Environment.SpecialFolder.UserProfile), Environment.MachineName);

    /// <summary>Removes what identifies the pilot: the user's profile folder in every spelling a log or JSON uses (\, \\,
    /// /), the user and profile folder names, the PC name, e-mail addresses, Windows account SIDs, and what Pimax's
    /// service logs carry (session tokens, account ids, the headset's serial number).</summary>
    internal static Func<string, string> Redactor(string user, string profile, string machine, HashSet<string>? knownSerials = null)
    {
        var folder = Path.GetFileName(profile.TrimEnd('\\', '/'));
        // Each name as written, as JSON writes it (Nicol\u00F2) and as an address writes it (file:///C:/Users/Mario%20Rossi/,
        // Mario+Rossi). A name stands where no letter touches it: "marco_backup", "marco2" and "/marco/" name the user,
        // "marcolino" does not. An account name that is also an everyday word ("user", "admin", "max") is removed as a whole
        // word only, or "user_id" and "max_fps" would go from every log.
        var names = new[] { user, folder }.Where(n => n.Length >= 3).Distinct(StringComparer.OrdinalIgnoreCase)
            .SelectMany(n => new[] { n, System.Text.Json.JsonEncodedText.Encode(n).ToString(), Uri.EscapeDataString(n), n.Replace(' ', '+') }.Distinct(StringComparer.Ordinal)
                .Select(spelling => (Spelling: spelling, Edge: EverydayAccountNames.Contains(n) ? @"\w" : @"\p{L}\p{M}")))
            .DistinctBy(n => n.Spelling, StringComparer.Ordinal).OrderByDescending(n => n.Spelling.Length).ToArray();
        // The setup's log also holds lines Windows PowerShell wrote in the console's code page: there a letter outside ASCII
        // is damaged, or written as its nearest plain letter. As a profile folder the name is known by its other letters.
        var damagedFolder = folder.Any(c => !char.IsAscii(c)) && folder.Any(char.IsAsciiLetterOrDigit)
            ? new Regex(@"(?<=Users[\\/]{1,2})" + string.Concat(folder.Select(c => char.IsAscii(c) ? Regex.Escape(c.ToString()) : @"[^\\/\r\n]{1,2}")) + @"(?=[\\/""']|\r?$)", RegexOptions.IgnoreCase | RegexOptions.Multiline) : null;
        var serials = knownSerials ?? new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        // Windows gives a PC's short (NetBIOS) name, cut to 15 characters; other programs log the whole one.
        var pcName = @"(?<![\w-])" + Regex.Escape(machine) + (machine.Length == 15 ? @"[\w-]*" : @"(?![\w-])");
        var paths = profile.Length > 3 ?new[] { (profile, @"C:\Users\<user>"), (profile.Replace("\\", "\\\\"), @"C:\\Users\\<user>"), (profile.Replace('\\', '/'), "C:/Users/<user>") } : [];
        return text =>
        {
            if (string.IsNullOrEmpty(text)) return text;
            // Windows account SIDs (S-1-5-21-...): the ProgramData layer folder (DcsControl-<sid>, LayerLocation) is named
            // in the records, the logs and the paths of everything the layers write.
            text = SidRegex().Replace(text, "<sid>");
            foreach (var (from, to) in paths) text = text.Replace(from, to, StringComparison.OrdinalIgnoreCase);
            // The PC name goes before the user names: a PC named after its user ("JOHN-PC") would otherwise become "<user>-PC".
            if (machine.Length >= 3) text = Regex.Replace(text, pcName, "<pc>", RegexOptions.IgnoreCase);
            // Short names are removed where they are a profile folder, anywhere else only from three letters up.
            if (folder.Length is > 0 and < 3) text = Regex.Replace(text, @"(?<=Users[\\/]{1,2})" + Regex.Escape(folder) + @"(?=[\\/""]|$)", "<user>", RegexOptions.IgnoreCase);
            if (damagedFolder is not null) text = damagedFolder.Replace(text, "<user>");
            foreach (var (name, edge) in names) text = Regex.Replace(text, "(?<![" + edge + "])" + Regex.Escape(name) + "(?![" + edge + "])", "<user>", RegexOptions.IgnoreCase);
            // An 8.3 short name of the profile folder ("C:\Users\GIUSEP~1") starts with the name too.
            text = ShortProfileRegex().Replace(text, "<user>");
            text = TokenRegex().Replace(text, "${key}${sep}<token>");
            text = AccountRegex().Replace(text, "${key}${sep}<id>");
            // A serial number seen once (next to its label) is removed wherever else it appears, also in later files.
            // Next to its label always; elsewhere also glued to letters (Pimax writes "<serial>platMap", and a serial that
            // starts or ends with a letter may touch a word), but never inside a longer number: a digit edge must not touch
            // another digit. A learnt serial always holds a digit, so no plain word can contain it.
            LearnSerials(text, serials);
            text = SerialRegex().Replace(text, m => DateLike(m.Groups["serial"].Value) ? m.Value : m.Groups["key"].Value + m.Groups["sep"].Value + "<serial>");
            text = SteamVrSerialRegex().Replace(text, m => m.Value[..(m.Groups["serial"].Index - m.Index)] + "<serial>");
            // SteamVR's lighthouse devices (controllers, trackers, base stations), bare in vrserver.txt and inside the key
            // names of steamvr.vrsettings ("/devices/htc/vive_trackerLHR-1A2B3C4D").
            text = LighthouseSerialRegex().Replace(text, "<serial>");
            foreach (var serial in serials.OrderByDescending(s => s.Length))
                text = Regex.Replace(text, SerialEdge(serial[0], before: true) + Regex.Escape(serial) + SerialEdge(serial[^1], before: false), "<serial>", RegexOptions.IgnoreCase);
            // Steam IDs: what Steam's API prints into DCS's output ("Caching Steam ID: 7656119…"), in both spellings.
            text = SteamId64Regex().Replace(text, "<steam id>");
            text = SteamId3Regex().Replace(text, "[U:1:<id>]");
            // Network addresses: MAC addresses, and IPv4 addresses where they are one (never a version such as 2.9.31.12345).
            text = MacRegex().Replace(text, "<mac>");
            text = MacLabelledRegex().Replace(text, "${key}${sep}<mac>");
            // IPv6 first: an address that ends in dotted form (::ffff:203.0.113.7) goes as one.
            text = Ipv6Regex().Replace(text, m => IsIpv6Address(m.Value) ? "<ip>" : m.Value);
            text = Ipv4Regex().Replace(text, m => IsAddress(text, m) ? "<ip>" : m.Value);
            return EmailRegex().Replace(text, "<e-mail>");
        };
    }

    /// <summary>Adds the headset serial numbers <paramref name="text"/> names to <paramref name="serials"/>: next to a
    /// serial label (Pimax), as SteamVR's active HMD ("Active HMD set to lighthouse.LHR-…") and as its
    /// Prop_SerialNumber_String property. Only values with a digit, so a word ("Null Serial Number") is never learnt, and
    /// only ones that look like a serial (8 characters or more, not one repeated character, not a date): a placeholder
    /// such as "000000" would otherwise be removed from every number in every file. Shorter ones are still removed at
    /// their label. The value is on the label's line: an empty label at a line's end ("Light SN:") never takes the next
    /// line's timestamp, which would remove that date from every file.</summary>
    internal static void LearnSerials(string text, ISet<string> serials)
    {
        if (string.IsNullOrEmpty(text)) return;
        foreach (Match m in SerialRegex().Matches(text)) if (LooksLikeSerial(m.Groups["serial"].Value)) serials.Add(m.Groups["serial"].Value);
        foreach (Match m in SteamVrSerialRegex().Matches(text)) if (LooksLikeSerial(m.Groups["serial"].Value)) serials.Add(m.Groups["serial"].Value);
        foreach (Match m in LighthouseSerialRegex().Matches(text)) serials.Add(m.Value);
    }
    /// <summary>Account names that are everyday words in logs: removed as whole words only.</summary>
    private static readonly HashSet<string> EverydayAccountNames = new(StringComparer.OrdinalIgnoreCase)
    {
        "user", "users", "admin", "administrator", "owner", "pilot", "gamer", "guest", "default", "public", "home", "test", "max", "dcs", "pimax", "steam", "windows", "game", "games", "main", "local", "system",
    };
    private static string SerialEdge(char edge, bool before) =>
        !char.IsAsciiDigit(edge) ? "" : before ? "(?<![0-9])" : "(?![0-9])";
    private static bool LooksLikeSerial(string value) =>
        value.Length >= 8 && value.Where(char.IsAsciiLetterOrDigit).Select(char.ToUpperInvariant).Distinct().Count() > 1 && !DateLike(value);
    /// <summary>A date (2026-11-29, 26-11-29, a log file's 2026-11-29-03): never a serial, whatever label stands before it.</summary>
    private static bool DateLike(string value) => DateLikeRegex().IsMatch(value);
    [GeneratedRegex(@"^(?:\d{4}-\d{1,2}-\d{1,2}|\d{1,2}-\d{1,2}-\d{2,4})(?:-\d{1,2}){0,3}$")] private static partial Regex DateLikeRegex();

    /// <summary>Whether a dotted quad is a network address rather than a file version ("nvngx_dlss.dll 3.7.10.0" in
    /// modules.txt, "version 10.1.2.3"; DCS's own "2.9.31.12345" is no dotted quad). Every one is, home network or
    /// public, unless it stands where a version does: right after a version word ("version", "build", "driver",
    /// "nvngx"…) or on a line that names a program file (.dll, .exe, .sys) shortly before it. One with a port or after
    /// an address word ("ip", "host", "connect to", "from"…) is an address even there. Loopback, 0.0.0.0, 255.x and
    /// a.b.c.0 (a network number) stay: they are no one's address.</summary>
    private static bool IsAddress(string text, Match m)
    {
        var o = m.Groups["o"].Captures.Select(c => int.Parse(c.Value, CultureInfo.InvariantCulture)).ToArray();
        if (o[0] is 127 or 0 or 255) return false;
        var after = m.Index + m.Length;
        if (after + 1 < text.Length && text[after] is ':' or '/' && char.IsAsciiDigit(text[after + 1])) return true;   // a port, or a network ("/24")
        var before = text[Math.Max(0, m.Index - 24)..m.Index];
        if (AddressWordRegex().IsMatch(before)) return true;
        if (VersionWordRegex().IsMatch(before)) return false;
        // One ending in .0 right after a product name with a hyphen, underscore or capital ("Quad-Views-Foveated 1.1.6.0",
        // "OpenXR-SDK 1.0.34.0") is a version. Not every x.y.z.0 is: in a /16 it is a host (review 2026-12-13).
        if (o[3] == 0 && ProductBeforeRegex().IsMatch(before)) return false;
        var line = text[Math.Max(0, m.Index - 48)..m.Index];
        return !ProgramFileRegex().IsMatch(line[(line.LastIndexOf('\n') + 1)..]);
    }
    /// <summary>Whether a run of hexadecimal groups and colons is an IPv6 address: it parses as one and is written as
    /// one, with "::" or all eight groups, and with a digit ("fe80::1c2d:3e4f", never a time of day "10:00:00", a MAC
    /// address or C++'s "ed::add"). Loopback (::1) and the empty address (::) stay.</summary>
    private static bool IsIpv6Address(string value)
    {
        var zone = value.IndexOf('%');
        var address = zone < 0 ? value : value[..zone];
        if (!address.Contains("::", StringComparison.Ordinal) && address.Count(c => c == ':') != 7) return false;
        if (!address.Any(char.IsAsciiDigit)) return false;
        if (!System.Net.IPAddress.TryParse(address, out var parsed) || parsed.AddressFamily != System.Net.Sockets.AddressFamily.InterNetworkV6) return false;
        return !System.Net.IPAddress.IsLoopback(parsed) && !parsed.Equals(System.Net.IPAddress.IPv6Any);
    }
    [GeneratedRegex(@"(?<![\w:.%])(?:[0-9A-F]{0,4}:){2,7}(?:(?:\d{1,3}\.){3}\d{1,3}|[0-9A-F]{1,4})?(?:%\w+)?(?![\w:])", RegexOptions.IgnoreCase)] private static partial Regex Ipv6Regex();
    [GeneratedRegex(@"LH[RB]-[0-9A-F]{8}(?![0-9A-Z])", RegexOptions.IgnoreCase)] private static partial Regex LighthouseSerialRegex();
    [GeneratedRegex(@"\.(?:dll|exe|sys)\b", RegexOptions.IgnoreCase)] private static partial Regex ProgramFileRegex();
    [GeneratedRegex(@"(?<!\d)7656119\d{10}(?!\d)")] private static partial Regex SteamId64Regex();
    [GeneratedRegex(@"\[U:1:\d+\]")] private static partial Regex SteamId3Regex();
    [GeneratedRegex(@"[\w.+-]+@[\w-]+(\.[\w-]+)+")] private static partial Regex EmailRegex();
    [GeneratedRegex(@"(?<=Users[\\/]{1,2})[^\\/\s]{1,6}~\d+", RegexOptions.IgnoreCase)] private static partial Regex ShortProfileRegex();
    [GeneratedRegex(@"(?<key>\b(?:access_?token|refresh_?token|token|authorization|bearer)\b)(?<sep>[""']?\s*[:=]\s*[""']?\s*)(?!<token>)[^\s,""'}]+", RegexOptions.IgnoreCase)] private static partial Regex TokenRegex();
    [GeneratedRegex(@"(?<key>\b(?:user_?id|account_?id)\b)(?<sep>[""']?\s*[:=]\s*[""']?)\w+", RegexOptions.IgnoreCase)] private static partial Regex AccountRegex();
    [GeneratedRegex(@"(?<key>\b(?:serial(?:[ _]?number)?|hmd_?sn|device_?sn|sn)\b)(?<sep>[""']?[ \t]*[:=][ \t]*[""']?)(?<serial>(?=[A-Z0-9-]*\d)[A-Z0-9][A-Z0-9-]{5,})", RegexOptions.IgnoreCase)] private static partial Regex SerialRegex();
    [GeneratedRegex(@"(?:\bActive HMD set to [\w-]+\.|\bProp_SerialNumber_String[ \t""':=]{1,40})(?<serial>(?=[\w-]*\d)[A-Za-z0-9][\w-]{5,})", RegexOptions.IgnoreCase)] private static partial Regex SteamVrSerialRegex();
    [GeneratedRegex(@"(?<![\w.])(?:(?<o>25[0-5]|2[0-4]\d|1\d\d|[1-9]?\d)\.){3}(?<o>25[0-5]|2[0-4]\d|1\d\d|[1-9]?\d)(?!\w|\.\d)")] private static partial Regex Ipv4Regex();
    [GeneratedRegex(@"(?:\b(?:ip|ipv4|addr|address|host|hostname|server|client|peer|remote|gateway|dns|endpoint|proxy|router|subnet|network|connect(?:ed|ing)?\s+to|from|to|at|via)|@)\W{0,4}$", RegexOptions.IgnoreCase)] private static partial Regex AddressWordRegex();
    [GeneratedRegex(@"(?:^|\s)(?=[A-Za-z0-9_-]*(?:[-_]|[A-Z]))[A-Za-z][A-Za-z0-9_-]+ $")] private static partial Regex ProductBeforeRegex();
    [GeneratedRegex(@"\b(?:version|ver|build|release|driver|firmware|runtime|sdk|nvngx\w*|dlss\w*|openxr|v)\W{0,3}$", RegexOptions.IgnoreCase)] private static partial Regex VersionWordRegex();
    [GeneratedRegex(@"(?<![\w:-])[0-9A-F]{2}(?<s>[:-])(?:[0-9A-F]{2}\k<s>){4}[0-9A-F]{2}(?![\w:-])", RegexOptions.IgnoreCase)] private static partial Regex MacRegex();
    [GeneratedRegex(@"(?<key>\bmac(?:[ _]?addr(?:ess)?)?\b)(?<sep>[""']?\s*[:=]\s*[""']?)[0-9A-F]{12}\b", RegexOptions.IgnoreCase)] private static partial Regex MacLabelledRegex();

    /// <summary>A file another program may be writing: whole up to <paramref name="head"/> + <paramref name="tail"/> bytes,
    /// otherwise its first <paramref name="head"/> and last <paramref name="tail"/> bytes with a line saying what was left out.
    /// Both parts are decoded with the encoding the file's byte order mark names (UTF-8 without one): a UTF-16 log's tail
    /// has no mark of its own, and read as UTF-8 no name in it could be found and removed.</summary>
    internal static string HeadAndTail(string path, long head, long tail)
    {
        using var stream = SharedFile.Open(path);
        var length = stream.Length;
        if (length <= head + tail) { using var whole = new StreamReader(stream, Encoding.UTF8, true); return whole.ReadToEnd(); }
        var start = new byte[head];
        stream.ReadExactly(start);
        var (encoding, mark) = ByteOrderMark(start);
        var first = encoding.GetString(start, mark, start.Length - mark);
        // Up to the last whole line (a character cut at the end of the head goes with it).
        if (first.LastIndexOf('\n') is var newline and > 0) first = first[..(newline + 1)];
        // A UTF-16 tail starts on a whole code unit, counted from the file's start.
        var from = length - tail;
        if (encoding is UnicodeEncoding && from % 2 != 0) from++;
        stream.Seek(from, SeekOrigin.Begin);
        using var reader = new StreamReader(stream, encoding, false);
        var end = reader.ReadToEnd();
        var resume = end.IndexOf('\n') is var cut and >= 0 && cut < end.Length - 1 ? end[(cut + 1)..] : end;
        return first + string.Create(CultureInfo.InvariantCulture, $"\n[... {length - head - tail:N0} bytes left out by the diagnostic package ...]\n") + resume;
    }

    /// <summary>The encoding a file's first bytes name (UTF-8, UTF-16 LE or BE) and the mark's length; UTF-8 without one.</summary>
    internal static (Encoding Encoding, int Length) ByteOrderMark(ReadOnlySpan<byte> start) =>
        start is [0xEF, 0xBB, 0xBF, ..] ? (Encoding.UTF8, 3)
        : start is [0xFF, 0xFE, ..] ? (Encoding.Unicode, 2)
        : start is [0xFE, 0xFF, ..] ? (Encoding.BigEndianUnicode, 2)
        : (Encoding.UTF8, 0);
    /// <summary>The last <paramref name="limit"/> bytes of a file another program may be writing.</summary>
    internal static string Tail(string path, long limit)
    {
        using var stream = SharedFile.Open(path);
        if (stream.Length <= limit) { using var whole = new StreamReader(stream, Encoding.UTF8, true); return whole.ReadToEnd(); }
        // The cut-off tail has no byte order mark: the encoding comes from the file's first bytes, as in HeadAndTail.
        Span<byte> mark = stackalloc byte[3];
        var read = stream.ReadAtLeast(mark, 3, throwOnEndOfStream: false);
        var (encoding, _) = ByteOrderMark(mark[..read]);
        var from = stream.Length - limit;
        if (encoding is UnicodeEncoding && from % 2 != 0) from++;
        stream.Seek(from, SeekOrigin.Begin);
        using var reader = new StreamReader(stream, encoding, false);
        return reader.ReadToEnd();
    }

    /// <summary>DLSS, DirectX and loader DLLs in DCS's bin folder with their file versions (DCS's own DLSS version).</summary>
    private static string BinaryVersions(string bin)
    {
        var builder = new StringBuilder();
        try
        {
            foreach (var file in Directory.EnumerateFiles(bin, "*.dll").Where(f => Path.GetFileName(f) is var n && (n.StartsWith("nvngx", StringComparison.OrdinalIgnoreCase) || n.StartsWith("dxgi", StringComparison.OrdinalIgnoreCase) || n.StartsWith("d3d", StringComparison.OrdinalIgnoreCase) || n.StartsWith("openxr", StringComparison.OrdinalIgnoreCase) || n.StartsWith("sl.", StringComparison.OrdinalIgnoreCase))).Order())
            {
                var info = FileVersionInfo.GetVersionInfo(file);
                builder.Append(CultureInfo.InvariantCulture, $"{Path.GetFileName(file)}\t{(info.FileMajorPart + info.FileMinorPart + info.FileBuildPart + info.FilePrivatePart == 0 ? "-" : $"{info.FileMajorPart}.{info.FileMinorPart}.{info.FileBuildPart}.{info.FilePrivatePart}")}\t{new FileInfo(file).Length:N0} bytes\t{info.CompanyName}\n");
            }
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException) { builder.Append(e.Message); }
        return builder.ToString();
    }

    /// <summary>The active OpenXR runtime and every implicit API layer registered for all users and this user, with its
    /// state (0 = enabled): another Quad Views or overlay layer explains many problems.</summary>
    private static string OpenXrRegistry()
    {
        var builder = new StringBuilder();
        foreach (var (hive, name) in new[] { (Registry.LocalMachine, "HKLM"), (Registry.CurrentUser, "HKCU") })
        {
            try
            {
                using var root = hive.OpenSubKey(@"SOFTWARE\Khronos\OpenXR\1");
                if (root is null) continue;
                if (root.GetValue("ActiveRuntime") is string runtime) builder.Append(CultureInfo.InvariantCulture, $"{name} ActiveRuntime = {runtime}\n");
                foreach (var kind in new[] { "ApiLayers\\Implicit", "ApiLayers\\Explicit" })
                {
                    using var layers = root.OpenSubKey(kind);
                    if (layers is null) continue;
                    foreach (var manifest in layers.GetValueNames())
                        builder.Append(CultureInfo.InvariantCulture, $"{name} {kind} {(Equals(layers.GetValue(manifest), 0) ? "enabled " : "disabled")} {manifest}{(File.Exists(manifest) ? "" : "  (file missing)")}\n");
                }
            }
            catch (Exception e) when (e is System.Security.SecurityException or UnauthorizedAccessException or IOException) { builder.Append(name).Append(": ").Append(e.Message).Append('\n'); }
        }
        return builder.Length == 0 ? "No OpenXR registration found.\n" : builder.ToString();
    }

    /// <summary>Windows version, CPU, memory and display adapters with their driver versions (from the registry).</summary>
    private static string SystemSummary()
    {
        var builder = new StringBuilder();
        builder.Append(CultureInfo.InvariantCulture, $"DCS Control {ProductInfo.VersionAndCommit}\nWindows {Environment.OSVersion.Version} ({(Environment.Is64BitOperatingSystem ? "64-bit" : "32-bit")})\nLogical processors {Environment.ProcessorCount}\n");
        try
        {
            using var cpu = Registry.LocalMachine.OpenSubKey(@"HARDWARE\DESCRIPTION\System\CentralProcessor\0");
            if (cpu?.GetValue("ProcessorNameString") is string name) builder.Append("CPU ").Append(name.Trim()).Append('\n');
            using var build = Registry.LocalMachine.OpenSubKey(@"SOFTWARE\Microsoft\Windows NT\CurrentVersion");
            if (build?.GetValue("DisplayVersion") is string display) builder.Append("Windows release ").Append(display).Append(", build ").Append(build.GetValue("CurrentBuild")).Append('\n');
            using var adapters = Registry.LocalMachine.OpenSubKey(@"SYSTEM\CurrentControlSet\Control\Class\{4d36e968-e325-11ce-bfc1-08002be10318}");
            foreach (var key in adapters?.GetSubKeyNames().Where(k => k.Length == 4 && k.All(char.IsDigit)) ?? [])
            {
                using var adapter = adapters!.OpenSubKey(key);
                if (adapter?.GetValue("DriverDesc") is string desc) builder.Append("GPU ").Append(desc).Append(", driver ").Append(adapter.GetValue("DriverVersion")).Append('\n');
            }
        }
        catch (Exception e) when (e is System.Security.SecurityException or UnauthorizedAccessException or IOException) { builder.Append(e.Message).Append('\n'); }
        if (NvidiaSettings.ThreadedOptimizationForDcs() is { } threaded) builder.Append("NVIDIA Threaded optimization for DCS: ").Append(threaded.Value).Append(" (").Append(threaded.Where).Append(")\n");
        if (NvidiaSettings.MfaaForDcs() is { } mfaa) builder.Append("NVIDIA MFAA for DCS: ").Append(mfaa.On ? "On" : "Off").Append(" (").Append(mfaa.Where).Append(")\n");
        if (NvidiaSettings.DlssPresetForDcs() is { } dlssPreset) builder.Append("NVIDIA DLSS-SR preset for DCS: ").Append(dlssPreset.Forced ? "forces " + dlssPreset.Name : "not forced").Append(dlssPreset.FromDcsProfile ? " (DCS program profile)" : " (base profile)").Append(dlssPreset.LatestDll is { } latest ? latest ? ", latest DLL on" : ", latest DLL off" : "").Append('\n');
        if (PimaxSettings.Describe(HeadsetRefresh.PimaxRuntimeFolder) is { } view) builder.Append("Pimax settings that change the view: ").Append(view).Append('\n');
        builder.Append(CultureInfo.InvariantCulture, $"Physical memory about {GC.GetGCMemoryInfo().TotalAvailableMemoryBytes / (1024 * 1024 * 1024.0):0} GB\n");
        return builder.ToString();
    }
}
