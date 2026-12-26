using System.Diagnostics;

namespace DcsVr.Tests;

/// <summary>scripts/installer.ps1 below PowerShell 7, whose module folders come first in PSModulePath: Windows PowerShell must
/// still check the signature of a runtime it downloaded.</summary>
static class InstallerModulePathTests
{
    public static void Register() => Test("The installer checks signatures when it was started below PowerShell 7", () =>
    {
        // A stand-in for PowerShell 7's folder: its Security module, which Windows PowerShell cannot load.
        var modules = Path.Combine(root, "module-path", "Modules");
        Make("module-path/Modules/Microsoft.PowerShell.Security/Microsoft.PowerShell.Security.psd1",
            "@{ GUID = 'a94c8c7e-9810-47c0-b8af-65089c13a35a'; ModuleVersion = '7.0.0.0'; CompatiblePSEditions = @('Core'); PowerShellVersion = '7.0'; CmdletsToExport = 'Get-AuthenticodeSignature'; NestedModules = 'Microsoft.PowerShell.Security.dll' }\n");
        var line = File.ReadAllLines(Path.Combine(workspace, "scripts/installer.ps1")).FirstOrDefault(l => l.StartsWith("$env:PSModulePath =", StringComparison.Ordinal)) ?? "";
        string Status(string name, string first)
        {
            var probe = Make("module-path/" + name + ".ps1", "$ErrorActionPreference = 'Stop'\n" + first + "\ntry { (Get-AuthenticodeSignature -LiteralPath \"$PSHOME\\powershell.exe\").Status } catch { 'failed' }\n");
            var start = new ProcessStartInfo(Path.Combine(Environment.SystemDirectory, "WindowsPowerShell", "v1.0", "powershell.exe")) { UseShellExecute = false, CreateNoWindow = true, RedirectStandardOutput = true };
            foreach (var argument in new[] { "-NoProfile", "-NonInteractive", "-ExecutionPolicy", "Bypass", "-File", probe }) start.ArgumentList.Add(argument);
            start.Environment["PSModulePath"] = modules + ";" + Environment.GetEnvironmentVariable("PSModulePath");
            using var process = Process.Start(start)!; var said = process.StandardOutput.ReadToEnd().Trim(); process.WaitForExit();
            return said;
        }
        Require(Status("without", "") == "failed", "the stand-in is in the way");
        Require(Status("installer", line) == "Valid", "the installer's own line puts Windows PowerShell's modules first");
    });
}
