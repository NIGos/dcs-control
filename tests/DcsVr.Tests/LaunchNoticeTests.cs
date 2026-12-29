using System.Security.AccessControl;
using System.Security.Principal;
using DcsVr.Core;

namespace DcsVr.Tests;

/// <summary>"DCS was started without Launch DCS" (GitHub #78): said only when dcs.log and app.log prove it and the applied
/// profile has parts that need Launch DCS; each start that cannot be told apart from a Launch DCS gives nothing.</summary>
static class LaunchNoticeTests
{
    public static void Register(Action<string, Action> test, Action<bool, string> require, string root)
    {
        var now = DateTimeOffset.UtcNow; now = now.AddTicks(-(now.Ticks % TimeSpan.TicksPerSecond));
        var number = 0;
        var flying = new VrProfile { Desktop = false, QuadViews = QuadProvider.QuadViewsFoveated, QuadFocusAdapter = true, NeuralRendering = true, FrameGen = FrameGeneration.Off, PupilShift = false, DepthBoost = false };

        // One PC: a DCS install, its dcs.log and the app's app.log. The session starts 20 minutes ago.
        LaunchNotice? Case(string? options = "", double[]? launches = null, bool running = true, VrProfile? profile = null, string? exe = null, string log = "OpenXR: Available Layers: (0)",
            double appliedMinutes = -60 * 24, double startedMinutes = -20, double closedMinutes = 0, double processOffset = -1, bool processTime = true, double? logFrom = -60 * 48, bool updater = false, double? updated = null, Action<string>? prepare = null, bool noLog = false)
        {
            var folder = Path.Combine(root, "launch-notice", (++number).ToString()); var state = Path.Combine(folder, "state"); var install = Path.Combine(folder, "DCS World");
            Directory.CreateDirectory(state); Directory.CreateDirectory(Path.Combine(install, "bin")); var ownExe = Path.Combine(install, "bin", "DCS.exe"); File.WriteAllText(ownExe, "");
            var start = now.AddMinutes(startedMinutes);
            if (updater) File.WriteAllText(Path.Combine(install, "bin", "DCS_updater.exe"), "");
            if (updated is { } at) { var u = Path.Combine(install, "autoupdate_log.txt"); File.WriteAllText(u, ""); File.SetLastWriteTimeUtc(u, start.AddMinutes(at).UtcDateTime); }
            var dcsLog = Path.Combine(folder, "dcs.log");
            if (!noLog) File.WriteAllLines(dcsLog, [$"=== Log opened UTC {start:yyyy-MM-dd HH:mm:ss}", $"{start:yyyy-MM-dd HH:mm:ss}.681 WARNING EDCORE (Main): hypervisor is active",
                .. options is null ? Array.Empty<string>() : [$"{start:yyyy-MM-dd HH:mm:ss}.900 INFO    APP (Main): Command line: \"{exe ?? ownExe}\" {options}"], $"{start:yyyy-MM-dd HH:mm:ss}.990 INFO    VISUALIZER (Main): {log}"]);
            if (!noLog) File.SetLastWriteTimeUtc(dcsLog, running ? now.UtcDateTime : now.AddMinutes(-closedMinutes).UtcDateTime);
            var appLog = new List<string>();
            if (logFrom is { } from) appLog.Add(Line(start.AddMinutes(from), "DCS Control started"));
            appLog.AddRange((launches ?? []).Select(m => Line(start.AddMinutes(m), "DCS launch: Pimax Play 2.0.5")));
            if (appLog.Count > 0) File.WriteAllLines(Path.Combine(state, "app.log"), appLog);
            prepare?.Invoke(state);
            var journal = new TransactionJournal { Id = "t", ProfileId = "p", CreatedAt = start.AddMinutes(appliedMinutes) };
            var applied = new AppliedProfile(journal, profile ?? flying, Path.Combine(folder, "profile.json"), ownExe, null, null);
            return LaunchNotice.Read(state, applied, dcsLog, running ? [new DcsInstance(4242, processTime ? start.AddSeconds(processOffset).UtcTicks : 0)] : [], now);
        }
        string Line(DateTimeOffset at, string text) => $"{at.ToLocalTime():yyyy-MM-dd HH:mm:ss.fff} 0.7.7 {text}";
        void Nothing(LaunchNotice? notice, string why) => require(notice is null, why + ": " + notice?.Text);

        test("DCS started without Launch DCS: the notice names the applied parts that are not active, in this flight and after it", () =>
        {
            var during = Case(); var after = Case(running: false, closedMinutes: 10);
            require(during is { Running: true, Text: "DCS was started without Launch DCS. Quad Views and DLSS 5 from this profile are not active in this flight.", Todo: "Close DCS and start it with Launch DCS." } && during.Keys.SequenceEqual(["quad", "dlss"]), during?.ToString() ?? "nothing");
            require(after is { Running: false, Text: "DCS was started without Launch DCS. Quad Views and DLSS 5 from this profile were not active in the last flight.", Todo: "Next time, start DCS with Launch DCS." }, after?.ToString() ?? "nothing");
            require(Case(launches: [-600]) is not null, "a Launch DCS of ten hours before is another flight");
            require(LaunchNotice.For(flying with { QuadViews = QuadProvider.None, NeuralRendering = false, FrameGen = FrameGeneration.Nvidia }, true)?.Text == "DCS was started without Launch DCS. Frame generation from this profile is not active in this flight.", "one part");
            require(LaunchNotice.For(flying with { NeuralRendering = false }, true)?.Text.Contains(" Quad Views from this profile are not active ") == true, "Quad Views alone");
            require(LaunchNotice.For(flying with { FrameGen = FrameGeneration.Nvidia }, true)?.Text.Contains(" Quad Views, DLSS 5 and frame generation from ") == true, "three parts");
            Nothing(Case(running: false, closedMinutes: 13 * 60, startedMinutes: -14 * 60), "a flight of long ago");
        });
        test("Launch notice: engine-only and monitor profiles, and Pimax's own Quad Views, work from any start and get nothing", () =>
        {
            var engine = new VrProfile { Desktop = false, EngineOptimizations = true, CpuBoost = true, BinauralAudio = true, QuadViews = QuadProvider.None, NeuralRendering = false, FoveatedDlss = false, FrameGen = FrameGeneration.Off, PupilShift = false, DepthBoost = false };
            Nothing(Case(profile: engine), "engine only"); Nothing(Case(profile: engine with { QuadViews = QuadProvider.PimaxNative }), "Pimax's own Quad Views");
            Nothing(Case(profile: flying with { Desktop = true, FrameGen = FrameGeneration.Nvidia }), "monitor profile");
            Nothing(Case(log: "Created window"), "a session without OpenXR (on the monitor)"); Nothing(Case(options: "--force_disable_VR"), "DCS's own 2D switch");
        });
        // GitHub #90: the panel is drawn by a layer only Launch DCS loads. With the panel alone in the profile nothing was said.
        test("Launch notice: the headset panel needs Launch DCS too, alone or beside other parts, when its key or its start can show it", () =>
        {
            var panel = new VrProfile { Desktop = false, QuadViews = QuadProvider.None, NeuralRendering = false, FoveatedDlss = false, FrameGen = FrameGeneration.Off, PupilShift = false, DepthBoost = false, HeadsetPanel = true };
            require(Case(profile: panel) is { Text: "DCS was started without Launch DCS. The headset panel from this profile is not active in this flight." } alone && alone.Keys.SequenceEqual(["panel"]), Case(profile: panel)?.ToString() ?? "nothing");
            require(Case(profile: panel, running: false, closedMinutes: 10)?.Text == "DCS was started without Launch DCS. The headset panel from this profile was not active in the last flight.", "after the flight");
            require(Case(profile: panel with { DiagnosticOverlayKey = "joy:044F:0402:5" }) is not null, "a joystick button");
            require(Case(profile: panel with { DiagnosticOverlayKey = "Off", DiagnosticOverlayAtStart = true }) is not null, "shown at start, without a key");
            require(LaunchNotice.For(flying with { HeadsetPanel = true, FrameGen = FrameGeneration.Nvidia }, true)?.Text.Contains(" Quad Views, DLSS 5, frame generation and the headset panel from this profile are not active ") == true, "with other parts");
            require(LaunchNotice.Parts(flying with { FrameGen = FrameGeneration.Nvidia, DiagnosticOverlayAtStart = true }).Any(p => p.Key == "panel") && !LaunchNotice.Parts(flying with { FrameGen = FrameGeneration.Nvidia }).Any(p => p.Key == "panel"), "with frame generation: when it was to show at start");
            Nothing(Case(profile: panel with { DiagnosticOverlayKey = "Off" }), "no key and not at start: Launch DCS would not load it either");
            Nothing(Case(profile: panel with { Desktop = true }), "monitor profile");
            Nothing(Case(profile: panel, log: "OpenXR: Available Layers: (1)\n2026-12-16 15:52:04.041 INFO    VISUALIZER (Main): OpenXR:   Name=XR_APILAYER_XRFrameBridge_diagnostic SpecVersion=1.0.0 LayerVersion=401"), "its layer is there: Launch DCS");
        });
        test("Launch notice: gone with the next Launch DCS; a start within its window (Steam restarting DCS) or a late launch line gives nothing", () =>
        {
            Nothing(Case(launches: [-0.2]), "Launch DCS"); Nothing(Case(launches: [0.5]), "its line right after the start");
            Nothing(Case(launches: [-3]), "Steam restarted DCS 3 minutes after Launch DCS"); Nothing(Case(launches: [4]), "the line held up by an administrator prompt");
            Nothing(Case(running: false, closedMinutes: 5, launches: [18]), "a new Launch DCS whose dcs.log is not there yet"); Nothing(Case(startedMinutes: -1), "just started: the line may still come");
        });
        test("Launch notice: DCS's launcher (--restarted) or updater starting DCS again after Launch DCS gives nothing", () =>
        {
            Nothing(Case(options: "--restarted", launches: [-12]), "Play pressed 12 minutes after Launch DCS"); Nothing(Case(options: "--restarted"), "restarted, no launch line");
            Nothing(Case(launches: [-40], updater: true, updated: -1), "Launch DCS, a 39-minute update, then DCS"); Nothing(Case(launches: [-40], updater: true), "an updater without its log");
            require(Case(launches: [-40], updater: true, updated: -90) is not null, "the updater last ran before that Launch DCS: another start");
            require(Case(launches: [-40]) is not null, "the Steam edition has no updater"); require(Case(launches: [-60 * 8], updater: true, updated: -1) is not null, "the launch was eight hours before");
            require(Case(updater: true, updated: -1) is not null, "never launched with Launch DCS");
        });
        test("Launch notice: the layers dcs.log lists decide over a missing launch line; another Quad Views that ran is told apart", () =>
        {
            string Layers(params string[] names) => $"OpenXR: Available Layers: ({names.Length})" + string.Concat(names.Select(n => $"\n2026-12-16 15:52:04.041 INFO    VISUALIZER (Main): [16:52:04.133][Info   ] OpenXR:   Name=XR_APILAYER_{n} SpecVersion=1.0.0 LayerVersion=1"));
            foreach (var ours in new[] { "CHEEKY_foveated_dlss", "XRFrameBridge_diagnostic", "DCSVR_pupil_shift" }) Nothing(Case(log: Layers("RIG_other", ours)), ours + " is only in Launch DCS's environment");
            const string quad = "MBUCCHIA_quad_views_foveated", on = "\n2026-12-16 15:52:04.047 INFO    VISUALIZER (Main): OpenXR: Enabled extension: XR_VARJO_quad_views";
            require(Case(log: Layers("OTHER_tool")) is { OtherQuadViews: false }, "another program's layer proves nothing");
            require(Case(log: Layers(quad) + on) is { OtherQuadViews: true } own && own.Keys.SequenceEqual(["quad", "dlss"]), "the pilot's own Quad Views ran, DLSS 5's layer did not");
            require(Case(log: Layers() + on) is { OtherQuadViews: true }, "Pimax's own Quad Views ran (GitHub #78)");
            Nothing(Case(log: Layers(quad), profile: flying with { NeuralRendering = false }), "only Quad Views in the profile and a layer of that name: the bundled one or the pilot's own");
            Nothing(Case(log: "OpenXR: Available Extensions: (17)"), "no layer list");
        });
        test("Launch notice: DCS already running when the app opens is judged by app.log's record; without one that reaches back, nothing", () =>
        {
            Nothing(Case(launches: [-0.1], prepare: state => File.Move(Path.Combine(state, "app.log"), Path.Combine(state, "app.log.old"))), "the launch line of the app before, rolled over");
            Nothing(Case(logFrom: null), "no app.log"); Nothing(Case(logFrom: 1), "app.log begins after DCS started"); Nothing(Case(appliedMinutes: 5), "the profile applied after DCS started");
            Nothing(Case(prepare: state =>
            {
                // The older log cannot be read: a launch line may be in it.
                var old = Path.Combine(state, "app.log.old"); File.WriteAllText(old, Line(now.AddDays(-3), "DCS Control started"));
                var info = new FileInfo(old); var security = info.GetAccessControl(); security.AddAccessRule(new FileSystemAccessRule(WindowsIdentity.GetCurrent().User!, FileSystemRights.ReadData, AccessControlType.Deny)); info.SetAccessControl(security);
            }), "an unreadable app.log.old");
            Nothing(Case(noLog: true), "no dcs.log"); Nothing(Case(options: null), "no command line in dcs.log");
        });
        test("Launch notice: another DCS install, another running DCS or a dedicated server gives nothing", () =>
        {
            Nothing(Case(exe: @"D:\Other\DCS World OpenBeta\bin\DCS.exe"), "another install wrote dcs.log"); Nothing(Case(exe: "DCS.exe"), "an executable without its folder");
            Nothing(Case(processOffset: 400), "the running DCS started later than this log"); Nothing(Case(processOffset: -4000), "or long before it"); Nothing(Case(processTime: false), "a running DCS that cannot be read");
            Nothing(Case(options: "--server --norender"), "dedicated server"); Nothing(Case(options: "-w DCS.server --norender"), "no render");
        });
    }
}
