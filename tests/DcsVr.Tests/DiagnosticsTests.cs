using System.Text;
using DcsVr.Core;

namespace DcsVr.Tests;

/// <summary>The diagnostic package and report: what they hold and what is removed from them.</summary>
static class DiagnosticsTests
{
    public static void Register()
    {
        Test("The diagnostic package collects DCS, component and headset logs as text, with the user and PC names removed", () =>
        {
            var saved = Path.Combine(root, "diag/Saved Games/DCS"); var bin = Path.Combine(root, "diag/game/bin");
            var options = Make("diag/Saved Games/DCS/Config/options.lua", "options = { graphics = { } }");
            Make("diag/Saved Games/DCS/Logs/dcs.log", "=== Log opened by " + Environment.UserName + " on " + Environment.MachineName + " at " + Environment.GetFolderPath(Environment.SpecialFolder.UserProfile) + "\\Saved Games, contact someone@example.com");
            Make("diag/Saved Games/DCS/Scripts/Hooks/DcsQvCull.lua", "-- hook");
            var exe = Make("diag/game/bin/DCS.exe", "fixture");
            Make("diag/game/bin/CheekyFoveatedDLSS/CheekyFoveatedDLSS-Standalone.log", "Cheeky log");
            Make("diag/game/bin/CheekyFoveatedDLSS/nvngx_dlssnr.dll", "binary");
            var managed = Path.Combine(root, "diag/managed/profiles/p1");
            Make("diag/managed/profiles/p1/ofxr/ofxr-bridge-flight-1.log", "ofxr");
            Make("diag/managed/profiles/p1/ofxr/ofxr-bridge-flight-1.prev.log", "ofxr earlier segment");
            Make("diag/managed/profiles/p1/ofxr/XR_APILAYER_x.dll", "binary");
            var local = Path.Combine(root, "diag/local");
            Make("diag/local/Pimax/runtime/pvr_srv_log_26-10-10-14-12-32.txt", "[26-11-21 12:10:04.942][ 2752][info][PSRV] build time:Nov  6 2026 20:19:38\n[26-11-21 12:10:04.942][ 2752][info][PSRV] version detail: id_0a61d106_20261106\n[26-11-21 12:10:39.040][ 9692][info][PSRV] added hid device:13476:64:0-Pimax Crystal Super\n" + new string('a', 10) + "rendering fps:(a:90.0,c:89.99)");
            Make("diag/Saved Games/DCS/Scripts/DcsQvCull/DcsQvCull.log", "16:24:12.223 payload: started\n16:30:01.100 hotkey: engine optimizations OFF\n16:30:01.101 hotkey: switch took 3.0 ms on the worker\n16:30:01.102 toggle: engine OFF; the 10 s before (engine ON): fps 61.0 (10 s)\n16:30:13.600 toggle: the 10 s after (engine OFF, 2 s settle): fps 44.0 (10 s) (fps -27.9%)\n");
            Make("diag/managed/profiles/p1/pupilshift/PupilShift.log", "10:00:00.000 settings: enabled=1\n16:31:00.000 hotkey: correction OFF\n");
            var headsetState = Path.Combine(root, "diag/state"); Directory.CreateDirectory(headsetState);
            var firstSeen = HeadsetRuntime.Read("2.0.5.376", @"C:\Program Files\Pimax\Runtime\PiOpenXR_64.json", Path.Combine(local, "Pimax/runtime"), headsetState);
            Require(firstSeen is { RuntimeBuild: "Nov 6 2026 20:19:38", RuntimeId: "id_0a61d106_20261106", Headset: "Pimax Crystal Super", OpenXrRuntime: "PiOpenXR_64.json", Changed: false } && firstSeen.Line.Contains("Pimax Play 2.0.5.376"), firstSeen.Line);
            HeadsetRuntime.RememberFlight(firstSeen with { PimaxPlay = "2.0.4.100", RuntimeBuild = "Oct 1 2026 10:00:00" }, headsetState);
            // Written like the app's other state (AtomicFile): one file, no temporary one left beside it.
            Require(Directory.GetFiles(headsetState).Length == 1 && !Directory.GetFiles(headsetState).Any(f => f.Contains(".tmp", StringComparison.OrdinalIgnoreCase)), "the headset record is written atomically: " + string.Join(", ", Directory.GetFiles(headsetState).Select(Path.GetFileName)));
            var headsetNow = HeadsetRuntime.Read("2.0.5.376", null, Path.Combine(local, "Pimax/runtime"), headsetState);
            Require(headsetNow.Changed && headsetNow.Line.Contains("CHANGED since the last flight (was Pimax Play 2.0.4.100, runtime built Oct 1 2026 10:00:00)"), headsetNow.Line);
            Require(!(headsetNow with { PreviousPimaxPlay = "2.0.5.376", PreviousRuntimeBuild = null }).Changed, "an unknown earlier build is no change");
            // The Quest 3 VD route: Pimax's server log (an earlier Pimax session) and Pimax Play's version are not this flight's.
            var onVd = HeadsetRuntime.Read("2.0.5.376", @"C:\Program Files\Virtual Desktop Streamer\OpenXR\virtualdesktop-openxr.json", Path.Combine(local, "Pimax/runtime"), headsetState, RuntimeKind.VirtualDesktop);
            Require(onVd is { PimaxPlay: null, RuntimeBuild: null, Headset: null, Changed: false } && !onVd.Line.Contains("Pimax"), "VD route: nothing of Pimax's read: " + onVd.Line);
            // regress-07: the first hid device the Pimax server adds can be another vendor's (a Razer headset, VID 5426): the
            // headset is the Pimax one (VID 13476), and none without one.
            const string razer = "[26-11-22 09:00:01.000][ 9692][info][PSRV] added hid device:5426:1316:0-Razer Freyja\n";
            Require(HeadsetRuntime.ParseServerLog(razer + "[26-11-22 09:00:01.100][ 9692][info][PSRV] added hid device:13476:64:0-Pimax Crystal Super\n").Headset == "Pimax Crystal Super",
                "headset: a non-Pimax hid device first -> the Pimax one is named");
            Require(HeadsetRuntime.ParseServerLog(razer).Headset is null, "headset: only a non-Pimax hid device -> no headset name");
            Make("diag/local/Pimax/runtime/pvr_srv_log_26-10-09-14-12-32.txt", "older");
            File.SetLastWriteTimeUtc(Path.Combine(local, "Pimax/runtime/pvr_srv_log_26-10-09-14-12-32.txt"), DateTime.UtcNow.AddDays(-1));
            var zip = Path.Combine(root, "diag/package.zip");
            var entries = Diagnostics.CreatePackage(new(null, managed, options, exe, RuntimeKind.Pimax, local, Path.Combine(root, "diag/roaming")), "{\"report\":1}", zip, headsetNow);
            using var archive = System.IO.Compression.ZipFile.OpenRead(zip);
            var names = archive.Entries.Select(e => e.FullName).ToHashSet();
            foreach (var name in new[] { "report.json", "dcs/Logs/dcs.log", "dcs/Config/options.lua", "dcs/Scripts/Hooks.txt", "dcs/bin/CheekyFoveatedDLSS/CheekyFoveatedDLSS-Standalone.log", "dcs/bin/modules.txt",
                "dcs-control/applied-profile/ofxr/ofxr-bridge-flight-1.log", "dcs-control/applied-profile/ofxr/ofxr-bridge-flight-1.prev.log", "pimax/runtime/pvr_srv_log_26-10-10-14-12-32.txt", "openxr.txt", "system.txt", "README.txt" })
                Require(names.Contains(name), "missing " + name);
            Require(!names.Any(n => n.EndsWith(".dll")) && !names.Contains("pimax/runtime/pvr_srv_log_26-10-09-14-12-32.txt"), "text only, newest runtime log");
            // The Quest 3 VD route: Pimax's logs on this PC come from other sessions, so none goes into the package.
            var vdZip = zip + ".vd.zip";
            Diagnostics.CreatePackage(new(null, managed, options, exe, RuntimeKind.VirtualDesktop, local, Path.Combine(root, "diag/roaming")), "{\"report\":1}", vdZip, headsetNow);
            using (var vdArchive = System.IO.Compression.ZipFile.OpenRead(vdZip))
                Require(!vdArchive.Entries.Any(e => e.FullName.StartsWith("pimax/", StringComparison.OrdinalIgnoreCase)) && vdArchive.Entries.Any(e => e.FullName == "dcs/Logs/dcs.log"), "VD route: no Pimax logs, the rest as on Pimax");
            // The headset was changed on the page after the flight: the logs of the one that flew go in too.
            var steamVr = Make("diag/steam/config/steamvr.vrsettings", "{ }"); Make("diag/steam/logs/vrserver.txt", "server");
            string[] Taken(string file, RuntimeKind page, bool steamHeadset, VrProfile? flown)
            {
                Diagnostics.CreatePackage(new(null, managed, options, exe, page, local, Path.Combine(root, "diag/roaming"), steamVr, SteamVrHeadset: steamHeadset, Applied: flown), "{}", zip + file, headsetNow);
                using var made = System.IO.Compression.ZipFile.OpenRead(zip + file);
                return [.. new[] { "pimax/", "steamvr/" }.Where(folder => made.Entries.Any(e => e.FullName.StartsWith(folder, StringComparison.Ordinal)))];
            }
            Require(Taken(".a.zip", RuntimeKind.Pimax, false, new VrProfile { Runtime = RuntimeKind.SboysSteamVr, SteamVrHeadset = true }).SequenceEqual(["pimax/", "steamvr/"]), "flew on SteamVR, the page is on Pimax again");
            Require(Taken(".b.zip", RuntimeKind.VirtualDesktop, false, new VrProfile()).SequenceEqual(["pimax/"]), "flew on Pimax, the page is on a Quest");
            Require(Taken(".c.zip", RuntimeKind.SboysSteamVr, true, null).SequenceEqual(["steamvr/"]) && Taken(".d.zip", RuntimeKind.Pimax, false, new VrProfile()).SequenceEqual(["pimax/"]), "the same headset: as before");
            string Read(string name) { using var reader = new StreamReader(archive.GetEntry(name)!.Open()); return reader.ReadToEnd(); }
            var summary = Read("summary.txt");
            Require(summary.Contains("CHANGED since the last flight") && summary.Contains("[DcsQvCull.log] 16:30:01.100 hotkey: engine optimizations OFF") && summary.Contains("(fps -27.9%)")
                && summary.Contains("[PupilShift.log] 16:31:00.000 hotkey: correction OFF") && !summary.Contains("switch took") && !summary.Contains("payload: started"), summary);
            var log = Read("dcs/Logs/dcs.log");
            Require(log.Contains("<user>") && log.Contains("<pc>") && log.Contains("<e-mail>") && !log.Contains(Environment.UserName, StringComparison.OrdinalIgnoreCase) && !log.Contains("someone@example.com"), log);
            Require(!Read("README.txt").Contains(Environment.UserName, StringComparison.OrdinalIgnoreCase) && entries.Count == archive.Entries.Count);
            // Every spelling of the profile folder, a profile folder named differently from the user, short and non-ASCII
            // names, and what Pimax's service logs carry.
            var redact = Diagnostics.Redactor("Nicolò", @"C:\Users\Al", "RIG-01");
            var text = redact(@"C:\Users\Al\Saved Games | C:\\Users\\Al\\x | C:/Users/Al/y | ""C:\\Users\\Al"" | pilot Nicolò and Nicol\u00F2 on RIG-01 | Algebra stays"
                + "\n[RequestReportSn]   token: ECT:[[[AAAABBBBCCCCDDDDEE]]] | SetAccountInfo: userId=12345, isValid=1 | Pimax Crystal Super, serial number: X999TEST000000000001 | Serial:X999TEST000000000001 | map X999TEST000000000001platMap");
            Require(!text.Contains(@"Users\Al") && !text.Contains(@"Users\\Al") && !text.Contains("Users/Al") && !text.Contains("Nicol") && !text.Contains("RIG-01") && text.Contains("Algebra stays"), text);
            Require(!text.Contains("AAAABBBBCC") && !text.Contains("12345") && !text.Contains("X999TEST") && text.Contains("token: <token>") && text.Contains("userId=<id>") && text.Contains("serial number: <serial>"), text);
            // Steam IDs, as Steam's API prints them into DCS's output; other long numbers stay.
            // (Built from parts: scripts/check-personal-data.ps1 refuses a Steam ID in the sources.)
            var steamId = "7656119" + "8000000001";
            var steam = redact($"SteamInternal_SetMinidumpSteamID:  Caching Steam ID:  {steamId} [API loaded no] | [U:1:39734273] | frame {steamId}2 | 1234567890123456");
            Require(!steam.Contains(steamId + " ") && !steam.Contains("39734273") && steam.Contains("Steam ID:  <steam id> [API") && steam.Contains("[U:1:<id>]") && steam.Contains(steamId + "2") && steam.Contains("1234567890123456"), steam);
            // A placeholder or short "serial" is removed at its label only, never from every number in every file; a real one
            // is removed where it stands as a token, not inside a longer number.
            var serials = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
            var learnt = Diagnostics.Redactor("pilot", @"C:\Users\pilot", "RIG-01", serials);
            var placeholder = learnt("serial: 000000 | sn=1234567 | frame 1000000 took 12345678 us | build 2.9.31.1234567");
            Require(serials.Count == 0 && placeholder.Contains("serial: <serial>") && placeholder.Contains("sn=<serial>") && placeholder.Contains("frame 1000000 took 12345678 us") && placeholder.Contains("2.9.31.1234567"), placeholder);
            var real = learnt("serial: 20230417 | seen 20230417 | id 920230417 | 202304170 | map 20230417platMap");
            Require(serials.SetEquals(["20230417"]) && real == "serial: <serial> | seen <serial> | id 920230417 | 202304170 | map <serial>platMap", real);
            // A serial that starts or ends with a letter is removed also where it touches a word; words and longer numbers stay.
            var glued = learnt("serial: PSX7TEST0042A | devPSX7TEST0042A | PSX7TEST0042Aplatmap | 9PSX7TEST0042A | Testing stays | test0042 stays");
            Require(glued == "serial: <serial> | dev<serial> | <serial>platmap | 9<serial> | Testing stays | test0042 stays", glued);
            // A Pimax log of today: an empty label at a line's end, a date after a label, a real serial. Only the serial is learnt;
            // today's date stays everywhere (the overnight package of 2026-11-29 had it as <serial> in every file).
            var today = DateTime.Now.ToString("yyyy-MM-dd", System.Globalization.CultureInfo.InvariantCulture);
            var dated = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
            var pimaxLog = $"[{today} 03:04:38.120][info][PSRV] Light SN:\n{today} 03:04:38 [info] Optical Engine SN: \n{today}-03 next\nsn: {today}\n[{today} 03:04:39.001][info][PSRV] serial_number:PSX7TEST0042A\n";
            Diagnostics.LearnSerials(pimaxLog, dated);
            Require(dated.SetEquals(["PSX7TEST0042A"]), "only the real serial is learnt: " + string.Join(", ", dated));
            var datedRedactor = Diagnostics.Redactor("pilot", @"C:\Users\pilot", "RIG-01", dated);
            var redactedLog = datedRedactor(pimaxLog);
            var summaryLine = datedRedactor($"DCS started {today} 03:42, last Launch DCS 2026-11-27 18:47; Date: {today}T03:43:32");
            Require(!redactedLog.Contains("PSX7TEST0042A") && redactedLog.Contains("serial_number:<serial>") && redactedLog.Split(today).Length == 6 && redactedLog.Contains("sn: " + today), redactedLog);
            Require(summaryLine == $"DCS started {today} 03:42, last Launch DCS 2026-11-27 18:47; Date: {today}T03:43:32", summaryLine);
        });
        Test("The diagnostic package adds crash reports, WER reports, Windows events, running tools, OpenXR manifests and XR_ variables, redacted", () =>
        {
            var profile = Environment.GetFolderPath(Environment.SpecialFolder.UserProfile);
            var options = Make("diag-crash/Saved Games/DCS/Config/options.lua", "options = { }");
            var logs = Path.Combine(root, "diag-crash/Saved Games/DCS/Logs");
            Make("diag-crash/Saved Games/DCS/Logs/dcs.log", "=== Log opened by " + Environment.UserName);
            for (var i = 1; i <= 4; i++)
            {
                var crash = Make($"diag-crash/Saved Games/DCS/Logs/dcs.2026112{i}-101010.crash", $"# crash {i}\nExceptionCode: C0000005 at {profile}\\Saved Games\\DCS\\bin\\x.dll\nedCore.dll +0x1234\n");
                File.SetLastWriteTimeUtc(crash, DateTime.UtcNow.AddHours(-10 + i));
            }
            Make("diag-crash/Saved Games/DCS/Logs/dcs.20261124-101010.dmp", new string('M', 2048));
            Make("diag-crash/Saved Games/DCS/Logs/dcs.log-20261124-101010.zip", "PK");
            var exe = Make("diag-crash/game/bin/DCS.exe", "fixture");
            var local = Path.Combine(root, "diag-crash/local");
            var wer = Path.Combine(local, "Microsoft/Windows/WER/ReportArchive/AppCrash_DCS.exe_0123abcd_cab_01/Report.wer");
            Directory.CreateDirectory(Path.GetDirectoryName(wer)!);
            File.WriteAllText(wer, "Version=1\r\nEventType=APPCRASH\r\nSig[0].Value=DCS.exe\r\nAppPath=" + profile + "\\Games\\DCS\\bin\\DCS.exe\r\n", Encoding.Unicode);
            var otherWer = Path.Combine(local, "Microsoft/Windows/WER/ReportArchive/AppCrash_other.exe_0123_cab_02/Report.wer");
            Directory.CreateDirectory(Path.GetDirectoryName(otherWer)!); File.WriteAllText(otherWer, "other program", Encoding.Unicode);
            Make("diag-crash/local/Temp/DcsControl-Setup.log", "setup into " + profile + "\\AppData\\Local\\Programs\\DcsControl");
            Make("diag-crash/local/Temp/DcsControl-Uninstall.log", "uninstalled");
            var state = Path.Combine(root, "diag-crash/state");
            Make("diag-crash/state/app.log.old", "2026-11-28 10:00:00.000 0.7.2-preview earlier session of " + Environment.UserName);
            Make("diag-crash/state/app.log", "2026-11-29 10:00:00.000 0.7.2-preview DCS launch: Pimax");
            var layerManifest = Make("diag-crash/layers/XR_APILAYER_test.json", "{ \"file_format_version\": \"1.0.0\", \"api_layer\": { \"name\": \"XR_APILAYER_TEST_toolkit\", \"library_path\": \".\\\\toolkit.dll\", \"api_version\": \"1.0\", \"implementation_version\": \"7\", \"disable_environment\": \"DISABLE_TEST_TOOLKIT\" } }");
            Make("diag-crash/layers/toolkit.dll", "binary");
            // wevtutil /f:RenderedXml: the System and EventData fields are the same in every Windows language; the message is in
            // the PC's (here German for the DCS crash, none at all for one report, as /f:xml writes them).
            const string ns = "xmlns='http://schemas.microsoft.com/win/2004/08/events/event'";
            string Event(string provider, int id, string time, string data, string? message = null, string channel = "Application") =>
                $"<Event {ns}><System><Provider Name='{provider}'/><EventID Qualifiers='0'>{id}</EventID><Level>2</Level><TimeCreated SystemTime='{time}'/><Channel>{channel}</Channel><Computer>SOMEPC</Computer><Security UserID='S-1-5-21-1111111111-2222222222-3333333333-1001'/></System>"
                + $"<EventData>{data}</EventData>" + (message is null ? "" : $"<RenderingInfo Culture='de-DE'><Message>{message}</Message><Level>Fehler</Level><Provider>{provider}</Provider></RenderingInfo>") + "</Event>\r\n";
            var systemEvents = Event("nvlddmkm", 153, "2026-11-28T20:00:00.0000000Z", "<Data>\\Device\\Video3</Data><Data>Error occurred on GPUID: 100</Data>", channel: "System")
                + Event("Display", 4101, "2026-11-28T19:00:00.0000000Z", "<Data>nvlddmkm</Data><Data></Data>", "Der Anzeigetreiber nvlddmkm reagiert nicht mehr und wurde wiederhergestellt.", "System");
            var applicationEvents = Event("Application Error", 1000, "2026-11-28T18:00:00.0000000Z", "<Data>DCS.exe</Data><Data>2.9.32.30490</Data><Data>6720a0b2</Data><Data>edCore.dll</Data><Data>2.9.32.30490</Data><Data>c0000005</Data><Data>" + profile + "\\Games\\DCS\\bin\\DCS.exe</Data><Data>S-1-5-21-1111111111-2222222222-3333333333-1001</Data>",
                    "Name der fehlerhaften Anwendung: DCS.exe, Version: 2.9.32.30490\nName des fehlerhaften Moduls: edCore.dll")
                + Event("Application Error", 1000, "2026-11-28T17:00:00.0000000Z", "<Data>test_main.exe</Data><Data>1.0</Data>", "Name der fehlerhaften Anwendung: test_main.exe")
                + Event("Windows Error Reporting", 1001, "2026-11-28T16:00:00.0000000Z", "<Data>LKD_0x141_Tdr:6_IMAGE_nvlddmkm.sys</Data><Data>0</Data><Data>LiveKernelEvent</Data><Data>Nicht verfügbar</Data><Data>0</Data><Data>141</Data><Data>ffff</Data>")
                + Event("Windows Error Reporting", 1001, "2026-11-28T15:00:00.0000000Z", "<Data>1234</Data><Data>5</Data><Data>StoreAgentScanForUpdatesFailure0</Data><Data>Nicht verfügbar</Data><Data>0</Data><Data>141</Data>", "Ereignisname: StoreAgentScanForUpdatesFailure0");
            var queries = new List<string>();
            var (eventQuery, processNames, layers, environment) = (Diagnostics.EventQuery, Diagnostics.ProcessNames, Diagnostics.RegisteredLayers, Diagnostics.XrEnvironment);
            try
            {
                Diagnostics.EventQuery = (log, query) => { queries.Add(log + " " + query); return log == "System" ? systemEvents : applicationEvents; };
                Diagnostics.ProcessNames = () => ["explorer", "OpenKneeboardApp", "obs64", "SR-ClientRadio", "svchost"];
                Diagnostics.RegisteredLayers = () => [("HKLM", "Implicit", layerManifest, true), ("HKCU", "Implicit", Path.Combine(root, "diag-crash/layers/gone.json"), false)];
                Diagnostics.XrEnvironment = () => [("user", "XR_RUNTIME_JSON", profile + "\\runtime.json"), ("system", "XR_ENABLE_API_LAYERS", "XR_APILAYER_x")];
                var zip = Path.Combine(root, "diag-crash/package.zip");
                var entries = Diagnostics.CreatePackage(new(state, null, options, exe, RuntimeKind.Pimax, local, Path.Combine(root, "diag-crash/roaming")), "{}", zip, null, "   Part  Configured  Ran\n!! Quad Views  bundled  bypassed\n");
                using var archive = System.IO.Compression.ZipFile.OpenRead(zip);
                string Read(string name) { using var reader = new StreamReader((archive.GetEntry(name) ?? throw new Exception("missing " + name + ": " + string.Join(", ", archive.Entries.Select(e => e.FullName)))).Open()); return reader.ReadToEnd(); }
                var names = archive.Entries.Select(e => e.FullName).ToList();
                // The newest 3 crash reports, as text and redacted; minidumps and zipped crash logs only listed.
                Require(names.Contains("dcs/Logs/dcs.20261124-101010.crash") && names.Contains("dcs/Logs/dcs.20261122-101010.crash") && !names.Contains("dcs/Logs/dcs.20261121-101010.crash"), "newest 3 .crash: " + string.Join(", ", names));
                Require(Read("dcs/Logs/dcs.20261124-101010.crash").Contains(@"C:\Users\<user>\Saved Games") && !Read("dcs/Logs/dcs.20261124-101010.crash").Contains(profile, StringComparison.OrdinalIgnoreCase), "crash text redacted");
                var listed = Read("dcs/Logs/crash-files.txt");
                Require(listed.Contains("dcs.20261124-101010.dmp  2,048 bytes") && listed.Contains("dcs.log-20261124-101010.zip") && !names.Any(n => n.EndsWith(".dmp", StringComparison.Ordinal) || n.EndsWith(".zip", StringComparison.Ordinal)), listed);
                // Windows Error Reporting: DCS.exe's reports only (UTF-16), redacted.
                var report = Read("windows/wer/ReportArchive/AppCrash_DCS.exe_0123abcd_cab_01/Report.wer");
                Require(report.Contains("Sig[0].Value=DCS.exe") && report.Contains(@"C:\Users\<user>\Games") && !names.Any(n => n.Contains("other.exe", StringComparison.Ordinal)), report);
                // Windows events: driver resets and DCS's crashes, chosen by the fields every Windows language shares (a German PC
                // here); never another program's, never the user, SID or PC.
                var events = Read("windows/events.txt");
                Require(queries.Count == 2 && queries.All(q => q.Contains("timediff(@SystemTime) <= 604800000", StringComparison.Ordinal)) && queries[0].Contains("nvlddmkm", StringComparison.Ordinal) && queries[0].Contains("amdkmdag", StringComparison.Ordinal) && queries[0].Contains("'Display'", StringComparison.Ordinal), string.Join(" | ", queries));
                Require(events.Contains("Error occurred on GPUID") && events.Contains("Event ID: 4101") && events.Contains("Data 1: DCS.exe") && events.Contains("Data 4: edCore.dll") && events.Contains("Name der fehlerhaften Anwendung: DCS.exe") && events.Contains("Data 8: <sid>") && events.Contains("LiveKernelEvent")
                    && !events.Contains("test_main.exe") && !events.Contains("StoreAgent") && !events.Contains("S-1-5-21") && !events.Contains("SOMEPC") && !events.Contains("User Name") && !events.Contains(profile, StringComparison.OrdinalIgnoreCase), events);
                // Programs: names only, the known ones.
                var tools = Read("windows/tools.txt");
                Require(tools.Contains("OpenKneeboard (OpenKneeboardApp.exe)") && tools.Contains("OBS Studio (obs64.exe)") && tools.Contains("SRS (SimpleRadio) (SR-ClientRadio.exe)") && !tools.Contains("svchost") && !tools.Contains("explorer.exe"), tools);
                // OpenXR: the manifests' contents and the XR_* variables.
                var openxr = Read("openxr.txt");
                Require(openxr.Contains("HKLM Implicit enabled: XR_APILAYER_TEST_toolkit version 7 (API 1.0)") && openxr.Contains("disable_environment DISABLE_TEST_TOOLKIT") && openxr.Contains(Path.GetFullPath(Path.Combine(root, "diag-crash", "layers", "toolkit.dll")).Replace(profile, @"C:\Users\<user>", StringComparison.OrdinalIgnoreCase))
                    && openxr.Contains("HKCU Implicit disabled: (no name)") && openxr.Contains("problem: file missing") && openxr.Contains(@"user: XR_RUNTIME_JSON=C:\Users\<user>\runtime.json") && openxr.Contains("system: XR_ENABLE_API_LAYERS=XR_APILAYER_x"), openxr);
                // The setup's and uninstaller's logs, the app's older log; the configured-vs-ran table in summary.txt.
                Require(Read("temp/DcsControl-Setup.log").Contains(@"C:\Users\<user>\AppData") && names.Contains("temp/DcsControl-Uninstall.log") && !Read("dcs-control/app.log.old").Contains(Environment.UserName, StringComparison.OrdinalIgnoreCase), "setup logs and app.log.old");
                Require(Read("summary.txt").Contains("Configured vs ran") && Read("summary.txt").Contains("!! Quad Views  bundled  bypassed"), Read("summary.txt"));
                // The key logs go in before anything else of DCS or DCS Control.
                int At(string name) => entries.ToList().FindIndex(e => e.Name == name);
                Require(At("dcs/Logs/dcs.log") > 0 && At("dcs-control/app.log") > At("dcs/Logs/dcs.log") && At("dcs-control/app.log") < At("dcs/Logs/dcs.20261124-101010.crash") && At("dcs/Logs/dcs.20261124-101010.crash") < At("dcs/Config/options.lua")
                    && At("dcs/Config/options.lua") < At("dcs-control/app.log.old"), string.Join(", ", entries.Select(e => e.Name)));
                Require(Diagnostics.FilterEvents("Application", null).Count == 0 && Diagnostics.FilterEvents("System", systemEvents, 1).Count == 1, "no events, and the cap");
                string Wer(string p1) => Event("Windows Error Reporting", 1001, "2026-11-28T16:00:00Z", "<Data>b</Data><Data>0</Data><Data>LiveKernelEvent</Data><Data>x</Data><Data>0</Data><Data>" + p1 + "</Data>");
                Require(Diagnostics.FilterEvents("Application", Wer("117")).Count == 1 && Diagnostics.FilterEvents("Application", Wer("1a8")).Count == 0 && Diagnostics.FilterEvents("Application", applicationEvents + "<Event broken").Count == 2, "P1 117 kept, 1a8 not; a cut-off tail ends the list");
            }
            finally { (Diagnostics.EventQuery, Diagnostics.ProcessNames, Diagnostics.RegisteredLayers, Diagnostics.XrEnvironment) = (eventQuery, processNames, layers, environment); }
        });
        // GitHub #75: a head tracker that runs as administrator beside a DCS that never does (Launch DCS) was not to be seen in a package.
        Test("The package's list of running tools says which run as administrator, by name only, and that Launch DCS never starts DCS so", () =>
        {
            var (names, elevated) = (Diagnostics.ProcessNames, Diagnostics.RunsElevated);
            try
            {
                Diagnostics.ProcessNames = () => ["TrackIR5", "opentrack", "OpenKneeboardApp", "svchost"];
                Diagnostics.RunsElevated = name => name switch { "TrackIR5" => true, "opentrack" => false, "svchost" => throw new Exception("only the known tools are asked"), _ => null };
                var text = Diagnostics.ToolsText();
                Require(text.Contains("  TrackIR (TrackIR5.exe), as administrator\n") && text.Contains("  opentrack (opentrack.exe)\n") && text.Contains("  OpenKneeboard (OpenKneeboardApp.exe), rights not readable\n") && !text.Contains("svchost"), text);
                Require(text.Contains("Launch DCS always starts DCS without administrator rights."), text);
                Diagnostics.ProcessNames = () => ["DCS", "TrackIR5"]; Diagnostics.RunsElevated = _ => true;
                Require(Diagnostics.ToolsText().Contains("  DCS (DCS.exe), as administrator\n"), "a running DCS is listed with its rights");
            }
            finally { (Diagnostics.ProcessNames, Diagnostics.RunsElevated) = (names, elevated); }
            // The real reading: this test runs as the signed-in user or as administrator, and says which; a name nobody runs is unknown.
            var self = System.Diagnostics.Process.GetCurrentProcess().ProcessName;
            Require(Diagnostics.ReadElevated(self) == Environment.IsPrivilegedProcess && Diagnostics.ReadElevated("no-such-program-" + Guid.NewGuid().ToString("N")) is null, "Windows' own answer");
        });
        Test("The diagnostic package removes the user's SID from the ProgramData layer folder in every kind of file it collects", () =>
        {
            const string sid = "S-1-5-21-1111111111-2222222222-3333333333-1001";
            var layers = Path.Combine(root, "diag-sid", "ProgramData", LayerLocation.ProgramDataPrefix + sid);
            var managed = Path.Combine(layers, "profiles", "sid-test");
            var line = "OpenXR layers for DCS are in " + layers + "; layer " + Path.Combine(managed, "pupilshift", "XR_APILAYER_DCSVR_pupil_shift.dll");
            var json = System.Text.Json.JsonSerializer.Serialize(line);
            var options = Make("diag-sid/Saved Games/DCS/Config/options.lua", "options = { } -- " + line);
            // One file of each kind the package collects: key logs, crash, DCS, DCS Control, applied profile, components, headset.
            var files = new Dictionary<string, string>
            {
                ["dcs/Logs/dcs.log"] = Make("diag-sid/Saved Games/DCS/Logs/dcs.log", "XR_API_LAYER_PATH=" + line),
                ["dcs/Scripts/DcsQvCull/DcsQvCull.log"] = Make("diag-sid/Saved Games/DCS/Scripts/DcsQvCull/DcsQvCull.log", line),
                ["dcs/Logs/dcs.20261129-101010.crash"] = Make("diag-sid/Saved Games/DCS/Logs/dcs.20261129-101010.crash", "# crash\n" + line),
                ["dcs/Logs/dcs.log.old"] = Make("diag-sid/Saved Games/DCS/Logs/dcs.log.old", line),
                ["dcs/Config/options.lua"] = options,
                ["dcs-control/app.log"] = Make("diag-sid/state/app.log", "2026-11-29 10:00:00.000 0.7.3 " + line),
                ["dcs-control/originals/baseline.json"] = Make("diag-sid/state/originals/baseline.json", "{\"files\":[{\"path\":" + json + "}]}"),
                ["dcs-control/originals/originals.log"] = Make("diag-sid/state/originals/originals.log", line),
                ["temp/DcsControl-Setup.log"] = Make("diag-sid/local/Temp/DcsControl-Setup.log", line),
                ["dcs-control/applied-profile/pupilshift/PupilShift.log"] = Make("diag-sid/ProgramData/" + LayerLocation.ProgramDataPrefix + sid + "/profiles/sid-test/pupilshift/PupilShift.log", line),
                ["dcs-control/applied-profile/launch.json"] = Make("diag-sid/ProgramData/" + LayerLocation.ProgramDataPrefix + sid + "/profiles/sid-test/launch.json", "{\"environment\":{\"XR_API_LAYER_PATH\":" + json + "}}"),
                ["dcs/bin/CheekyFoveatedDLSS-Loader.log"] = Make("diag-sid/game/bin/CheekyFoveatedDLSS-Loader.log", line),
                ["pimax/runtime/pvr_client_DCS_log.txt"] = Make("diag-sid/local/Pimax/runtime/pvr_client_DCS_log.txt", line),
                ["quad-views/Quad-Views-Foveated.log"] = Make("diag-sid/local/Quad-Views-Foveated/Quad-Views-Foveated.log", "Application: DCS World (DCS.exe)\n" + line),
            };
            var exe = Make("diag-sid/game/bin/DCS.exe", "fixture");
            var zip = Path.Combine(root, "diag-sid/package.zip");
            var entries = Diagnostics.CreatePackage(new(Path.Combine(root, "diag-sid/state"), managed, options, exe, RuntimeKind.Pimax, Path.Combine(root, "diag-sid/local"), Path.Combine(root, "diag-sid/roaming")),
                "{\"layers\":" + json + "}", zip, null, "   Part  Configured  Ran\n   Layers  " + layers + "  ran\n");
            using var archive = System.IO.Compression.ZipFile.OpenRead(zip);
            string Read(string name) { using var reader = new StreamReader((archive.GetEntry(name) ?? throw new Exception("missing " + name + ": " + string.Join(", ", archive.Entries.Select(e => e.FullName)))).Open()); return reader.ReadToEnd(); }
            foreach (var name in files.Keys.Concat(["report.json", "summary.txt", "README.txt"]))
            {
                var text = Read(name);
                Require(!text.Contains("1111111111-2222222222", StringComparison.Ordinal) && text.Contains(LayerLocation.ProgramDataPrefix + "<sid>", StringComparison.Ordinal), name + ": " + text);
            }
            Require(entries.All(e => !e.Source.Contains("1111111111", StringComparison.Ordinal) && !e.Name.Contains("1111111111", StringComparison.Ordinal)), "entry sources: " + string.Join(", ", entries.Select(e => e.Source)));
            // The diagnostic report (WriteReport) uses the same redactor.
            Require(Diagnostics.Redactor("pilot", @"C:\Users\pilot", "RIG-01")("folder " + layers) == "folder " + layers.Replace(sid, "<sid>"), "report redactor");
        });
        Test("Diagnostic package: the in-flight switches come from the layer log of the last start, also when it is PupilShift.<pid>.log", () =>
        {
            var older = Make("diag-pid/managed/profiles/p1/pupilshift/PupilShift.log", "16:31:00.000 hotkey: correction OFF\n"); File.SetLastWriteTimeUtc(older, DateTime.UtcNow.AddMinutes(-30));
            Make("diag-pid/managed/profiles/p1/pupilshift/PupilShift.4242.log", "17:02:00.000 hotkey: correction ON\n");
            var zip = Path.Combine(root, "diag-pid/package.zip");
            Diagnostics.CreatePackage(new(Path.Combine(root, "diag-pid/state"), Path.Combine(root, "diag-pid/managed/profiles/p1"), null, null, RuntimeKind.Pimax, Path.Combine(root, "diag-pid/local"), Path.Combine(root, "diag-pid/roaming")), "{}", zip);
            using var archive = System.IO.Compression.ZipFile.OpenRead(zip);
            using var reader = new StreamReader(archive.GetEntry("summary.txt")!.Open()); var summary = reader.ReadToEnd();
            Require(summary.Contains("[PupilShift.4242.log] 17:02:00.000 hotkey: correction ON") && !summary.Contains("16:31:00.000"), summary);
            Require(archive.Entries.Count(e => e.FullName == "dcs-control/applied-profile/pupilshift/PupilShift.4242.log") == 1, "once in the package");
        });
        Test("The diagnostic package keeps the key logs whatever the size of the others: each kind has its share, and only the newest 2 OFXR flight logs go in", () =>
        {
            var options = Make("diag-budget/Saved Games/DCS/Config/options.lua", "options = { }");
            Make("diag-budget/Saved Games/DCS/Logs/dcs.log", "dcs log");
            Make("diag-budget/Saved Games/DCS/Scripts/DcsQvCull/DcsQvCull.log", "module log");
            Make("diag-budget/Saved Games/DCS/Scripts/DcsQvCull/cpu-opt/DcsCpuOpt.log", "event=init version=0.7.2");
            var managed = Path.Combine(root, "diag-budget/managed/profiles/p1");
            Make("diag-budget/managed/profiles/p1/pupilshift/PupilShift.log", "pupil");
            Make("diag-budget/local/Quad-Views-Foveated/Quad-Views-Foveated.log", "Application: DCS World (DCS.exe)\nXR_APILAYER_MBUCCHIA_quad_views_foveated layer will be bypassed\n");
            for (var i = 1; i <= 4; i++)
            {
                var log = Make($"diag-budget/managed/profiles/p1/ofxr/ofxr-bridge-flight-2026112{i}-101010-pid{i}.log", new string('o', 4096));
                File.SetLastWriteTimeUtc(log, DateTime.UtcNow.AddHours(-10 + i));
            }
            for (var i = 0; i < 6; i++) File.SetLastWriteTimeUtc(Make($"diag-budget/managed/profiles/p1/settings-{i}.ini", new string('s', 4096)), DateTime.UtcNow.AddDays(-1));
            var budgets = Diagnostics.KindBudgets;
            try
            {
                // A small share for the applied profile: the files after it are listed, never the key logs.
                Diagnostics.KindBudgets = new Dictionary<string, long>(budgets) { ["profile"] = 10 * 1024 };
                var zip = Path.Combine(root, "diag-budget/package.zip");
                var entries = Diagnostics.CreatePackage(new(null, managed, options, null, RuntimeKind.Pimax, Path.Combine(root, "diag-budget/local"), Path.Combine(root, "diag-budget/roaming")), "{}", zip);
                using var archive = System.IO.Compression.ZipFile.OpenRead(zip);
                var names = archive.Entries.Select(e => e.FullName).ToHashSet();
                foreach (var key in new[] { "dcs/Logs/dcs.log", "dcs/Scripts/DcsQvCull/DcsQvCull.log", "dcs/Scripts/DcsQvCull/cpu-opt/DcsCpuOpt.log", "dcs-control/applied-profile/pupilshift/PupilShift.log", "quad-views/Quad-Views-Foveated.log" })
                    Require(names.Contains(key), "key log " + key + ": " + string.Join(", ", names));
                Require(!names.Contains("dcs-control/applied-profile/ofxr/ofxr-bridge-flight-20261121-101010-pid1.log") && !names.Contains("dcs-control/applied-profile/ofxr/ofxr-bridge-flight-20261122-101010-pid2.log")
                    && entries.Any(e => e.Name.StartsWith("dcs-control/applied-profile/ofxr/ofxr-bridge-flight-20261121-101010-pid1.log (left out: only the newest 2", StringComparison.Ordinal)), "older OFXR logs listed only: " + string.Join(", ", entries.Select(e => e.Name)));
                Require(names.Contains("dcs-control/applied-profile/ofxr/ofxr-bridge-flight-20261124-101010-pid4.log"), "the newest OFXR log goes in");
                Require(entries.Any(e => e.Name.Contains("(left out: profile share of the package is full)", StringComparison.Ordinal) && e.Bytes == 0) && names.Count(n => n.StartsWith("dcs-control/applied-profile/settings-", StringComparison.Ordinal)) < 6, "past its share, a kind's files are listed");
            }
            finally { Diagnostics.KindBudgets = budgets; }
            Require(Diagnostics.PackageStatus("p.zip", 40, 3 * 1048576).Contains("(40 files, 3.0 MB). Attach it to your report.") && Diagnostics.PackageStatus("p.zip", 40, 30L * 1000 * 1000).Contains("larger than the 25 MB GitHub accepts"), "the size in the status line, with GitHub's limit");
        });
        Test("The CLI's launch records its DCS launch line in app.log as the app does; the report hides HRTF set names", () =>
        {
            var state = Path.Combine(root, "cli-launch-record"); Directory.CreateDirectory(state);
            var service = new ControlService(Path.Combine(root, "cli-launch-record-dist"), state);
            var appLog = Path.Combine(state, "app.log");
            var start = DateTimeOffset.Now;
            service.RecordLaunch(true, new InventorySnapshot(), new VrProfile(), line => Diagnostics.AppendAppLog(appLog, line));
            Require(File.ReadAllText(appLog).TrimEnd().EndsWith("DCS launch: " + Diagnostics.LaunchIn2DNote, StringComparison.Ordinal) && Diagnostics.ReadLaunchEvidence(state, start) is { State: "launch-dcs", In2D: true }, File.ReadAllText(appLog));
            Require(Diagnostics.ParseLastLaunch([Diagnostics.AppLogLine("DCS launch: Pimax Play 2.0.5", start)], start) is { State: "launch-dcs", In2D: false }, "the shared line format");
            // The diagnostic report: the pilot's own set name goes, as in the package.
            new HrtfLibrary(state).Import(Make("cli-launch-record-in/mine.sofa", "fixture"), "Giulia", new FixtureHrtfConverter());
            var report = Diagnostics.ReportText("{\"binauralHrtf\": \"Giulia\"}", state);
            Require(!report.Contains("Giulia") && report.Contains("personal set"), report);
            // Without a state folder there is no library, but the patterns that name a set still run; a free word stays.
            Require(Diagnostics.ReportText("{\"binauralHrtf\": \"Giulia\"} Giulia said").EndsWith("{\"binauralHrtf\": \"personal set\"} Giulia said", StringComparison.Ordinal), Diagnostics.ReportText("{\"binauralHrtf\": \"Giulia\"} Giulia said"));
            // The set deleted (audit 2026-12-08 I1): no set of the pilot's own left, yet the profile and the check's message name it.
            var deleted = Path.Combine(root, "cli-launch-record-deleted"); Directory.CreateDirectory(deleted);
            var missingSet = Diagnostics.ReportText("{\"binauralHrtf\": \"Giulia\", \"issues\": [\"Your ear profile \\\"Giulia\\\" is missing\"]}", deleted);
            Require(!Diagnostics.HasPersonalSets(deleted, null) && !missingSet.Contains("Giulia") && missingSet.Contains("Your ear profile \\\"personal set\\\" is missing"), missingSet);
        });
        Test("Build identity: the commit is in the informational version, the package's record and its files are checked, the CPU optimizations' crate has the product version", () =>
        {
            Require(ProductInfo.CommitOf("0.7.2-preview+399c117aef7bc8c7f27cb98d6c4696c45727248e") == "399c117aef7bc8c7f27cb98d6c4696c45727248e" && ProductInfo.CommitOf("0.7.2-preview") is null && ProductInfo.CommitOf("0.7.2-preview+local") is null, "commit parse");
            Require(!ProductInfo.Version.Contains('+') && (ProductInfo.Commit is null ? ProductInfo.VersionAndCommit == ProductInfo.Version : ProductInfo.VersionAndCommit.StartsWith(ProductInfo.Version + " (", StringComparison.Ordinal)), ProductInfo.VersionAndCommit);
            Require(File.ReadAllText(Path.Combine(workspace, "Directory.Build.props")).Contains("<IncludeSourceRevisionInInformationalVersion>true</IncludeSourceRevisionInInformationalVersion>"), "the SDK stamps the commit");
            // The crate's version is the product's (GitHub #41), and the build script checks it instead of rewriting files.
            var prefix = ProductInfo.Version.Split('-')[0];
            var crate = File.ReadAllText(Path.Combine(workspace, "native/dcs-cpu-opt/Cargo.toml")); var lockFile = File.ReadAllText(Path.Combine(workspace, "native/dcs-cpu-opt/Cargo.lock"));
            Require(System.Text.RegularExpressions.Regex.IsMatch(crate, "name = \"dcs-cpu-opt\"\\r?\\nversion = \"" + System.Text.RegularExpressions.Regex.Escape(prefix) + "\"") && System.Text.RegularExpressions.Regex.IsMatch(lockFile, "name = \"dcs-cpu-opt\"\\r?\\nversion = \"" + System.Text.RegularExpressions.Regex.Escape(prefix) + "\""), "Cargo.toml and Cargo.lock carry " + prefix);
            var build = File.ReadAllText(Path.Combine(workspace, "scripts/build-dcs-cpu-opt.ps1"));
            Require(build.Contains("version.ps1") && build.Contains("$crateVersion -ne $productVersion -or $lockVersion -ne $productVersion") && build.IndexOf("throw \"native/dcs-cpu-opt is version", StringComparison.Ordinal) < build.IndexOf("cargo test", StringComparison.Ordinal), "checked before cargo runs");
            // The installed app's record (installation.json): its commit and every file checked, as app-verify does.
            var app = Path.Combine(root, "identity-app"); Directory.CreateDirectory(Path.Combine(app, "files"));
            File.WriteAllText(Path.Combine(app, "files/a.txt"), "payload");
            var manifest = new ReleaseManifest(1, "DcsControl", "0.7.2-preview", [new("files/a.txt", Hashing.FileSha256(Path.Combine(app, "files/a.txt")), 7), new(ApplicationInstaller.InstallCommand, "00", 1)], "0123abc");
            File.WriteAllText(Path.Combine(app, "installation.json"), JsonData.Serialize(manifest));
            Require(Diagnostics.ReadAppIdentity(app) is { Verify: "passed", Files: 1, ManifestCommit: "0123abc", ManifestVersion: "0.7.2-preview" } passed && passed.Version == ProductInfo.Version, "the installed files pass");
            File.WriteAllText(Path.Combine(app, "files/a.txt"), "changed");
            Require(Diagnostics.ReadAppIdentity(app) is { Verify: "failed" } failed && failed.Problems.SequenceEqual(["changed: files/a.txt"]), "a changed file fails");
            Require(Diagnostics.ReadAppIdentity(Path.Combine(root, "identity-none")) is { Verify: "not-checked", ManifestCommit: null } && Diagnostics.ReadAppIdentity(null).Verify == "not-checked", "a developer build has no record");
        });
        Test("The diagnostic package removes a headset serial everywhere, also where it is bare and was written before its label, and network addresses", () =>
        {
            // Pimax: the serial is labelled only in Pimax's logs, which the package writes last; DCS's log (written first) has it bare.
            var options = Make("diag-serial/Saved Games/DCS/Config/options.lua", "options = { }");
            Make("diag-serial/Saved Games/DCS/Logs/dcs.log", "INFO VR: headset PSX7TEST00042 found\nconnected to 203.0.113.7:443 from 192.168.1.23, adapter 0A-1B-2C-3D-4E-5F\nDCS 2.9.31.12345, nvngx 3.7.10.0, ip 127.0.0.1");
            var exe = Make("diag-serial/game/bin/DCS.exe", "fixture");
            var local = Path.Combine(root, "diag-serial/local");
            Make("diag-serial/local/Pimax/PiService/Log/PiService__1.log", "device info: serial number: PSX7TEST00042");
            var zip = Path.Combine(root, "diag-serial/package.zip");
            Diagnostics.CreatePackage(new(null, null, options, exe, RuntimeKind.Pimax, local, Path.Combine(root, "diag-serial/roaming")), "{}", zip);
            string Read(string file, string name) { using var archive = System.IO.Compression.ZipFile.OpenRead(file); using var reader = new StreamReader(archive.GetEntry(name)!.Open()); return reader.ReadToEnd(); }
            var log = Read(zip, "dcs/Logs/dcs.log");
            Require(!log.Contains("PSX7TEST") && log.Contains("headset <serial> found"), "bare serial before its label: " + log);
            Require(!log.Contains("203.0.113.7") && !log.Contains("192.168.1.23") && !log.Contains("0A-1B-2C") && log.Contains("<ip>:443") && log.Contains("<mac>"), "addresses: " + log);
            Require(log.Contains("2.9.31.12345") && log.Contains("3.7.10.0") && log.Contains("127.0.0.1"), "versions and loopback stay: " + log);
            Require(!Read(zip, "pimax/PiService/PiService__1.log").Contains("PSX7TEST"), "labelled serial");
            // Cheeky's crash log in DCS's %TEMP% and its rolled copy: start and last part only, redacted like the others.
            var profile = Environment.GetFolderPath(Environment.SpecialFolder.UserProfile);
            Make("diag-serial/local/Temp/CheekyFoveatedDLSS_crash.log", "header pid 1 exe " + profile + @"\DCS.exe headset PSX7TEST00042" + "\n"
                + string.Concat(Enumerable.Repeat("HOOKDBG first-chance 0xC0000005 at 0x7FF600001000\n", 40000)) + "last line\n");
            Make("diag-serial/local/Temp/CheekyFoveatedDLSS_crash.prev.log", "older storm\n");
            var withCrash = Path.Combine(root, "diag-serial/crash.zip");
            var crashEntries = Diagnostics.CreatePackage(new(null, null, options, exe, RuntimeKind.Pimax, local, Path.Combine(root, "diag-serial/roaming")), "{}", withCrash);
            var crash = Read(withCrash, "temp/CheekyFoveatedDLSS_crash.log");
            Require(crash.StartsWith("header pid 1") && crash.TrimEnd().EndsWith("last line") && crash.Contains("bytes left out by the diagnostic package") && crash.Length < 1200 * 1024
                && !crash.Contains(profile, StringComparison.OrdinalIgnoreCase) && !crash.Contains("PSX7TEST") && crashEntries.Single(e => e.Name == "temp/CheekyFoveatedDLSS_crash.log").Truncated, "crash log: " + crash[..200]);
            Require(Read(withCrash, "temp/CheekyFoveatedDLSS_crash.prev.log").Contains("older storm"), "the rolled crash log");
            // SteamVR (Sboys route): the active HMD and the serial property name it without a serial label.
            var steamSettings = Make("diag-serial/steam/config/steamvr.vrsettings", "{ }");
            Make("diag-serial/steam/logs/vrserver.txt", "Tue Nov 03 2026 10:00:00.000 - Active HMD set to lighthouse.LHR-9F00TEST\nProp_SerialNumber_String = 'TESTCTRL0071'\nActive HMD set to null.Null Serial Number");
            Make("diag-serial/steam/logs/vrcompositor.txt", "HMD LHR-9F00TEST ready, controller TESTCTRL0071, Null Serial Number");
            var steamZip = Path.Combine(root, "diag-serial/steam.zip");
            Diagnostics.CreatePackage(new(null, null, options, exe, RuntimeKind.SboysSteamVr, local, null, steamSettings), "{}", steamZip);
            var compositor = Read(steamZip, "steamvr/logs/vrcompositor.txt");
            Require(!compositor.Contains("9F00TEST") && !compositor.Contains("TESTCTRL") && compositor.Contains("Null Serial Number"), "SteamVR serials without a serial label: " + compositor);
            Require(!Read(steamZip, "dcs/Logs/dcs.log").Contains("PSX7TEST"), "the Pimax log is read on the Sboys route too");
            // Address forms and look-alikes, one by one.
            var redact = Diagnostics.Redactor("Pilot", @"C:\Users\Pilot", "RIG-01");
            var text = redact("host=10.0.0.5 | \"address\": \"100.70.1.2\" | mac: 0a1b2c3d4e5f | aa:bb:cc:dd:ee:ff | version 10.1.2.3 | 1.2.3.4.5 | 10.0.26100.1 | 0.0.0.0 | seen 4.0.1.2 in a list | sl.common.dll 4.0.1.2");
            Require(!text.Contains("10.0.0.5") && !text.Contains("100.70.1.2") && !text.Contains("0a1b2c3d4e5f") && !text.Contains("aa:bb") && text.Contains("mac: <mac>"), text);
            Require(text.Contains("version 10.1.2.3") && text.Contains("1.2.3.4.5") && text.Contains("10.0.26100.1") && text.Contains("0.0.0.0") && text.Contains("sl.common.dll 4.0.1.2") && text.Contains("seen <ip> in a list"), text);
        });
        Test("The diagnostic package removes IPv6 and public IPv4 addresses, lighthouse serials, the user name next to _ and digits or in an address, and names in entry names", () =>
        {
            var redact = Diagnostics.Redactor("Mario Rossi", @"C:\Users\Mario Rossi", "RIG-01");
            // IPv6: a public address, a link-local one with its adapter number, a short form and an IPv4-mapped one. Loopback,
            // the empty address, times of day, C++ names and short byte runs stay.
            var v6 = redact("Tue Dec 08 2026 21:14:03.482 - [Info] - Connection from 2a02:8108:4c40:1f00:6d3a:91ff:fe2b:7c15 port 27015\n"
                + "2026-12-08 21:14:03.511 INFO    NET (Main): bound [fe80::1c2d:3e4f:5a6b:7c8d%12]:10308, gateway 2001:db8::1, mapped ::ffff:203.0.113.7\n"
                + "2026-12-08 21:14:04.000 INFO    loopback ::1 and [::]:8088 stay; ed::add(), std::map and 10:00:00 too; bytes 00:11:22");
            Require(!v6.Contains("2a02") && !v6.Contains("fe80") && !v6.Contains("2001:db8") && !v6.Contains("203.0.113.7") && !v6.Contains("ffff"), "IPv6: " + v6);
            Require(v6.Contains("Connection from <ip> port 27015") && v6.Contains("bound [<ip>]:10308, gateway <ip>, mapped <ip>\n"), "IPv6 markers: " + v6);
            Require(v6.Contains("21:14:03.482") && v6.Contains("loopback ::1 and [::]:8088 stay; ed::add(), std::map and 10:00:00 too; bytes 00:11:22"), "IPv6 look-alikes stay: " + v6);
            // IPv4: public addresses without a label or a port, in a sentence and in a list; file versions stay.
            var v4 = redact("2026-12-08 21:14:05.120 INFO    NET (Main): server at 198.51.100.34 accepted, my address 203.0.113.117, relay 198.51.100.44; peers: 203.0.113.211, 192.168.1.23\n"
                + "nvngx_dlss.dll\t3.7.10.0\t51,542,528 bytes\tNVIDIA Corporation\n"
                + "Faulting module name: nvwgf2umx.dll, version: 32.0.15.6094, OpenXR runtime 1.0.34.0, driver 31.0.101.2, loopback 127.0.0.1\n"
                + "Quad-Views-Foveated 1.1.6.0 loaded; connect to 198.51.100.0; peers: 203.0.113.211, 81.2.4.0; lan 10.20.30.0/24; endpoint 81.2.5.0");
            Require(!v4.Contains("198.51.100.") && !v4.Contains("203.0.113.") && !v4.Contains("192.168.1.23") && v4.Contains("server at <ip> accepted, my address <ip>, relay <ip>; peers: <ip>, <ip>\n"), "IPv4: " + v4);
            Require(v4.Contains("nvngx_dlss.dll\t3.7.10.0\t") && v4.Contains("32.0.15.6094") && v4.Contains("runtime 1.0.34.0") && v4.Contains("driver 31.0.101.2") && v4.Contains("127.0.0.1") && v4.Contains("Quad-Views-Foveated 1.1.6.0 loaded; connect to <ip>; peers: <ip>, <ip>; lan <ip>/24; endpoint <ip>"), "versions and loopback stay: " + v4);
            // SteamVR's lighthouse devices: bare in vrserver.txt, inside a key name in steamvr.vrsettings, and where another
            // file names one of them in lower case.
            var serials = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
            const string vrserver = "Tue Dec 08 2026 21:10:11.201 - [Info] - lighthouse: Attached tracking base LHB-4F2A91C7\nTue Dec 08 2026 21:10:12.044 - [Info] - Device LHR-8C5D03E1 (vive_controller) activated\n";
            Diagnostics.LearnSerials(vrserver, serials);
            Require(serials.SetEquals(["LHB-4F2A91C7", "LHR-8C5D03E1"]), "learnt: " + string.Join(", ", serials));
            var steam = Diagnostics.Redactor("Mario Rossi", @"C:\Users\Mario Rossi", "RIG-01", serials)(vrserver
                + "   \"/devices/htc/vive_trackerLHR-1A2B3C4D\" : \"TrackerRole_Waist\",\n   \"/devices/lighthouse/lhr-8c5d03e1\" : \"TrackerRole_Chest\"\nLHR is a prefix, LHB-12 is not a serial");
            Require(!steam.Contains("4F2A91C7") && !steam.Contains("8C5D03E1", StringComparison.OrdinalIgnoreCase) && !steam.Contains("1A2B3C4D"), "lighthouse serials: " + steam);
            Require(steam.Contains("tracking base <serial>\n") && steam.Contains("Device <serial> (vive_controller)") && steam.Contains("vive_tracker<serial>\"") && steam.Contains("/devices/lighthouse/<serial>\"") && steam.Contains("LHR is a prefix, LHB-12 is not a serial"), "lighthouse markers: " + steam);
            // The user name in an address (file:///, + for the space) and beside the profile folder's other spellings.
            var encoded = redact(@"loading file:///C:/Users/Mario%20Rossi/Saved%20Games/DCS/Logs/dcs.log | q=Mario+Rossi&x=1 | C:\Users\Mario Rossi\Saved Games | mario%20rossi");
            Require(!encoded.Contains("Mario", StringComparison.OrdinalIgnoreCase) && !encoded.Contains("Rossi", StringComparison.OrdinalIgnoreCase) && encoded.Contains("file:///C:/Users/<user>/Saved%20Games/DCS/Logs/dcs.log") && encoded.Contains("q=<user>&x=1"), "encoded name: " + encoded);
            var accented = Diagnostics.Redactor("Nicolò", @"C:\Users\Nicolò", "RIG-01")("file:///C:/Users/Nicol%C3%B2/Documents/kneeboard.png | file:///c:/users/nicol%c3%b2/x | Nicol\\u00F2");
            Require(!accented.Contains("Nicol", StringComparison.OrdinalIgnoreCase) && accented.Contains("file:///C:/Users/<user>/Documents/kneeboard.png"), "non-ASCII encoded name: " + accented);
            // The name next to _ or a digit names the user; inside a longer word it does not.
            var glued = Diagnostics.Redactor("Giulia", @"C:\Users\Giulia", "RIG-01")(@"D:\Backups\giulia_backup\DCS | profile giulia2 | Giulia_2026-12-08.zip | 7Giulia | Giuliana stays | Giulia.");
            Require(glued == @"D:\Backups\<user>_backup\DCS | profile <user>2 | <user>_2026-12-08.zip | 7<user> | Giuliana stays | <user>.", "name next to _ and digits: " + glued);
            // An account named like an everyday word goes as a whole word only: the logs' own words stay readable.
            var everyday = Diagnostics.Redactor("Max", @"C:\Users\Max", "RIG-01")(@"max_fps=120 | maxFPS | max2 | C:\Users\Max\Saved Games | pilot Max flew");
            Require(everyday == @"max_fps=120 | maxFPS | max2 | C:\Users\<user>\Saved Games | pilot <user> flew", "everyday name: " + everyday);
            // Entry names: a file named after the user or a device goes into the package under a cleaned name.
            Require(Diagnostics.EntryName("steamvr/logs/vrserver LHR-8C5D03E1 Mario Rossi.txt", redact) == "steamvr/logs/vrserver (serial) (user).txt", Diagnostics.EntryName("steamvr/logs/vrserver LHR-8C5D03E1 Mario Rossi.txt", redact));
            Require(Diagnostics.EntryName("dcs/Logs/dcs.log", redact) == "dcs/Logs/dcs.log" && Diagnostics.EntryName("pimax/runtime/pvr_srv_log_26-10-10-14-12-32.txt", redact) == "pimax/runtime/pvr_srv_log_26-10-10-14-12-32.txt", "ordinary names stay");
            var options = Make("diag-names/Saved Games/DCS/Config/options.lua", "options = { }");
            Make("diag-names/Saved Games/DCS/Logs/dcs.log", "2026-12-08 21:14:03.511 INFO    NET (Main): bound [fe80::1c2d:3e4f:5a6b:7c8d%12]:10308, relay 198.51.100.44\n");
            var exe = Make("diag-names/game/bin/DCS.exe", "fixture");
            var local = Path.Combine(root, "diag-names/local");
            Make($"diag-names/local/Pimax/runtime/pvr_srv_log_26-12-08-21-10-11 {Environment.UserName}.txt", "[26-12-08 21:10:11.000][ 9692][info][PSRV] started");
            var zip = Path.Combine(root, "diag-names/package.zip");
            var entries = Diagnostics.CreatePackage(new(null, null, options, exe, RuntimeKind.Pimax, local, Path.Combine(root, "diag-names/roaming")), "{}", zip);
            using var archive = System.IO.Compression.ZipFile.OpenRead(zip);
            string Read(string name) { using var reader = new StreamReader(archive.GetEntry(name)!.Open()); return reader.ReadToEnd(); }
            Require(archive.GetEntry("pimax/runtime/pvr_srv_log_26-12-08-21-10-11 (user).txt") is not null && !archive.Entries.Any(e => e.FullName.Contains(Environment.UserName, StringComparison.OrdinalIgnoreCase)),
                "entry names: " + string.Join(", ", archive.Entries.Select(e => e.FullName)));
            Require(entries.Count == archive.Entries.Count && entries.Select(e => e.Name).SequenceEqual(archive.Entries.Select(e => e.FullName)), "the list names the entries as the ZIP has them");
            var readme = Read("README.txt");
            Require(readme.Contains("pvr_srv_log_26-12-08-21-10-11 (user).txt") && !readme.Contains(Environment.UserName, StringComparison.OrdinalIgnoreCase) && readme.Contains("IPv4 and IPv6") && readme.Contains("controllers, trackers and base stations") && readme.Contains("Not replaced:"), readme);
            var log = Read("dcs/Logs/dcs.log");
            Require(log.Contains("bound [<ip>]:10308, relay <ip>") && !log.Contains("fe80") && !log.Contains("198.51.100.44"), "in the package: " + log);
        });
        Test("The Diagnostic report (and the CLI's diagnostic) has the user's folder and name removed, as the package has", () =>
        {
            var profileFolder = Environment.GetFolderPath(Environment.SpecialFolder.UserProfile);
            var service = new ControlService(Path.Combine(root, "report-redaction/distribution"), Path.Combine(root, "report-redaction/state"));
            var output = Path.Combine(root, "report-redaction/report.json");
            var inventory = new InventorySnapshot { DcsExecutable = Path.Combine(root, "report-redaction/game/bin/DCS.exe"), OptionsPath = Path.Combine(profileFolder, @"Saved Games\DCS\Config\options.lua") };
            service.ExportDiagnostic(inventory, new VrProfile(), output);
            var json = File.ReadAllText(output);
            Require(json.Contains(@"C:\\Users\\<user>\\Saved Games", StringComparison.Ordinal) && !json.Contains(profileFolder.Replace("\\", "\\\\"), StringComparison.OrdinalIgnoreCase)
                && (Environment.UserName.Length < 3 || !json.Contains(Environment.UserName, StringComparison.OrdinalIgnoreCase)), json);
        });
        Test("The diagnostic package keeps a long log's start and end", () =>
        {
            var path = Path.Combine(root, "diagnostic-head-tail.log"); Directory.CreateDirectory(root);
            File.WriteAllText(path, "startup line\n" + string.Concat(Enumerable.Range(0, 2000).Select(i => $"block {i}\n")) + "last line\n");
            var cut = Diagnostics.HeadAndTail(path, 100, 100);
            Require(cut.StartsWith("startup line\n", StringComparison.Ordinal) && cut.EndsWith("last line\n", StringComparison.Ordinal) && cut.Contains("bytes left out by the diagnostic package", StringComparison.Ordinal), cut);
            Require(cut.Split('\n').All(l => l.Length == 0 || l.StartsWith("block ", StringComparison.Ordinal) || l.StartsWith("startup", StringComparison.Ordinal) || l.StartsWith("last", StringComparison.Ordinal) || l.StartsWith("[...", StringComparison.Ordinal)), "only whole lines");
            Require(Diagnostics.HeadAndTail(path, 1 << 20, 1 << 20) == File.ReadAllText(path), "a short file is whole");
            // Audit 2026-12-08 M5: a UTF-16 log (LE and BE, odd cut points) is decoded as UTF-16 in both parts, so the redaction
            // finds names in its tail; a UTF-8 log with a mark loses only the mark.
            var body = "startup line Sig Rossi\n" + string.Concat(Enumerable.Range(0, 2000).Select(i => $"block {i}\n")) + "user Sig Rossi at the end\nlast line\n";
            foreach (var (encoding, name) in new (Encoding, string)[] { (Encoding.Unicode, "le"), (Encoding.BigEndianUnicode, "be"), (new UTF8Encoding(true), "utf8bom") })
                foreach (var (head, tail) in new[] { (101L, 151L), (100L, 150L) })
                {
                    var file = Path.Combine(root, $"diagnostic-head-tail-{name}.log");
                    File.WriteAllBytes(file, encoding.GetPreamble().Concat(encoding.GetBytes(body)).ToArray());
                    var text = Diagnostics.HeadAndTail(file, head, tail);
                    Require(text.StartsWith("startup line Sig Rossi\n", StringComparison.Ordinal) && text.EndsWith("user Sig Rossi at the end\nlast line\n", StringComparison.Ordinal)
                        && !text.Contains('\0') && !text.Contains('�') && !text.Contains('﻿'), $"{name} {head}/{tail}: {text}");
                    Require(Diagnostics.Tail(file, tail).EndsWith("last line\n", StringComparison.Ordinal) && !Diagnostics.Tail(file, tail).Contains('\0'), $"{name} tail {tail}: {Diagnostics.Tail(file, tail)}");
                }
        });
        // Audit 2026-12-26 F3: a line was written with the PC's language (Finnish writes 14.05.33, Thai the year 2569) and read
        // with none, so a launch was not found and the flight counted as "not with Launch DCS".
        Test("The logs' times are the same in every Windows language, and a launch is found again", () =>
        {
            var at = new DateTimeOffset(new DateTime(2026, 12, 26, 14, 5, 33, 120, DateTimeKind.Local)); var saved = System.Globalization.CultureInfo.CurrentCulture;
            try
            {
                foreach (var name in new[] { "en-US", "it-IT", "fi-FI", "da-DK", "th-TH", "fa-IR", "ar-SA" })
                {
                    System.Globalization.CultureInfo.CurrentCulture = new(name);
                    var line = Diagnostics.AppLogLine("DCS launch: Pimax Play 2.0.5", at);
                    Require(line.StartsWith("2026-12-26 14:05:33.120 ", StringComparison.Ordinal), $"app.log in {name}: {line}");
                    Require(Diagnostics.ParseLastLaunch([line], at.AddSeconds(20)) is { State: "launch-dcs" } found && found.LaunchedAt == at, $"the launch is read back in {name}");
                    var originals = new OriginalsStore(Path.Combine(root, "log-times", name)); originals.AppendLog("a line");
                    var written = File.ReadAllText(originals.LogPath);
                    Require(written.Length > 19 && DateTime.TryParseExact(written[..19], "yyyy-MM-dd HH:mm:ss", System.Globalization.CultureInfo.InvariantCulture, System.Globalization.DateTimeStyles.None, out var stamp)
                        && Math.Abs((DateTime.Now - stamp).TotalMinutes) < 5, $"originals.log in {name}: {written}");
                }
            }
            finally { System.Globalization.CultureInfo.CurrentCulture = saved; }
        });
        Test("No date is written with the PC's language: every format in the source names its culture", () =>
        {
            var format = new System.Text.RegularExpressions.Regex(@"\{[^{}""]*:[^{}""]*(yyyy|HH:mm)|ToString\(""[^""]*(yyyy|HH:mm)[^""]*""\)");
            var bare = Directory.EnumerateFiles(Path.Combine(workspace, "src"), "*.cs", SearchOption.AllDirectories).Where(f => !f.Contains(Path.DirectorySeparatorChar + "obj" + Path.DirectorySeparatorChar))
                .SelectMany(f => File.ReadLines(f).Select((line, i) => (File: Path.GetFileName(f), Line: i + 1, Text: line))).Where(l => format.IsMatch(l.Text) && !l.Text.Contains("InvariantCulture", StringComparison.Ordinal)).ToList();
            Require(bare.Count == 0, "use LogClock: " + string.Join(", ", bare.Select(b => $"{b.File}:{b.Line}")));
        });
    }
}
