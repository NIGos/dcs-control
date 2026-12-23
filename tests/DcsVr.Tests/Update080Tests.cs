using System.Diagnostics;
using DcsVr.Core;

namespace DcsVr.Tests;

/// <summary>What an update to 0.8 and an ended helper leave behind: a DCS that is only still listed never stops the setup,
/// read-only and held files never stop an update or a going back, and records of system changes survive a held file.</summary>
static class Update080Tests
{
    private sealed class OneDisplay : IDisplayModes
    {
        public SavedDisplayMode Mode = new(3840, 2160, 144, 32, 0, 0);
        public string? PrimaryDevice() => @"\\.\DISPLAY1";
        public string Name(string device) => device;
        public SavedDisplayMode? Current(string device) => Mode;
        public IReadOnlyList<DisplayMode> Modes(string device) => [new(3840, 2160, 144), new(1920, 1080, 60)];
        public bool Set(string device, SavedDisplayMode mode) { Mode = mode; return true; }
        public bool Reset(string device) => false;
    }

    public static void Register(Action<string, Action> test, Action<bool, string> require, Action<string> skip, string root, string workspace)
    {
        string Fresh(string name) { var path = Path.Combine(root, "update-080", name); if (Directory.Exists(path)) Directory.Delete(path, true); return Directory.CreateDirectory(path).FullName; }
        // Another program (an antivirus scan) opens the file and lets go after a moment.
        static Task Hold(string path, int milliseconds)
        {
            var held = new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.Read);
            return Task.Run(async () => { await Task.Delay(milliseconds); held.Dispose(); });
        }

        test("Installer script: a DCS that has exited and is only still listed does not stop an update; one that runs does", () =>
        {
            var powershell = Path.Combine(Environment.SystemDirectory, "WindowsPowerShell", "v1.0", "powershell.exe");
            if (!File.Exists(powershell)) { skip("Windows PowerShell was not found"); return; }
            var folder = Fresh("installer"); var scripts = Directory.CreateDirectory(Path.Combine(folder, "release", "files", "scripts")).FullName;
            File.Copy(Path.Combine(workspace, "scripts", "installer.ps1"), Path.Combine(scripts, "installer.ps1"));
            // No program in this release: past the DCS check the script ends at once, with nothing written.
            string Last(string dcs, string action)
            {
                var wrapper = Path.Combine(folder, "run.ps1");
                File.WriteAllText(wrapper, "function Get-Process { param($Name, $ErrorAction) if ($Name -eq 'DCS') { " + dcs + " } }\n"
                    + "& '" + Path.Combine(scripts, "installer.ps1") + "' " + action + " -Destination '" + Path.Combine(folder, "installed") + "' -NoShortcut -UninstallKey 'HKCU:\\Software\\DcsControl-no-such-key'\n");
                var start = new ProcessStartInfo(powershell) { UseShellExecute = false, CreateNoWindow = true, RedirectStandardOutput = true, RedirectStandardError = true };
                foreach (var argument in new[] { "-NoProfile", "-NonInteractive", "-ExecutionPolicy", "Bypass", "-File", wrapper }) start.ArgumentList.Add(argument);
                using var process = Process.Start(start)!; var error = process.StandardError.ReadToEndAsync(); var output = process.StandardOutput.ReadToEnd(); process.WaitForExit();
                return (output + error.Result).Trim();
            }
            const string exited = "[pscustomobject]@{ HasExited = $true }", running = "[pscustomobject]@{ HasExited = $false }",
                unreadable = "[pscustomobject]@{} | Add-Member ScriptProperty HasExited { throw 'Access is denied' } -PassThru";
            foreach (var action in new[] { "-Action Install", "-Action Uninstall -RestoreDcs" })
            {
                bool Refused(string text) => text.Contains("Close DCS", StringComparison.Ordinal);
                var said = Last(exited, action); require(!Refused(said) && said.Contains("DcsVr.Cli.exe", StringComparison.Ordinal), action + ", exited: " + said);
                said = Last(exited + "; " + running, action); require(Refused(said), action + ", one runs: " + said);
                said = Last(unreadable, action); require(Refused(said), action + ", cannot be told: " + said);
            }
            require(!Directory.Exists(Path.Combine(folder, "installed")), "nothing was installed");
        });

        test("An update removes a program file that is read-only or held for a moment; so does putting it back", () =>
        {
            var folder = Fresh("transaction"); var store = new TransactionStore(Path.Combine(folder, "journals"));
            FileMutation Remove(string path) => new(path, Hashing.FileSha256(path), Array.Empty<byte>(), "test", Delete: true);
            ApplyPlan Plan(FileMutation file) => new("app", "test", [file], new Dictionary<string, string>(), "");
            var readOnly = Path.Combine(folder, "old-read-only.dll"); File.WriteAllText(readOnly, "old"); File.SetAttributes(readOnly, FileAttributes.ReadOnly);
            store.Apply(Plan(Remove(readOnly)));
            require(!File.Exists(readOnly), "the read-only file is gone");
            var held = Path.Combine(folder, "old-held.dll"); File.WriteAllText(held, "old"); var remove = Remove(held);
            var letGo = Hold(held, 400); store.Apply(Plan(remove)); letGo.Wait();
            require(!File.Exists(held), "the held file is gone");
            // A file the update added goes when the update is undone.
            var added = Path.Combine(folder, "new.dll"); var journal = store.Apply(Plan(new(added, null, "new"u8.ToArray(), "test")));
            File.SetAttributes(added, FileAttributes.ReadOnly);
            require(store.Restore(journal.Id).Complete && !File.Exists(added), "the added file is gone");
        });

        test("Going back: a read-only preset does not stop it, and the draft stays when it is undone", () =>
        {
            var state = Fresh("back-read-only"); var presets = Directory.CreateDirectory(Path.Combine(state, "presets")).FullName;
            File.WriteAllText(Path.Combine(state, "draft.json"), "draft-8"); var night = Path.Combine(presets, "Night.json"); File.WriteAllText(night, "night-8"); File.SetAttributes(night, FileAttributes.ReadOnly);
            var settings = new AppSettingsStore(state); var rollback = new Rollback(state, null, "0.8.0-preview");
            var pending = rollback.Prepare("0.7.8-preview", settings);
            require(!File.Exists(night) && !File.Exists(Path.Combine(state, "draft.json")), "set aside");
            rollback.Undo(pending, settings);
            require(File.ReadAllText(night) == "night-8" && File.ReadAllText(Path.Combine(state, "draft.json")) == "draft-8", "back again");
        });

        test("A going back that is undone never loses the profiles when a file of the copy is held", () =>
        {
            var state = Fresh("back-held"); var presets = Directory.CreateDirectory(Path.Combine(state, "presets")).FullName;
            File.WriteAllText(Path.Combine(state, "draft.json"), "draft-8"); File.WriteAllText(Path.Combine(presets, "Night.json"), "night-8");
            var install = Path.Combine(state, "install"); Directory.CreateDirectory(install);
            var settings = new AppSettingsStore(state); Rollback Version() => new(state, install, "0.8.0-preview");
            var pending = Version().Prepare("0.7.8-preview", settings);
            // The setup never ran; at the next start an antivirus holds one file of the copy for longer than a moment.
            var info = Path.Combine(Version().VersionsRoot, pending.SetAside!, "info.json");
            using (new FileStream(info, FileMode.Open, FileAccess.Read, FileShare.Read)) Version().Reconcile(settings);
            Version().Reconcile(settings);
            require(File.Exists(Path.Combine(state, "draft.json")) && File.ReadAllText(Path.Combine(state, "draft.json")) == "draft-8", "the draft");
            require(File.Exists(Path.Combine(presets, "Night.json")) && File.ReadAllText(Path.Combine(presets, "Night.json")) == "night-8", "the preset");
            require(!Version().GoingBackPending, "nothing is pending");
        });

        test("Lower the monitor: a held record is kept for the next start, and one written before Windows said 59 Hz still counts", () =>
        {
            var marker = Path.Combine(Fresh("display"), "display-mode.json"); var displays = new OneDisplay(); var original = displays.Mode;
            new FlightDisplay(displays, marker).Apply(new(1920, 1080, 60));
            using (new FileStream(marker, FileMode.Open, FileAccess.Read, FileShare.Delete)) FlightDisplay.RestoreLeftover(displays, marker);
            require(File.Exists(marker), "never deleted unread");
            FlightDisplay.RestoreLeftover(displays, marker); require(displays.Mode == original && !File.Exists(marker), "set back at the next start");
            // 0.7.8, or a helper ended between the change and its second record: the record says 60, Windows says 59.
            new FlightDisplay(displays, marker).Apply(new(1920, 1080, 60)); displays.Mode = displays.Mode with { Refresh = 59 };
            var said = FlightDisplay.RestoreLeftover(displays, marker); require(displays.Mode == original, "59 for 60: " + said);
        });

        test("Pause the desktop Tobii: each service is on record before it stops, with those an earlier helper left stopped", () =>
        {
            var states = new Dictionary<string, string> { ["left"] = "STOPPED", ["first"] = "RUNNING", ["second"] = "RUNNING" }; var record = new List<string>(); var atStop = new List<string>();
            (int, string) Sc(string verb, string service) { atStop.Add(service + ": " + string.Join(",", record)); states[service] = "STOPPED"; return (0, ""); }
            var (stopped, errors) = TobiiDesktop.Pause([.. states.Keys], s => states[s], Sc, TimeSpan.FromSeconds(1), ["left", "uninstalled"], names => { record.Clear(); record.AddRange(names); });
            require(atStop.SequenceEqual(["first: left,first", "second: left,first,second"]), string.Join(" | ", atStop));
            require(errors.Count == 0 && stopped.SequenceEqual(["left", "first", "second"]), "all three start again after the flight: " + string.Join(",", stopped));
        });

        test("The CPU optimizations' status reads the start line the module writes today: a part that is off is not shown (GitHub #76)", () =>
        {
            // From a real DcsCpuOpt.log (0.7.7): terrain_mode follows terrain since 0.7.6.
            const string line = "event=init version=0.7.7 sound=disabled mode=cull60 max_hz=60 cull_div=16 safe_margin_m=2000 log_interval_s=30 pacer=disabled terrain=disabled terrain_mode=0 route=fast_route@0xa1600(by=content) zlib=iat@edCore(init2=0x195f48,inflate=0x195f40,end=0x195f50) libdeflate=1.26-strict/bmi2";
            string Shown(string l) => string.Join(", ", EngineOptimizations.ParseCpuOptLog([l]).Select(p => p.Name + " " + p.State));
            require(Shown(line) == "Faster asset decompression on, Faster ground vehicle routes on", Shown(line));
            var deferred = Shown(line.Replace("terrain=disabled terrain_mode=0", "terrain=deferred terrain_mode=1(env)")); require(deferred.Contains("Alternative terrain lookup waiting"), deferred);
            // Every key of the line in the module's source, each followed by a part that is off: a key added there without the
            // app knowing it would join the value before it again.
            var source = File.ReadAllText(Path.Combine(workspace, "native", "dcs-cpu-opt", "src", "lib.rs"));
            var format = System.Text.RegularExpressions.Regex.Match(source, "\"event=init (version=[^\"]+)\"").Groups[1].Value;
            require(format.Contains("terrain_mode=") && format.Contains("zlib="), "the module's line: " + format);
            var off = "event=init " + System.Text.RegularExpressions.Regex.Replace(format, @"=\S+", "=disabled");
            require(Shown(off) == "", off + " -> " + Shown(off));
        });

        test("Installer script: a DCS dedicated server does not stop an update, only Back to stock DCS (GitHub #62)", () =>
        {
            var powershell = Path.Combine(Environment.SystemDirectory, "WindowsPowerShell", "v1.0", "powershell.exe");
            if (!File.Exists(powershell)) { skip("Windows PowerShell was not found"); return; }
            var folder = Fresh("installer-server"); var scripts = Directory.CreateDirectory(Path.Combine(folder, "release", "files", "scripts")).FullName;
            File.Copy(Path.Combine(workspace, "scripts", "installer.ps1"), Path.Combine(scripts, "installer.ps1"));
            bool Refused(string commandLine, string action)
            {
                var wrapper = Path.Combine(folder, "run.ps1");
                File.WriteAllText(wrapper, "function Get-Process { param($Name, $ErrorAction) if ($Name -eq 'DCS') { [pscustomobject]@{ Id = 4242; HasExited = $false } } }\n"
                    + "function Get-CimInstance { " + commandLine + " }\n"
                    + "& '" + Path.Combine(scripts, "installer.ps1") + "' " + action + " -Destination '" + Path.Combine(folder, "installed") + "' -NoShortcut -UninstallKey 'HKCU:\\Software\\DcsControl-no-such-key'\n");
                var start = new ProcessStartInfo(powershell) { UseShellExecute = false, CreateNoWindow = true, RedirectStandardOutput = true, RedirectStandardError = true };
                foreach (var argument in new[] { "-NoProfile", "-NonInteractive", "-ExecutionPolicy", "Bypass", "-File", wrapper }) start.ArgumentList.Add(argument);
                using var process = Process.Start(start)!; var error = process.StandardError.ReadToEndAsync(); var output = process.StandardOutput.ReadToEnd(); process.WaitForExit();
                var said = output + error.Result; require(said.Contains("Close DCS", StringComparison.Ordinal) || said.Contains("DcsVr.Cli.exe", StringComparison.Ordinal), said);
                return said.Contains("Close DCS", StringComparison.Ordinal);
            }
            string Line(string arguments) => "[pscustomobject]@{ CommandLine = '\"D:\\DCS World\\bin\\DCS.exe\"" + arguments + "' }";
            // The app's own reading (DcsProcess.ParseCommandLine) is the reference.
            foreach (var arguments in new[] { " --server --norender", " -server", " --norender -w DCS_Server", " -NORENDER", "", " --restarted", " -w DCS_server", " -w \"my --server folder\"" })
            {
                var server = DcsProcess.ParseCommandLine("\"D:\\DCS World\\bin\\DCS.exe\"" + arguments)!.Server;
                require(Refused(Line(arguments), "-Action Install") == !server, "install," + arguments);
            }
            require(Refused("[pscustomobject]@{ CommandLine = $null }", "-Action Install") && Refused("throw 'no WMI'", "-Action Install"), "not readable: counts as DCS");
            require(Refused(Line(" --server"), "-Action Uninstall -RestoreDcs"), "Back to stock DCS writes into bin");
        });

        test("Diagnostic package: the applied profile with every setting, also those left at their default", () =>
        {
            // profile.json leaves out what is at its default (the helmet symbols of #79), and the default is the version's.
            var folder = Fresh("diag-settings"); var managed = Directory.CreateDirectory(Path.Combine(folder, "profiles", "p1")).FullName;
            var zip = Path.Combine(folder, "package.zip");
            File.WriteAllText(Path.Combine(managed, "profile.json"), JsonData.Serialize(new VrProfile { FrameGen = FrameGeneration.Nvidia, FreeVramApps = [Environment.UserName + ".exe"] }));
            void Package() => Diagnostics.CreatePackage(new(null, managed, null, null, RuntimeKind.Pimax, Path.Combine(folder, "local"), Path.Combine(folder, "roaming")), "{}", zip);
            string? Read(string name) { using var archive = System.IO.Compression.ZipFile.OpenRead(zip); if (archive.GetEntry(name) is not { } entry) return null; using var reader = new StreamReader(entry.Open()); return reader.ReadToEnd(); }
            Package();
            var profile = Read("dcs-control/applied-profile/profile.json")!; require(!profile.Contains("frameGenHelmetSymbols"), "profile.json as it is");
            var all = Read("dcs-control/applied-settings.json"); require(all is not null, "no applied-settings.json");
            require(all!.Contains("\"frameGenHelmetSymbols\": \"Best\"") && all.Contains("\"engineTreeCull\": true") && all.Contains("\"frameGen\": \"Nvidia\""), all);
            require(!all.Contains(Environment.UserName, StringComparison.OrdinalIgnoreCase), "redacted like the rest");
            // One that cannot be read never stops the package.
            File.WriteAllText(Path.Combine(managed, "profile.json"), "{ broken"); Package();
            require(Read("dcs-control/applied-settings.json") is null && Read("dcs-control/applied-profile/profile.json") is not null, "a broken profile goes in as it is");
        });
    }
}
