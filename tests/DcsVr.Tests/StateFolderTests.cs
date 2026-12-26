using System.Diagnostics;
using DcsVr.Core;

namespace DcsVr.Tests;

/// <summary>Which of %LOCALAPPDATA%\DcsControl and DcsVrControl (the name before 0.5.0) holds the pilot's state, in the app
/// and in scripts/installer.ps1.</summary>
static class StateFolderTests
{
    public static void Register() => Test("A DcsControl folder without a state of its own never hides the state from before the rename", () =>
    {
        // What stands in %LOCALAPPDATA% (a name ending in \ is a folder), and the state folder that follows from it.
        var cases = new (string Name, string[] Entries, string Expected)[]
        {
            ("engine", [@"DcsVrControl\draft.json", @"DcsControl\resolve\DCS.exe-1.json"], "DcsVrControl"),
            ("empty", [@"DcsVrControl\draft.json", @"DcsControl\"], "DcsVrControl"),
            ("earlier only", [@"DcsVrControl\draft.json"], "DcsVrControl"),
            ("own state", [@"DcsVrControl\draft.json", @"DcsControl\resolve\DCS.exe-1.json", @"DcsControl\draft.json"], "DcsControl"),
            ("own folder", [@"DcsVrControl\draft.json", @"DcsControl\originals\"], "DcsControl"),
            ("engine, no earlier", [@"DcsControl\resolve\DCS.exe-1.json"], "DcsControl"),
            ("new PC", [], "DcsControl"),
        };
        var script = File.ReadAllLines(Path.Combine(workspace, "scripts/installer.ps1"));
        var from = Array.FindIndex(script, l => l.TrimStart().StartsWith("$currentState =", StringComparison.Ordinal)); var to = Array.FindIndex(script, l => l.TrimStart().StartsWith("$stateRoot =", StringComparison.Ordinal));
        Require(from >= 0 && to > from, "installer.ps1 picks the state folder");
        var probe = Make("state-folder/probe.ps1", "$ErrorActionPreference = 'Stop'\n" + string.Join("\n", script[from..(to + 1)]) + "\nWrite-Output $stateRoot\n");
        foreach (var (name, entries, expected) in cases)
        {
            var local = Path.GetFullPath(Path.Combine(root, "state-folder", name)); Directory.CreateDirectory(local);
            foreach (var entry in entries)
                if (entry.EndsWith('\\')) Directory.CreateDirectory(Path.Combine(local, entry));
                else { Directory.CreateDirectory(Path.GetDirectoryName(Path.Combine(local, entry))!); File.WriteAllText(Path.Combine(local, entry), "{}"); }
            Require(ControlService.StateRootIn(local) == Path.Combine(local, expected), name + ": the app");
            var start = new ProcessStartInfo(Path.Combine(Environment.SystemDirectory, "WindowsPowerShell", "v1.0", "powershell.exe")) { UseShellExecute = false, CreateNoWindow = true, RedirectStandardOutput = true };
            foreach (var argument in new[] { "-NoProfile", "-NonInteractive", "-ExecutionPolicy", "Bypass", "-File", probe }) start.ArgumentList.Add(argument);
            start.Environment["LOCALAPPDATA"] = local;
            using var process = Process.Start(start)!; var said = process.StandardOutput.ReadToEnd().Trim(); process.WaitForExit();
            Require(said == Path.Combine(local, expected), name + ": installer.ps1 says " + said);
        }
    });
}
