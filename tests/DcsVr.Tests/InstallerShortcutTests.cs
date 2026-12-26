using System.Diagnostics;
using System.Reflection;
using System.Runtime.InteropServices;
using System.Text;
using DcsVr.Core;
using Microsoft.Win32;

namespace DcsVr.Tests;

/// <summary>scripts/installer.ps1, run by Windows PowerShell as the setup runs it: the shortcuts and the Settings > Apps
/// entry, in folders whose names the PC's own code page cannot write. Everything goes into the suite's folders and a scratch
/// registry key.</summary>
static class InstallerShortcutTests
{
    private static readonly string PowerShell = Path.Combine(Environment.SystemDirectory, "WindowsPowerShell", "v1.0", "powershell.exe");

    /// <summary>One release folder, the folders an installation of it uses, and its scratch Apps key.</summary>
    private sealed class Pc : IDisposable
    {
        public readonly string App, Menu, Desktop, Temp, Key = @"Software\DcsControlTests\setup-" + Guid.NewGuid().ToString("N");
        private readonly string _folder, _script;
        public string AppPath => Path.Combine(App, "DcsControl.exe");
        public string MenuLink => Path.Combine(Menu, "DCS Control.lnk");
        public string DesktopLink => Path.Combine(Desktop, "DCS Control.lnk");

        /// <param name="below">More folders between the pilot's and the installation.</param>
        public Pc(string cli, string user, string below = "")
        {
            _folder = Path.GetFullPath(Path.Combine(root, "installer-shortcuts", Guid.NewGuid().ToString("N")[..8]));
            var release = Path.Combine(_folder, "release"); var files = Path.Combine(release, "files");
            Directory.CreateDirectory(Path.Combine(files, "scripts"));
            // The program the script asks to verify, install and uninstall is the one built with the tests.
            foreach (var file in Directory.EnumerateFiles(Path.GetDirectoryName(cli)!)) File.Copy(file, Path.Combine(files, Path.GetFileName(file)));
            _script = Path.Combine(files, "scripts", "installer.ps1"); File.Copy(Path.Combine(workspace, "scripts", "installer.ps1"), _script);
            File.WriteAllText(Path.Combine(release, "DcsControl.exe"), "Never execute this fixture");
            var owned = new ReleaseFile("DcsControl.exe", Hashing.FileSha256(Path.Combine(release, "DcsControl.exe")), new FileInfo(Path.Combine(release, "DcsControl.exe")).Length);
            File.WriteAllText(Path.Combine(release, "release-manifest.json"), JsonData.Serialize(new ReleaseManifest(1, "DcsControl", "9.9.9", [owned])));
            var home = Path.Combine(_folder, user);
            App = Path.Combine(home, "Programs", below, "DcsControl"); Menu = Path.Combine(home, "Start Menu"); Desktop = Path.Combine(home, "Desktop"); Temp = Path.Combine(home, "Temp");
            Directory.CreateDirectory(Temp);
        }

        public (int Code, string Output) Run(string action, params string[] switches)
        {
            string Quoted(string value) => "'" + value.Replace("'", "''") + "'";
            // A DCS that runs on this PC does not matter here. With a byte order mark: Windows PowerShell reads a script
            // without one in the PC's code page.
            var wrapper = Path.Combine(_folder, "run.ps1");
            File.WriteAllText(wrapper, "function Get-Process { }\n& " + Quoted(_script) + " -Action " + action + " -Destination " + Quoted(App) + " -StartMenuFolder " + Quoted(Menu)
                + " -DesktopFolder " + Quoted(Desktop) + " -UninstallKey " + Quoted(@"HKCU:\" + Key) + string.Concat(switches.Select(s => " " + s)) + "\nexit $LASTEXITCODE\n", new UTF8Encoding(true));
            var start = new ProcessStartInfo(PowerShell) { UseShellExecute = false, CreateNoWindow = true, RedirectStandardOutput = true, RedirectStandardError = true };
            foreach (var argument in new[] { "-NoProfile", "-NonInteractive", "-ExecutionPolicy", "Bypass", "-File", wrapper }) start.ArgumentList.Add(argument);
            start.Environment["TEMP"] = Temp; start.Environment["TMP"] = Temp;
            using var process = Process.Start(start)!; var error = process.StandardError.ReadToEndAsync(); var output = process.StandardOutput.ReadToEndAsync();
            if (!process.WaitForExit(120000)) { process.Kill(true); throw new Exception("the installer script timed out"); }
            return (process.ExitCode, output.Result + error.Result);
        }

        /// <summary>The setup's uninstaller, without a window, on this installation. The release's program and script go
        /// into it first: the fixture's package owns DcsControl.exe alone.</summary>
        /// <param name="own">Started from the installation itself, as Settings > Apps does: it goes on from a copy in the
        /// temporary folder, and this waits for its end.</param>
        public (int Code, string Log) Uninstall(string setup, bool own = false, params string[] choices)
        {
            foreach (var file in Directory.EnumerateFiles(Path.Combine(_folder, "release", "files"), "*", SearchOption.AllDirectories))
            {
                var copy = Path.Combine(App, Path.GetRelativePath(Path.Combine(_folder, "release"), file)); Directory.CreateDirectory(Path.GetDirectoryName(copy)!); File.Copy(file, copy, true);
            }
            var start = new ProcessStartInfo(setup) { UseShellExecute = false, CreateNoWindow = true }; start.Environment["TEMP"] = Temp; start.Environment["TMP"] = Temp;
            if (own) File.Copy(setup, start.FileName = Path.Combine(App, "Uninstall DCS Control.exe"), true);
            foreach (var argument in new[] { "--uninstall", "--quiet", "--destination", App, "--start-menu", Menu, "--desktop", Desktop, "--uninstall-key", @"HKCU:\" + Key }.Concat(choices)) start.ArgumentList.Add(argument);
            using var process = Process.Start(start)!; if (!process.WaitForExit(120000)) { process.Kill(true); throw new Exception("the uninstaller timed out"); }
            var log = Path.Combine(Temp, "DcsControl-Uninstall.log"); if (!own) return (process.ExitCode, File.ReadAllText(log));
            // The copy says how it ended and then removes itself.
            for (var waited = Stopwatch.StartNew(); Directory.EnumerateDirectories(Temp, "DcsControl-Uninstall-*").Any(); Thread.Sleep(100))
                if (waited.Elapsed.TotalSeconds > 120) throw new Exception("the uninstaller's copy did not end: " + File.ReadAllText(log));
            var said = File.ReadAllText(log); return (said.TrimEnd().EndsWith("Done.") ? 0 : 1, said);
        }

        public string? Entry(string name) { using var key = Registry.CurrentUser.OpenSubKey(Key); return key?.GetValue(name) as string; }
        public void Dispose() => Registry.CurrentUser.DeleteSubKeyTree(Key, false);
    }

    private static string? Cli() => Assembly.GetExecutingAssembly().GetCustomAttributes<AssemblyMetadataAttribute>().FirstOrDefault(a => a.Key == "DcsVrCliPath")?.Value;

    public static void Register()
    {
        Test("Installer script: shortcuts and the Apps entry are right in folders with any letters, and go again", () =>
        {
            if (Cli() is not { } cli || !File.Exists(cli) || !File.Exists(PowerShell)) { Skip("the CLI built with the tests or Windows PowerShell was not found"); return; }
            // Refused by the PC's code page, and written with a similar letter instead (Lukasz): on any PC one of them is outside it.
            foreach (var user in new[] { "Łukasz Żółć", "Иван 飞行" })
            {
                using var pc = new Pc(cli, user);
                var run = pc.Run("Install", "-DesktopShortcut");
                Require(run.Code == 0 && File.Exists(pc.AppPath), $"{user}: exit {run.Code}: {run.Output}");
                foreach (var link in new[] { pc.MenuLink, pc.DesktopLink })
                {
                    Require(File.Exists(link), $"{user}: {Path.GetFileName(Path.GetDirectoryName(link))} has no shortcut: {run.Output}");
                    var (target, folder, icon) = ShellLink.Read(link);
                    Require(target == pc.AppPath && folder == pc.App && icon == pc.AppPath, $"{user}: {target} | {folder} | {icon}");
                }
                Require(pc.Entry("InstallLocation") == pc.App && pc.Entry("DisplayIcon") == pc.AppPath + ",0" && pc.Entry("UninstallString")!.Contains(Path.Combine(pc.App, @"files\Uninstall.cmd")), user + ": the Apps entry");
                Require(!Directory.EnumerateFiles(pc.Temp, "*.lnk").Any(), user + ": nothing is left in the temporary folder");
                // The pilot no longer wants the one on the desktop: it is known as this installation's.
                run = pc.Run("Install", "-NoDesktopShortcut");
                Require(run.Code == 0 && !File.Exists(pc.DesktopLink) && File.Exists(pc.MenuLink), $"{user}: the desktop shortcut is taken away: {run.Output}");
                // Another program's shortcut of the same name stays.
                ShellLink.Write(pc.DesktopLink, Path.Combine(pc.Desktop, "another.exe"));
                run = pc.Run("Uninstall");
                Require(run.Code == 0 && !File.Exists(pc.MenuLink) && File.Exists(pc.DesktopLink) && pc.Entry("InstallLocation") is null, $"{user}: uninstalled: {run.Output}");
            }
        });
        Test("Installer script: an update keeps what the pilot set on a shortcut, and makes one that cannot be read again", () =>
        {
            if (Cli() is not { } cli || !File.Exists(cli) || !File.Exists(PowerShell)) { Skip("the CLI built with the tests or Windows PowerShell was not found"); return; }
            using var pc = new Pc(cli, "Łukasz");
            var run = pc.Run("Install", "-DesktopShortcut");
            Require(run.Code == 0, $"exit {run.Code}: {run.Output}");
            var set = new ShellLink.Settings("--from-shortcut", "My DCS Control", 0x0644 /* Ctrl+Alt+D */, 7 /* minimised */, Administrator: true);
            // One as it was made, and one that a setup before this one wrote with similar letters: it opens nothing.
            ShellLink.Set(pc.MenuLink, set); ShellLink.Set(pc.DesktopLink, set, pc.AppPath.Replace("Łukasz", "Lukasz"));
            Require(ShellLink.Get(pc.MenuLink) == set && ShellLink.Get(pc.DesktopLink) == set, "the fixture");
            run = pc.Run("Install", "-DesktopShortcut");
            Require(run.Code == 0, $"updated, exit {run.Code}: {run.Output}");
            foreach (var link in new[] { pc.MenuLink, pc.DesktopLink })
            {
                Require(ShellLink.Read(link) == (pc.AppPath, pc.App, pc.AppPath), $"it opens the app: {ShellLink.Read(link)}");
                Require(ShellLink.Get(link) == set, $"{Path.GetFileName(Path.GetDirectoryName(link))} keeps the pilot's settings: {ShellLink.Get(link)}");
            }
            File.WriteAllText(pc.MenuLink, "not a shortcut");
            run = pc.Run("Install", "-DesktopShortcut");
            Require(run.Code == 0 && ShellLink.Read(pc.MenuLink) == (pc.AppPath, pc.App, pc.AppPath) && ShellLink.Get(pc.DesktopLink) == set, $"made again, exit {run.Code}: {run.Output}");
            Require(!Directory.EnumerateFiles(pc.Temp, "*.lnk").Any(), "nothing is left in the temporary folder");
        });
        Test("Installer script: a shortcut that cannot be made is said, and the installation has its Apps entry", () =>
        {
            if (Cli() is not { } cli || !File.Exists(cli) || !File.Exists(PowerShell)) { Skip("the CLI built with the tests or Windows PowerShell was not found"); return; }
            using var pc = new Pc(cli, "Pilot");
            // A file where the Start menu folder should be: nothing can be put into it.
            File.WriteAllText(pc.Menu, "in the way");
            var run = pc.Run("Install", "-DesktopShortcut");
            Require(run.Code == 0 && pc.Entry("InstallLocation") == pc.App, $"exit {run.Code}, entry {pc.Entry("InstallLocation")}: {run.Output}");
            Require(run.Output.Contains("The Start menu shortcut could not be made: ") && ShellLink.Read(pc.DesktopLink).Target == pc.AppPath, "the other shortcut is made: " + run.Output);
            // Nor does one that cannot be removed keep the entry of an application that is gone.
            using (new FileStream(pc.DesktopLink, FileMode.Open, FileAccess.Read, FileShare.ReadWrite)) run = pc.Run("Uninstall");
            Require(run.Code == 0 && pc.Entry("InstallLocation") is null && !File.Exists(pc.AppPath) && run.Output.Contains("The desktop shortcut could not be removed: "), $"uninstalled, exit {run.Code}: {run.Output}");
            // A folder that no shortcut can name: the reason, not Explorer's bare error code.
            using var deep = new Pc(cli, "Pilot", string.Join('\\', Enumerable.Repeat(new string('a', 60), 4)));
            run = deep.Run("Install");
            Require(run.Code == 0 && File.Exists(deep.AppPath) && !File.Exists(deep.MenuLink), $"a long folder, exit {run.Code}: {run.Output}");
            Require(run.Output.Contains("The Start menu shortcut could not be made: the installation folder's path is too long for a Windows shortcut."), "the reason: " + run.Output);
        });
        // Alone: the setup runs once at a time on a PC.
        TestAlone("Setup: the uninstaller's last page says that the shortcuts are gone, or which one is still there", () =>
        {
            if (Cli() is not { } cli || !File.Exists(cli) || !File.Exists(PowerShell)) { Skip("the CLI built with the tests or Windows PowerShell was not found"); return; }
            var setup = Path.Combine(workspace, "artifacts", "native", "setup", "DcsControlSetup.exe");
            if (!File.Exists(setup) || File.GetLastWriteTimeUtc(setup) < File.GetLastWriteTimeUtc(Path.Combine(workspace, "native", "setup", "setup.cpp")))
            { Skip("the setup is not built from this setup.cpp (scripts/build-setup.ps1)"); return; }
            foreach (var (held, says) in new[] { (0, "DCS Control's program files, its shortcuts and its entry in Settings → Apps are gone."),
                         (1, "DCS Control's program files and its entry in Settings → Apps are gone. Its desktop shortcut could not be removed: delete it yourself."),
                         (2, "DCS Control's program files and its entry in Settings → Apps are gone. Its Start menu and desktop shortcuts could not be removed: delete them yourself.") })
            {
                using var pc = new Pc(cli, "Pilot");
                var run = pc.Run("Install", "-DesktopShortcut"); Require(run.Code == 0, $"exit {run.Code}: {run.Output}");
                var open = new[] { pc.DesktopLink, pc.MenuLink }.Take(held).Select(link => new FileStream(link, FileMode.Open, FileAccess.Read, FileShare.ReadWrite)).ToArray();
                (int Code, string Log) gone; try { gone = pc.Uninstall(setup); } finally { foreach (var link in open) link.Dispose(); }
                if (gone.Log.Contains("then uninstall again")) { Skip("DCS or DCS Control runs on this PC, so the uninstaller stops first"); return; }
                Require(gone.Code == 0 && !File.Exists(pc.AppPath) && File.Exists(pc.DesktopLink) == held > 0 && File.Exists(pc.MenuLink) == held > 1, $"{held} held, exit {gone.Code}: {gone.Log}");
                Require(gone.Log.Split('\n').Any(line => line.TrimEnd('\r') == says), $"{held} held: {gone.Log}");
            }
        });
        // Alone, as the one above. What is lost here cannot be had back: the only copies of the pilot's DCS files.
        TestAlone("Setup: the uninstaller puts DCS back and deletes the settings as told, and never the only copy of a DCS file", () =>
        {
            if (Cli() is not { } cli || !File.Exists(cli) || !File.Exists(PowerShell)) { Skip("the CLI built with the tests or Windows PowerShell was not found"); return; }
            var setup = Path.Combine(workspace, "artifacts", "native", "setup", "DcsControlSetup.exe");
            if (!File.Exists(setup) || File.GetLastWriteTimeUtc(setup) < File.GetLastWriteTimeUtc(Path.Combine(workspace, "native", "setup", "setup.cpp")))
            { Skip("the setup is not built from this setup.cpp (scripts/build-setup.ps1)"); return; }
            // One PC: DCS Control with settings of its own and two DCS files changed, one of them in a folder that may go.
            (Pc Pc, string State, string Dxgi, string Lost, OriginalsStore Store) Installed(string name)
            {
                var pc = new Pc(cli, "Pilot Żółć"); var run = pc.Run("Install", "-DesktopShortcut"); Require(run.Code == 0, $"exit {run.Code}: {run.Output}");
                var folder = "uninstaller/" + name; var state = Path.GetFullPath(Path.Combine(root, folder, "state"));
                Make(folder + "/state/draft.json", "{}"); Make(folder + "/state/presets/My preset.json", "{}");
                var dxgi = Make(folder + "/game/bin/dxgi.dll", "the pilot's ReShade"); var lost = Make(folder + "/other/bin/lost.cfg", "the pilot's own");
                var store = new OriginalsStore(Path.Combine(state, "originals"));
                store.Apply(Plan("p", Write(dxgi, "installed", Path.GetDirectoryName(dxgi)!), Write(lost, "installed", Path.GetDirectoryName(lost)!)));
                Require(File.ReadAllText(dxgi) == "installed" && Directory.EnumerateFiles(store.Directory, "*.original").Count() == 2, "the fixture");
                return (pc, state, dxgi, lost, store);
            }
            var stopped = false;
            (int Code, string Log) Uninstall(Pc pc, string state, bool own, params string[] choices)
            {
                var gone = pc.Uninstall(setup, own, ["--state", state, .. choices]); stopped = gone.Log.Contains("then uninstall again"); return gone;
            }
            var told = Installed("told");
            using (told.Pc)
            {
                // The settings hold the only way back to stock: they go only together with it, and nothing goes before that is known.
                var refused = Uninstall(told.Pc, told.State, false, "--delete-settings");
                if (stopped) { Skip("DCS or DCS Control runs on this PC, so the uninstaller stops first"); return; }
                Require(refused.Code == 1 && refused.Log.Contains("deleted only together with putting DCS back to stock") && File.Exists(told.Pc.AppPath) && File.Exists(told.Pc.MenuLink)
                    && File.ReadAllText(told.Dxgi) == "installed" && File.Exists(Path.Combine(told.State, "draft.json")), "refused, nothing gone: " + refused.Log);
                // Neither box: the app goes, the settings and what is in DCS stay for the next installation.
                var kept = Uninstall(told.Pc, told.State, false);
                Require(kept.Code == 0 && !File.Exists(told.Pc.AppPath) && File.ReadAllText(told.Dxgi) == "installed" && File.Exists(Path.Combine(told.State, "presets/My preset.json"))
                    && told.Store.Status() is { Count: 2, State: "applied" }, "the settings stay: " + kept.Log);
            }
            var both = Installed("both");
            using (both.Pc)
            {
                var gone = Uninstall(both.Pc, both.State, true, "--restore", "--delete-settings");
                Require(gone.Code == 0 && !File.Exists(both.Pc.AppPath) && !File.Exists(Path.Combine(both.Pc.App, "Uninstall DCS Control.exe")) && !File.Exists(both.Pc.MenuLink) && both.Pc.Entry("InstallLocation") is null, "the app is gone: " + gone.Log);
                Require(File.ReadAllText(both.Dxgi) == "the pilot's ReShade" && File.ReadAllText(both.Lost) == "the pilot's own" && !Directory.Exists(both.State), "DCS is back and the settings are gone: " + gone.Log);
            }
            var missing = Installed("missing");
            using (missing.Pc)
            {
                Directory.Delete(Path.Combine(root, "uninstaller/missing/other"), true); // the folder of one DCS file was moved
                var gone = Uninstall(missing.Pc, missing.State, false, "--restore", "--delete-settings");
                Require(gone.Code == 0 && !File.Exists(missing.Pc.AppPath) && File.ReadAllText(missing.Dxgi) == "the pilot's ReShade", "the app is gone, the rest of DCS is back: " + gone.Log);
                Require(!File.Exists(Path.Combine(missing.State, "draft.json")) && !Directory.Exists(Path.Combine(missing.State, "presets"))
                    && Directory.EnumerateFiles(missing.Store.Directory, "*.original").Select(File.ReadAllText).Contains("the pilot's own")
                    && gone.Log.Contains("the saved originals stay in " + Path.Combine(missing.State, "originals")), "the original that has no place is kept, and said: " + gone.Log);
            }
        });
    }

    /// <summary>A shortcut read and written through IShellLinkW, whatever the script used.</summary>
    private static class ShellLink
    {
        public static (string Target, string Folder, string Icon) Read(string path)
        {
            var link = (IShellLinkW)new CShellLink(); ((System.Runtime.InteropServices.ComTypes.IPersistFile)link).Load(path, 0);
            StringBuilder target = new(1024), folder = new(1024), icon = new(1024);
            link.GetPath(target, target.Capacity, IntPtr.Zero, 4 /* SLGP_RAWPATH */); link.GetWorkingDirectory(folder, folder.Capacity); link.GetIconLocation(icon, icon.Capacity, out _);
            Marshal.FinalReleaseComObject(link); return (target.ToString(), folder.ToString(), icon.ToString());
        }
        public static void Write(string path, string target)
        {
            Directory.CreateDirectory(Path.GetDirectoryName(path)!);
            var link = (IShellLinkW)new CShellLink(); link.SetPath(target); ((System.Runtime.InteropServices.ComTypes.IPersistFile)link).Save(path, true); Marshal.FinalReleaseComObject(link);
        }
        /// <summary>What a pilot sets on a shortcut in its Properties.</summary>
        public sealed record Settings(string Arguments, string Comment, short Hotkey, int Window, bool Administrator);
        public static Settings Get(string path)
        {
            var link = (IShellLinkW)new CShellLink(); ((System.Runtime.InteropServices.ComTypes.IPersistFile)link).Load(path, 0);
            StringBuilder arguments = new(1024), comment = new(1024);
            link.GetArguments(arguments, arguments.Capacity); link.GetDescription(comment, comment.Capacity); link.GetHotkey(out var key); link.GetShowCmd(out var window);
            Marshal.FinalReleaseComObject(link); return new(arguments.ToString(), comment.ToString(), key, window, (File.ReadAllBytes(path)[AdministratorByte] & AdministratorBit) != 0);
        }
        public static void Set(string path, Settings settings, string? target = null)
        {
            var link = (IShellLinkW)new CShellLink(); var file = (System.Runtime.InteropServices.ComTypes.IPersistFile)link; file.Load(path, 2 /* STGM_READWRITE */);
            link.SetArguments(settings.Arguments); link.SetDescription(settings.Comment); link.SetHotkey(settings.Hotkey); link.SetShowCmd(settings.Window);
            if (target is not null) link.SetPath(target);
            file.Save(path, true); Marshal.FinalReleaseComObject(link);
            var bytes = File.ReadAllBytes(path); if (settings.Administrator) bytes[AdministratorByte] |= AdministratorBit; File.WriteAllBytes(path, bytes);
        }
        // "Run as administrator" is a flag of the file's header (SLDF_RUNAS_USER).
        private const int AdministratorByte = 0x15; private const byte AdministratorBit = 0x20;
        [ComImport, Guid("00021401-0000-0000-C000-000000000046")] private class CShellLink;
        [ComImport, InterfaceType(ComInterfaceType.InterfaceIsIUnknown), Guid("000214F9-0000-0000-C000-000000000046")]
        private interface IShellLinkW
        {
            void GetPath([Out, MarshalAs(UnmanagedType.LPWStr)] StringBuilder file, int length, IntPtr data, uint flags);
            void GetIDList(out IntPtr list); void SetIDList(IntPtr list);
            void GetDescription([Out, MarshalAs(UnmanagedType.LPWStr)] StringBuilder name, int length); void SetDescription([MarshalAs(UnmanagedType.LPWStr)] string name);
            void GetWorkingDirectory([Out, MarshalAs(UnmanagedType.LPWStr)] StringBuilder folder, int length); void SetWorkingDirectory([MarshalAs(UnmanagedType.LPWStr)] string folder);
            void GetArguments([Out, MarshalAs(UnmanagedType.LPWStr)] StringBuilder arguments, int length); void SetArguments([MarshalAs(UnmanagedType.LPWStr)] string arguments);
            void GetHotkey(out short key); void SetHotkey(short key); void GetShowCmd(out int command); void SetShowCmd(int command);
            void GetIconLocation([Out, MarshalAs(UnmanagedType.LPWStr)] StringBuilder icon, int length, out int index); void SetIconLocation([MarshalAs(UnmanagedType.LPWStr)] string icon, int index);
            void SetRelativePath([MarshalAs(UnmanagedType.LPWStr)] string path, uint reserved); void Resolve(IntPtr window, uint flags); void SetPath([MarshalAs(UnmanagedType.LPWStr)] string file);
        }
    }
}
