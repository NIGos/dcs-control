using System.Diagnostics;
using System.Reflection;
using System.Runtime.InteropServices;
using System.Text.Json;
using System.Text.RegularExpressions;
using DcsVr.Core;

namespace DcsVr.Tests;

/// <summary>Lines of the 0.7.7 release notes that had only a code change behind them (2026-12-16): the Engine page after
/// a CPU optimization is switched off (#76), Home after an update (#72), a launch that fails after writing files, the
/// declined administrator prompt, and the programs Free VRAM closed when a new launch takes over. The page's own code is
/// run in Node; no window, no Windows prompt, and no program is started.</summary>
static class Notes077Tests
{
    public static void Register(Action<string, Action> test, Action<string, Action> testAlone, Action<bool, string> require, Action<string> skip, string root, string workspace)
    {
        void Require(bool value, string message) => require(value, message);
        string App() => File.ReadAllText(Path.Combine(workspace, "src/DcsVr.App/ui/app.js")).Replace("\r\n", "\n");
        string Make(string relative, string text) { var path = PathPolicy.UnderRoot(root, relative); AtomicFile.WriteText(path, text); return path; }

        test("Engine page (#76): each CPU optimization the running DCS has on but that is off here says so, under the name the log reader gives it (Node)", () =>
        {
            // The names come from the log reader (C#), the profile keys from the page: a name changed on one side only loses the line.
            var names = (((string Key, string Name)[])typeof(EngineOptimizations).GetField("CpuOptKeys", BindingFlags.NonPublic | BindingFlags.Static)!.GetValue(null)!).Select(k => k.Name).ToArray();
            string[] keys = ["engineCpuOptInflate", "engineCpuOptTerrain", "engineCpuOptGroundRoutes", "engineCpuOptLowPowerPacer", "engineCpuOptSoundCull"];
            Require(names.Length == keys.Length, "one profile key per CPU optimization: " + string.Join(", ", names));
            var script = "const escape = x => String(x); let profile; const names = " + JsonSerializer.Serialize(names) + ", keys = " + JsonSerializer.Serialize(keys) + ";\n"
                + "const render = s => {\n" + Between(App(), "  const CPU_STATE = {", "  const cpuOpt = ") + "\nreturn cpuOpt; };\n"
                + "const line = (name, state, value) => { profile = Object.fromEntries(keys.map(k => [k, value])); return render({cpuOpt:[{name, state}]}).replace(/<[^>]*>/g, '|'); };\n"
                + "process.stdout.write(JSON.stringify(names.map(n => [line(n,'on',false), line(n,'waiting',false), line(n,'on',true), line(n,'off',false)])));";
            if (Node(script) is not { } output) return;
            foreach (var (row, name) in output.EnumerateArray().Zip(names))
            {
                var t = row.EnumerateArray().Select(e => e.GetString()!).ToArray();
                Require(t[0].Contains("On · off from the next DCS start", StringComparison.Ordinal) && t[1].Contains("Waiting · off from the next DCS start", StringComparison.Ordinal), name + " on in DCS, off here: " + t[0] + " / " + t[1]);
                Require(!t[2].Contains("next DCS start", StringComparison.Ordinal) && !t[3].Contains("next DCS start", StringComparison.Ordinal), name + " on here, or off in DCS: no such line: " + t[2] + " / " + t[3]);
            }
        });

        test("Home (#72): after an update with the same settings it says the new version's files are not installed yet, with nothing to undo (Node)", () =>
        {
            var app = App();
            // The page's own rule and texts; the state as WebBridge sends it (updateNotInstalled, checked below).
            var script = "const invalid = new Set(), canonical = x => x, samePath = (a, b) => a === b, onNow = ''; let state, profile, dcs = 'd', options = 'o';\n"
                + Function(app, "matchesApplied") + Function(app, "launchState")
                + "const home = (set, extra) => { profile = set; state = {launchReady:true, appliedDraft:{a:1}, appliedDcs:'d', appliedOptions:'o', ...extra}; const mode = launchState();\n"
                + Between(app, "  const details = {running:''", "    invalid:'Correct the marked values") + "\n" + Between(app, "  const reset = state.appliedDraft", "  const reset = state.appliedDraft")
                + "\nreturn [mode, details[mode], reset]; };\n"
                + "process.stdout.write(JSON.stringify([home({a:1},{updateNotInstalled:true}), home({a:1},{updateNotInstalled:false}), home({a:2},{updateNotInstalled:true}), home({a:1},{updateNotInstalled:true,dcsRunning:true})]));";
            if (Node(script) is not { } output) return;
            string[] At(int i) => [.. output[i].EnumerateArray().Select(e => e.GetString()!)];
            Require(At(0)[0] == "changes" && At(0)[1].StartsWith("DCS Control was updated. Launch DCS (or Apply) installs the new version's files", StringComparison.Ordinal) && At(0)[1].Contains("still runs the old ones", StringComparison.Ordinal) && At(0)[2] == "",
                "updated, same settings: " + string.Join(" / ", At(0)));
            Require(At(1)[0] == "ready", "this version's files installed: " + string.Join(" / ", At(1)));
            Require(At(2)[0] == "changes" && At(2)[1].StartsWith("You changed settings", StringComparison.Ordinal) && At(2)[2].Contains("Undo changes", StringComparison.Ordinal), "changed settings keep their own line and Undo: " + string.Join(" / ", At(2)));
            Require(At(3)[0] == "running", "while DCS runs: " + string.Join(" / ", At(3)));
            Require(File.ReadAllText(Path.Combine(workspace, "src/DcsVr.App/WebBridge.cs")).Contains("updateNotInstalled = service.UpdateNotInstalled(applied,", StringComparison.Ordinal), "the page gets ControlService.UpdateNotInstalled (tested on its own)");
        });

        test("A launch, apply or Back to stock that fails after writing files: the page asks for the state again and keeps the error on screen (Node)", () =>
        {
            var app = App();
            // Without the set (0.7.6) run() is the same function without the second request: the checks below then fail.
            var set = Regex.Match(app, @"^const STATE_AFTER_ERROR = .*$", RegexOptions.Multiline).Value;
            var script = "let busy = false, plan = null, preVdFocus = null, changedTimer = null, changedGeneration = 0, home, shown, calls, refreshFails; const WORKING = {}, els = {}, invalid = new Set();\n"
                + "const $ = id => els[id] ??= {}, setBusy = v => { busy = v; }, updateControls = () => {}, showPlan = () => {}, draft = extras => ({...extras});\n"
                + "const sync = r => { home = r.home; els.status = {textContent:'PC rescanned.'}; }, showError = e => { shown = $('status').textContent = e.message; };\n"
                + "const request = async action => { calls.push(action); if (action === 'refresh' && !refreshFails) return {home:'after'}; throw new Error(action + ' failed'); };\n"
                + set + "\n" + Function(app, "run")
                + "(async () => { const out = []; for (const [action, fails] of [['launch',false],['launch2d',false],['apply',false],['restore',false],['launch',true],['preview',false]]) {\n"
                + " home = 'before'; shown = ''; calls = []; refreshFails = fails; let thrown = ''; try { await run(action); } catch (e) { thrown = e.message; }\n"
                + " out.push([home, $('status').textContent, thrown, calls.join(','), String(busy)]); } process.stdout.write(JSON.stringify(out)); })();";
            if (Node(script) is not { } output) return;
            string[] actions = ["launch", "launch2d", "apply", "restore"];
            for (var i = 0; i < actions.Length; i++)
            {
                // The command itself ran and failed as set up here (a missing stand-in would throw something else).
                Require(output[i][2].GetString() == actions[i] + " failed", "the fixture: " + output[i]);
                var r = output[i].EnumerateArray().Select(e => e.GetString()!).ToArray(); var error = actions[i] + " failed";
                Require(r.SequenceEqual(["after", error, error, actions[i] + ",refresh", "false"]), actions[i] + ": " + string.Join(" / ", r));
            }
            var both = output[4].EnumerateArray().Select(e => e.GetString()!).ToArray();
            Require(both.SequenceEqual(["before", "launch failed", "launch failed", "launch,refresh", "false"]), "the second request fails too: the launch's error stays: " + string.Join(" / ", both));
            Require(output[5][3].GetString() == "preview", "a command that writes nothing asks for nothing more: " + output[5][3].GetString());
        });

        testAlone("CPU Boost: a declined administrator prompt is said with the launch and in app.log (no prompt is shown)", () =>
        {
            if (RealFlight() is { } why) { skip(why); return; }
            if (RuntimeInformation.ProcessArchitecture != Architecture.X64) { skip("x64 only"); return; }
            var exe = Make("boost-declined/install/bin/DCS.exe", "Never execute this fixture"); var options = Make("boost-declined/sg/DCS/Config/options.lua", "options = { VR = {}, graphics = {}, }");
            var runtime = Make("boost-declined/runtime.json", "{\"runtime\":{\"library_path\":\"runtime.dll\"}}"); Make("boost-declined/runtime.dll", "Never load this fixture");
            var state = Path.Combine(root, "boost-declined", "state"); var service = new ControlService(root, state);
            service.Apply(service.Preview(new VrProfile { CpuBoost = true, BoostElevated = true, BoostPrefetch = PrefetchFix.Off }, new InventorySnapshot { DcsExecutable = exe, OptionsPath = options, PimaxRuntime = runtime }));
            // The helper is looked for next to the running program (here the tests); a text file stands in when there is none.
            var cli = Path.Combine(AppContext.BaseDirectory, "DcsVr.Cli.exe"); var made = !File.Exists(cli);
            if (made) File.WriteAllText(cli, "Never execute this fixture");
            object? said;
            try
            {
                Require(service.BuildCpuBoostStart(4242) is { UseShellExecute: true, Verb: "runas" }, "this start asks Windows for administrator rights");
                using (new DeclinedPrompt()) said = typeof(ControlService).GetMethod("TryStartCpuBoost", BindingFlags.NonPublic | BindingFlags.Instance)!.Invoke(service, [4242, false]);
            }
            finally { if (made) File.Delete(cli); }
            Require(said is string line && line.Contains("the administrator prompt was declined", StringComparison.Ordinal) && line.Contains("This flight runs without it", StringComparison.Ordinal), "said with the launch: " + (said ?? "nothing"));
            var log = Path.Combine(state, "app.log");
            Require(File.Exists(log) && File.ReadAllText(log).Contains("CPU Boost helper not started: the administrator (UAC) prompt was declined.", StringComparison.Ordinal), "app.log names it");
            // The way from there to the status line: LaunchSync's notes, also when nothing had to be written.
            Require(File.ReadAllText(Path.Combine(workspace, "src/DcsVr.Core/ControlService.cs")).Contains("if (boostNote is not null) sync = sync with { Message = sync.Message + \" \" + boostNote, Notes = [.. sync.Notes ?? [], boostNote] };", StringComparison.Ordinal)
                && File.ReadAllText(Path.Combine(workspace, "src/DcsVr.App/WebBridge.cs")).Contains("sync.Notes is { Count: > 0 } notes ? \" \" + string.Join(\" \", notes)", StringComparison.Ordinal), "the launch status carries the note");
            Require(service.RestoreOriginals().Complete, "restored");
        });

        testAlone("CPU Boost: a helper that stands down for a new launch reopens nothing; the programs stay recorded for after that flight", () =>
        {
            if (RealFlight() is { } why) { skip(why); return; }
            // Free VRAM on (this flight's record), and off with an earlier flight's record still waiting.
            foreach (var freeVram in new[] { true, false })
            {
                var dir = "boost-standdown/" + (freeVram ? "own" : "earlier"); var state = Path.Combine(root, dir.Replace('/', Path.DirectorySeparatorChar));
                // A program that is not there: were it reopened, nothing would start and its record would be gone.
                var gone = Path.Combine(state, "Fixture Not There.exe");
                var closed = Make(dir + "/boost/closed.json", JsonData.Serialize(new[] { new ClosedProcess(500, 1, "Fixture Not There", gone, "\"" + gone + "\"", true) }));
                var profile = Make(dir + "/profile.json", JsonData.Serialize(new VrProfile { CpuBoost = !freeVram, FreeVram = freeVram, FreeVramReopen = true, FreeVramApps = [], LowerMonitor = false, PauseTobiiDesktop = false }));
                var output = new StringWriter();
                var helper = Task.Run(() => BoostRuntime.Run(["--state", state, "--profile", profile, "--dcs-exe", Path.Combine(state, "bin", "DCS.exe")], output, output));
                // What Launch DCS does before it starts the next DCS. Asked again until the helper listens.
                var until = DateTime.UtcNow.AddSeconds(30);
                while (!helper.Wait(200) && DateTime.UtcNow < until) BoostRuntime.RequestStandDown();
                Require(helper.IsCompleted, "the helper stood down");
                var log = File.ReadAllText(Path.Combine(state, "boost", "boost.log"));
                Require(log.Contains("A new launch started before this flight's DCS appeared", StringComparison.Ordinal), "it stood down for the new launch: " + log);
                Require(!log.Contains("eopened Fixture", StringComparison.Ordinal) && !log.Contains("ould not reopen", StringComparison.Ordinal) && log.Contains("not reopened while the new launch's DCS loads", StringComparison.Ordinal), "nothing reopened while the new DCS loads: " + log);
                var reopened = new List<string>();
                Require(File.Exists(closed) && BoostRuntime.ReopenClosedFile(closed, t => { reopened.Add(t.Name); return null; }) is { Count: 1 } && reopened.SequenceEqual(["Fixture Not There"]), "still recorded, and reopened later from the record");
            }
        });

        // The helper's mutex and event are named for the whole Windows session: a real flight's helper would stand down.
        static string? RealFlight() => BoostRuntime.HelperRunning() ? "a CPU Boost helper runs on this PC"
            : Process.GetProcessesByName("DCS").Length > 0 ? "DCS runs on this PC" : null;

        JsonElement? Node(string script)
        {
            ProcessStartInfo start = new("node") { UseShellExecute = false, RedirectStandardOutput = true, RedirectStandardError = true, CreateNoWindow = true, StandardOutputEncoding = System.Text.Encoding.UTF8 };
            start.ArgumentList.Add("-e"); start.ArgumentList.Add(script);
            Process node;
            try { node = Process.Start(start)!; }
            catch (System.ComponentModel.Win32Exception) { skip("node is not on PATH"); return null; }
            using (node)
            {
                var output = node.StandardOutput.ReadToEndAsync(); var error = node.StandardError.ReadToEndAsync();
                if (!node.WaitForExit(30000)) { node.Kill(true); throw new Exception("node timed out"); }
                Require(node.ExitCode == 0, "node: " + error.Result);
                return JsonDocument.Parse(output.Result).RootElement;
            }
        }
        // A function of app.js as it is written there: from its name to the closing brace in the first column.
        string Function(string app, string name)
        {
            var m = Regex.Match(app, @"^(?:async )?function " + name + @"\(.*?^\}\n", RegexOptions.Multiline | RegexOptions.Singleline);
            Require(m.Success, "app.js: function " + name); return m.Value;
        }
        // The lines from the one that starts with first to the one that starts with last, both included.
        string Between(string app, string first, string last)
        {
            var from = app.IndexOf("\n" + first, StringComparison.Ordinal) + 1; var to = from == 0 ? -1 : app.IndexOf("\n" + last, from - 1, StringComparison.Ordinal);
            Require(from > 0 && to >= 0, "app.js: " + first); var end = app.IndexOf('\n', to + 1);
            return app[from..end];
        }
    }

    /// <summary>Until disposed, shell32's ShellExecuteExW in this process answers as when the administrator prompt is
    /// declined (ERROR_CANCELLED) and asks nothing. Only this process's copy of the code page changes. The answer is
    /// checked before anything relies on it: if it is not in place, the test fails and no start is tried.</summary>
    private sealed class DeclinedPrompt : IDisposable
    {
        private readonly IntPtr _at; private readonly byte[] _before;
        public DeclinedPrompt()
        {
            _at = NativeLibrary.GetExport(NativeLibrary.Load("shell32.dll"), "ShellExecuteExW");
            var setLastError = NativeLibrary.GetExport(NativeLibrary.Load("kernel32.dll"), "SetLastError");
            byte[] code = [0x48, 0x83, 0xEC, 0x28, 0xB9, 0xC7, 0x04, 0, 0, 0x48, 0xB8, .. BitConverter.GetBytes(setLastError.ToInt64()), 0xFF, 0xD0, 0x31, 0xC0, 0x48, 0x83, 0xC4, 0x28, 0xC3];
            _before = new byte[code.Length]; Marshal.Copy(_at, _before, 0, code.Length);
            Write(code);
            var now = new byte[code.Length]; Marshal.Copy(_at, now, 0, code.Length);
            if (now.SequenceEqual(code) && !ShellExecuteExW(IntPtr.Zero) && Marshal.GetLastWin32Error() == 1223) return;
            Write(_before); throw new Exception("the declined prompt could not be put in place");
        }
        public void Dispose() => Write(_before);
        private void Write(byte[] bytes)
        {
            if (!VirtualProtect(_at, (nuint)bytes.Length, 0x40, out var old)) throw new Exception("VirtualProtect " + Marshal.GetLastWin32Error());
            Marshal.Copy(bytes, 0, _at, bytes.Length);
            VirtualProtect(_at, (nuint)bytes.Length, old, out _);
            FlushInstructionCache(new IntPtr(-1), _at, (nuint)bytes.Length);
        }
        [DllImport("shell32.dll", SetLastError = true, ExactSpelling = true)] private static extern bool ShellExecuteExW(IntPtr info);
        [DllImport("kernel32.dll", SetLastError = true)] private static extern bool VirtualProtect(IntPtr address, nuint size, uint protect, out uint old);
        [DllImport("kernel32.dll")] private static extern bool FlushInstructionCache(IntPtr process, IntPtr address, nuint size);
    }
}
