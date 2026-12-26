using System.Text.RegularExpressions;

namespace DcsVr.Core;

/// <summary>What the app says while a DCS started without Launch DCS runs, or after it (GitHub #78): the parts of the
/// applied profile that only exist in the environment Launch DCS gives DCS (its OpenXR layers and variables) and so are not
/// in that flight. Shown only when dcs.log and app.log prove it; whatever cannot be told apart gives nothing.</summary>
/// <param name="Running">That DCS still runs; otherwise it was the last flight.</param>
/// <param name="Keys">The named parts, as the page knows them: quad, dlss, framegen, edges, pupil, depth, panel.</param>
public sealed partial record LaunchNotice(bool Running, string Text, string Todo, IReadOnlyList<string> Keys)
{
    /// <summary>DCS ran with quad views all the same: Pimax's own or the pilot's own install, not this profile's.</summary>
    public bool OtherQuadViews { get; init; }

    /// <summary>The launch line lands in app.log after DCS starts (an administrator prompt can be in between).</summary>
    public static readonly TimeSpan Settle = TimeSpan.FromMinutes(3);
    /// <summary>How long after DCS has closed it is still said.</summary>
    public static readonly TimeSpan Recent = TimeSpan.FromHours(12);
    /// <summary>How long after Launch DCS a DCS started by DCS's own updater may still belong to that launch.</summary>
    public static readonly TimeSpan UpdateSpan = TimeSpan.FromHours(6);

    /// <summary>The parts of <paramref name="profile"/> that need Launch DCS. Not Pimax's own Quad Views, the engine and CPU
    /// optimizations or 3D audio, which run from any start; DLSS 5 only where it works on the Quad Views focus area; the
    /// headset panel only where the pilot chose it (with frame generation alone it is that part's own), as Launch DCS
    /// loads it: with a key, or shown at start (GitHub #90).</summary>
    public static IReadOnlyList<(string Key, string Name)> Parts(VrProfile profile)
    {
        var p = profile.ForLaunch();
        if (p.Desktop) return [];
        return new (bool On, string Key, string Name)[]
        {
            (p.QuadViews == QuadProvider.QuadViewsFoveated, "quad", "Quad Views"),
            (p.NeuralRendering && p.UsesQuadFocus, "dlss", "DLSS 5"),
            (p.FrameGen != FrameGeneration.Off, "framegen", "frame generation"),
            (p.UsesHeadTurnCompensation, "edges", "Fast head-turn compensation"),
            (p.UsesPupilShift, "pupil", "Pupil shift"),
            (p.UsesDepthBoost, "depth", "Depth boost"),
            (p.HeadsetPanel && (p.DiagnosticOverlayAtStart || NeuralHotkeys.Bound(p.DiagnosticOverlayKey, NeuralHotkeys.DiagnosticDefault)), "panel", "the headset panel"),
        }.Where(x => x.On).Select(x => (x.Key, x.Name)).ToArray();
    }

    /// <summary>The notice itself, or null when the profile has no part that needs Launch DCS.</summary>
    public static LaunchNotice? For(VrProfile profile, bool running)
    {
        var parts = Parts(profile);
        if (parts.Count == 0) return null;
        var names = parts.Select(p => p.Name).ToArray();
        var list = names.Length == 1 ? names[0] : string.Join(", ", names[..^1]) + " and " + names[^1];
        list = char.ToUpperInvariant(list[0]) + list[1..];
        var many = names.Length > 1 || parts[0].Key == "quad";
        return new(running,
            $"DCS was started without Launch DCS. {list} from this profile {(running ? many ? "are" : "is" : many ? "were" : "was")} not active in {(running ? "this" : "the last")} flight.",
            running ? "Close DCS and start it with Launch DCS." : "Next time, start DCS with Launch DCS.", [.. parts.Select(p => p.Key)]);
    }

    /// <summary>The notice for the last session in <paramref name="dcsLog"/>, from the same evidence as Configured vs ran
    /// (<see cref="Diagnostics.ReadLaunchEvidence"/>). <paramref name="running"/>: the game DCS processes running now.</summary>
    public static LaunchNotice? Read(string? stateRoot, AppliedProfile? applied, string? dcsLog, IReadOnlyList<DcsInstance> running, DateTimeOffset now)
    {
        if (stateRoot is null || applied?.Executable is not { } appliedExe || Parts(applied.Profile).Count == 0) return null;
        try
        {
            if (dcsLog is null || !File.Exists(dcsLog)) return null;
            var written = new DateTimeOffset(File.GetLastWriteTimeUtc(dcsLog), TimeSpan.Zero);
            var head = SharedFile.ReadHead(dcsLog, 256 * 1024);
            if (LastFlight.ParseDcsSession(head, "", written) is not { } session) return null;
            var start = session.Start;
            if (now - start < Settle) return null;
            // A DCS that runs must be the one this log is from: another one (another install or Saved Games folder, one that
            // cannot be read) says nothing about this session, nor this session about it.
            if (running.Count > 0)
            {
                if (!running.Any(r => r.StartTicks != 0 && new DateTimeOffset(new DateTime(r.StartTicks, DateTimeKind.Utc)) is var at && at >= start.AddMinutes(-1) && at <= start.AddSeconds(5))) return null;
            }
            else if (now - written > Recent) return null;
            // The profile was applied after DCS had started: that flight never had it.
            if (applied.Journal.CreatedAt > start) return null;
            // On the monitor no VR part was expected: DCS lists its OpenXR layers only in VR.
            if (!head.Contains("OpenXR: Available Layers:", StringComparison.Ordinal)) return null;
            // A layer only Launch DCS loads is there: it was Launch DCS, whatever app.log says (its line not written, or a
            // version before 0.7.0). The pilot's own Quad Views has the bundled one's name, so alone it settles nothing.
            bool Layer(string name) => head.Contains("Name=XR_APILAYER_" + name, StringComparison.Ordinal);
            if (Layer("CHEEKY_") || Layer("XRFrameBridge_") || Layer("DCSVR_")) return null;
            if (Layer("MBUCCHIA_quad_views_foveated") && Parts(applied.Profile).All(p => p.Key == "quad")) return null;
            if (CommandLineRegex().Match(head) is not { Success: true } line || DcsProcess.ParseCommandLine(line.Groups[1].Value) is not { Server: false }) return null;
            // --restarted: DCS's launcher or DCS itself started it again, perhaps from a Launch DCS of any time before.
            var tokens = DcsProcess.Tokens(line.Groups[1].Value); var exe = tokens[0];
            if (!Path.IsPathFullyQualified(exe) || tokens.Any(t => t.Equals("--restarted", StringComparison.OrdinalIgnoreCase) || t.Equals(LaunchArguments.ForceDisableVr, StringComparison.OrdinalIgnoreCase))) return null;
            if (InstallRoot(exe) is not { } root || !root.Equals(InstallRoot(appliedExe), StringComparison.OrdinalIgnoreCase)) return null;
            var launch = Diagnostics.ReadLaunchEvidence(stateRoot, start);
            if (launch is not { State: "other", Covered: true, Later: null }) return null;
            if (launch.LaunchedAt is { } last && start - last < UpdateSpan && UpdatedSince(root, last)) return null;
            var notice = For(applied.Profile, running.Count > 0);
            return notice is null ? null : notice with { OtherQuadViews = head.Contains("Enabled extension: XR_VARJO_quad_views", StringComparison.Ordinal) };
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException or ArgumentException or NotSupportedException) { return null; }
    }

    /// <summary>The install folder of a DCS.exe (it is in bin, or bin-mt on older versions).</summary>
    private static string? InstallRoot(string executable) => Path.GetDirectoryName(Path.GetDirectoryName(SystemPaths.Canonical(executable)));

    /// <summary>DCS's own updater (the standalone edition has one; Steam updates its own) worked after the launch at
    /// <paramref name="launched"/>: it may have started this DCS for that launch. Without its log that cannot be ruled out.</summary>
    private static bool UpdatedSince(string root, DateTimeOffset launched)
    {
        if (!File.Exists(Path.Combine(root, "bin", "DCS_updater.exe"))) return false;
        var log = Path.Combine(root, "autoupdate_log.txt");
        return !File.Exists(log) || File.GetLastWriteTimeUtc(log) >= launched.UtcDateTime;
    }

    [GeneratedRegex(@"\): Command line: ([^\r\n]+)")] private static partial Regex CommandLineRegex();
}
