// The shared part of the test suite: every test file sees these members without naming the class. A file of tests is a
// static class with a Register() that calls Test("<name>", () => ...); Program.cs calls each Register() and runs the tests.
global using static DcsVr.Tests.Suite;
using System.IO.Compression;
using DcsVr.Core;

namespace DcsVr.Tests;

/// <summary>The registration, the checks and the fixture folder every test uses. Helpers two or more files share are in
/// SuiteFixtures.cs; one that a single file uses belongs in that file.</summary>
static partial class Suite
{
    /// <summary>The repository root, and this process's own fixture folder below artifacts/tests: set by Program.cs before
    /// anything is registered.</summary>
    internal static string workspace = "", root = "";
    internal static readonly List<(string Name, Action Test)> tests = [];
    /// <summary>The layer's event as shipped (Program.cs then asks for one of its own).</summary>
    internal static readonly string layerHeldEvent = LiveSettings.FgMultiplierHeldEvent;
    internal const string RunLock = "run.lock";
    internal static void PruneRuns(string folder, int keep, DateTime olderThan)
    {
        if (!Directory.Exists(folder)) return;
        foreach (var old in new DirectoryInfo(folder).EnumerateDirectories().OrderByDescending(d => d.LastWriteTimeUtc).Skip(keep).Where(d => d.LastWriteTimeUtc < olderThan))
            try
            {
                var lockPath = Path.Combine(old.FullName, RunLock);
                if (File.Exists(lockPath)) using (new FileStream(lockPath, FileMode.Open, FileAccess.ReadWrite, FileShare.None)) { }
                // Some fixtures are read-only files, which Delete(true) refuses.
                foreach (var file in old.EnumerateFiles("*", SearchOption.AllDirectories)) file.Attributes = FileAttributes.Normal;
                old.Delete(true);
            }
            catch (Exception e) when (e is IOException or UnauthorizedAccessException) { }
    }
    // A test that cannot run here calls Skip(reason) and returns: it is listed with its reason at the end of the run.
    internal static readonly List<(string Test, string Reason)> skipped = []; internal static string currentTest = "";
    internal static void Skip(string reason) { skipped.Add((currentTest, reason)); Console.WriteLine("SKIP " + currentTest + ": " + reason); }
    internal static void Test(string name, Action action) => tests.Add((name, action));
    // TestAlone: a test that shares something with other processes (a named mutex, a fixed registry key): never beside another.
    internal static readonly HashSet<string> alone = new(StringComparer.Ordinal);
    internal static void TestAlone(string name, Action action) { alone.Add(name); Test(name, action); }
    internal static void Require(bool value, string message = "Assertion failed") { if (!value) throw new Exception(message); }
    // DcsQvCull.ini without Even lights' lines (always written, 0 when it does not run), for the tests of what was there before it.
    internal static string WithoutEvenLights(string ini) => System.Text.RegularExpressions.Regex.Replace(System.Text.RegularExpressions.Regex.Replace(ini,
        @"\r?\n; Even lights:[^\n]*\nStarSize=\d(?=\r?\n)", ""), @"\r?\n\[Views\]\r?\nLampLight=\d\r?\nSunGlare=\d\r?\n", "");
    internal static void Throws<T>(Action action) where T : Exception { try { action(); } catch (T) { return; } throw new Exception("Expected " + typeof(T).Name); }
    internal static string DeferredOfxr => Path.Combine(workspace, "artifacts/native/ofxr-djules75/XR_APILAYER_XRFrameBridge_diagnostic.dll");
    internal static string Make(string relative, string text) { var path = PathPolicy.UnderRoot(root, relative); AtomicFile.WriteText(path, text); return path; }
    internal static string Zip(string relative, params (string Name, string Content)[] entries)
    {
        var path = PathPolicy.UnderRoot(root, relative); Directory.CreateDirectory(Path.GetDirectoryName(path)!);
        using var zip = ZipFile.Open(path, ZipArchiveMode.Create);
        foreach (var e in entries) { var entry = zip.CreateEntry(e.Name); using var writer = new StreamWriter(entry.Open()); writer.Write(e.Content); }
        return path;
    }
}
