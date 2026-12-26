using System.Diagnostics;
using DcsVr.Core;

namespace DcsVr.Tests;

/// <summary>The CPU Boost helper (files\DcsVr.Cli.exe of the installation) outlives DCS by about half a minute. A copy of
/// Windows' ping stands in for it.</summary>
static class InstallAfterFlightTests
{
    public static void Register() => TestAlone("An update or uninstall right after a flight waits for the CPU Boost helper; with DCS running it refuses at once", () =>
    {
        var installer = new ApplicationInstaller(Path.Combine(root, "after-flight/app"));
        installer.Install(ReleaseFixture("after-flight-1", "1", "first")); var second = ReleaseFixture("after-flight-2", "2", "second");
        var helper = Path.Combine(installer.Root, "files", "DcsVr.Cli.exe"); Directory.CreateDirectory(Path.GetDirectoryName(helper)!);
        File.Copy(Path.Combine(Environment.SystemDirectory, "PING.EXE"), helper);
        Process Fly(int seconds)
        {
            var process = Process.Start(new ProcessStartInfo(helper, $"-n {seconds + 1} 127.0.0.1") { UseShellExecute = false, CreateNoWindow = true, RedirectStandardOutput = true })!;
            Thread.Sleep(300); Require(!process.HasExited, "the stand-in helper runs");
            return process;
        }
        string Refused(Action action) { try { action(); } catch (InvalidOperationException e) { return e.Message; } throw new Exception("not refused"); }
        string App() => File.ReadAllText(Path.Combine(installer.Root, "app.bin"));
        var (provider, wait) = (DcsProcess.Provider, ApplicationInstaller.HelperWait);
        try
        {
            using (var flying = Fly(30))
                try
                {
                    DcsProcess.Provider = () => [new RunningDcs(4242, null)];
                    var asked = Stopwatch.StartNew();
                    Require(Refused(() => installer.Install(second)).Contains("Close DCS first") && asked.Elapsed < TimeSpan.FromSeconds(5) && App() == "first", "DCS runs");
                    DcsProcess.Provider = provider; ApplicationInstaller.HelperWait = TimeSpan.FromSeconds(1);
                    Require(Refused(() => installer.Install(second)).Contains("Try again in a minute") && App() == "first", "a helper that stays");
                }
                finally { flying.Kill(); flying.WaitForExit(); }
            ApplicationInstaller.HelperWait = wait;
            using (Fly(3)) installer.Install(second);
            Require(App() == "second", "updated once the helper had ended");
            using (Fly(3)) Require(installer.Uninstall().Complete, "uninstalled once the helper had ended");
        }
        finally { (DcsProcess.Provider, ApplicationInstaller.HelperWait) = (provider, wait); }
    });
}
