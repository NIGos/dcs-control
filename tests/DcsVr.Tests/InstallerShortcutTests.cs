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

        public Pc(string cli, string user)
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
            App = Path.Combine(home, "Programs", "DcsControl"); Menu = Path.Combine(home, "Start Menu"); Desktop = Path.Combine(home, "Desktop"); Temp = Path.Combine(home, "Temp");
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
