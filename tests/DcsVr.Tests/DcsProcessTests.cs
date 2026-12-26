using System.Diagnostics;
using DcsVr.Core;

namespace DcsVr.Tests;

/// <summary>DCS as a process: running, stuck, exited, ended, a server; and when launching is refused.</summary>
static class DcsProcessTests
{
    public static void Register()
    {
        Test("The DCS launcher is refused only inside a job that forbids breakaway, before anything is written", () =>
        {
            Require(new LaunchSafety.JobState(true, 0x2000).BlocksBreakaway && !new LaunchSafety.JobState(true, 0x800).BlocksBreakaway
                && !new LaunchSafety.JobState(true, 0x1000).BlocksBreakaway && !new LaunchSafety.JobState(false, 0).BlocksBreakaway);
            var previous = LaunchSafety.CurrentJob;
            var service = new ControlService(workspace, Path.Combine(root, "launcher-job/state"));
            try
            {
                LaunchSafety.CurrentJob = () => new(true, 0x2000);
                Require(LaunchSafety.LauncherRestartBlocked);
                try { service.SyncAndPrepareLaunch(new VrProfile { KeepDcsLauncher = true }, new()); throw new Exception("Not refused"); }
                catch (InvalidOperationException e) { Require(e.Message == LaunchSafety.LauncherBlockedMessage); }
                Require(!Directory.Exists(Path.Combine(root, "launcher-job/state/transactions")) || !Directory.EnumerateDirectories(Path.Combine(root, "launcher-job/state/transactions")).Any());
                // Without the launcher DCS goes straight into the game, which works inside any job: the launch goes on (and here
                // stops later for want of a profile, with another message).
                try { service.SyncAndPrepareLaunch(new VrProfile(), new()); } catch (Exception e) when (e is InvalidOperationException or InvalidDataException or IOException) { Require(e.Message != LaunchSafety.LauncherBlockedMessage); }
                LaunchSafety.CurrentJob = () => new(true, 0x800);
                Require(!LaunchSafety.LauncherRestartBlocked && !LaunchSafety.LauncherRestartUnknown);
                // Limits that cannot be read (QueryInformationJobObject failed): "unknown", a warning in Checks, never a block.
                LaunchSafety.CurrentJob = () => new(true, 0, Unknown: true);
                Require(!LaunchSafety.LauncherRestartBlocked && LaunchSafety.LauncherRestartUnknown && !new LaunchSafety.JobState(true, 0, true).BlocksBreakaway);
                var checks = Readiness.Check(new VrProfile { KeepDcsLauncher = true }, new(), service);
                Require(checks.Checks.Any(c => c.Id == "dcs-launcher" && c.State == CheckState.Warning && c.Detail == LaunchSafety.LauncherUnknownMessage), "Warned in Checks");
                try { service.SyncAndPrepareLaunch(new VrProfile { KeepDcsLauncher = true }, new()); } catch (Exception e) when (e is InvalidOperationException or InvalidDataException or IOException) { Require(e.Message != LaunchSafety.LauncherBlockedMessage, e.Message); }
            }
            finally { LaunchSafety.CurrentJob = previous; }
        });
        Test("A DCS that looks stuck is offered to be ended only after it stayed that way (GitHub #21)", () =>
        {
            var tracker = new DcsStuckTracker(); var start = DateTimeOffset.UnixEpoch; var step = TimeSpan.FromSeconds(4);
            // The page reads every few seconds: the same state from one moment to another, and what the last reading says.
            DcsHealth? Steady(DcsHealth health, DateTimeOffset from, TimeSpan until)
            {
                for (var elapsed = TimeSpan.Zero; elapsed < until; elapsed += step) tracker.Update(health, from + elapsed);
                return tracker.Update(health, from + until);
            }
            Require(tracker.Update(DcsHealth.Healthy, start) is null && tracker.Update(DcsHealth.NotRunning, start) is null);
            // No window: DCS has none for a few seconds while it starts.
            // A minute: half of one, the patience up to 0.6.6, is what a DCS closing normally after a large mission can take.
            Require(DcsStuckTracker.NoWindowPatience == TimeSpan.FromSeconds(60) && DcsStuckTracker.NotRespondingPatience == TimeSpan.FromMinutes(4), "the two patiences");
            Require(Steady(DcsHealth.NoWindow, start, TimeSpan.FromSeconds(30)) is null && Steady(DcsHealth.NoWindow, start + TimeSpan.FromSeconds(30), TimeSpan.FromSeconds(29)) is null, "not yet: a slow normal exit is not offered");
            Require(tracker.Update(DcsHealth.NoWindow, start + DcsStuckTracker.NoWindowPatience) == DcsHealth.NoWindow, "offered after the patience");
            // A healthy reading starts again.
            var later = start + TimeSpan.FromMinutes(10);
            Require(tracker.Update(DcsHealth.Healthy, later) is null && tracker.Update(DcsHealth.NoWindow, later + TimeSpan.FromSeconds(5)) is null, "the count starts again");
            // Not responding: a mission load takes minutes, so the patience is longer.
            var load = later + TimeSpan.FromMinutes(1);
            Require(Steady(DcsHealth.NotResponding, load, TimeSpan.FromMinutes(3)) is null, "a long load is not stuck");
            Require(Steady(DcsHealth.NotResponding, load + TimeSpan.FromMinutes(3), TimeSpan.FromMinutes(1)) == DcsHealth.NotResponding && step < DcsStuckTracker.MaxGap);
            Require(tracker.Update(DcsHealth.NotRunning, load + TimeSpan.FromMinutes(9)) is null, "nothing to offer once DCS is gone");
            // The readings stop while the page is hidden or busy, and none is taken of a DCS that is gone: the state last seen is
            // not counted across the pause. A DCS seen without a window as it closed and the next one, seen without a window as
            // it starts, are not one stuck DCS.
            var closing = load + TimeSpan.FromMinutes(20);
            Require(tracker.Update(DcsHealth.NoWindow, closing) is null && tracker.Update(DcsHealth.NoWindow, closing + TimeSpan.FromMinutes(2)) is null, "a DCS that starts is not offered at once");
            var loading = closing + TimeSpan.FromMinutes(10);
            Require(tracker.Update(DcsHealth.NotResponding, loading) is null && tracker.Update(DcsHealth.NotResponding, loading + TimeSpan.FromMinutes(30)) is null, "nor one seen loading before and after a pause");
            // Offered while it looked stuck, confirmed after it came back: a DCS that answers again is not ended.
            var health = DcsProcess.HealthProvider;
            try { DcsProcess.HealthProvider = () => DcsHealth.Healthy; Require(DcsProcess.EndStuck() is null, "a healthy DCS is left running"); }
            finally { DcsProcess.HealthProvider = health; }
            // A DCS that crashed keeps its crash window open and answers Windows: told from the window, offered after two readings.
            Require(DcsProcess.Classify("#32770", "DCS Crash", true) == DcsHealth.Crashed && DcsProcess.Classify("#32770", "DCS failure", true) == DcsHealth.Crashed, "the two crash windows of DCS");
            Require(DcsProcess.Classify("DCS", "Digital Combat Simulator", true) == DcsHealth.Healthy && DcsProcess.Classify("DCS", "Digital Combat Simulator", false) == DcsHealth.NotResponding, "the game window as before");
            Require(DcsProcess.Classify("#32770", "Digital Combat Simulator", true) == DcsHealth.Healthy && DcsProcess.Classify("DCS", "DCS Crash", true) == DcsHealth.Healthy && DcsProcess.Classify(null, null, true) == DcsHealth.Healthy, "another dialog is not called a crash");
            var crash = start + TimeSpan.FromHours(3);
            Require(tracker.Update(DcsHealth.Crashed, crash) is null && tracker.Update(DcsHealth.Crashed, crash + DcsStuckTracker.CrashedPatience) == DcsHealth.Crashed, "a crash window is offered at the second reading");
            Require(DcsStuckTracker.CrashedPatience <= DcsStuckWatch.Interval && tracker.Update(DcsHealth.NotRunning, crash + TimeSpan.FromSeconds(12)) is null, "and gone once the window is closed");
        });
        Test("End DCS: a DCS Windows refuses to end (administrator rights, GitHub #21) is named, and ended through the elevated CLI", () =>
        {
            var (health, ender, provider) = (DcsProcess.HealthProvider, DcsProcess.Ender, DcsProcess.Provider);
            try
            {
                // The app's own try: access denied is counted as such, not as "ended 0".
                DcsProcess.HealthProvider = () => DcsHealth.NoWindow; DcsProcess.Ender = () => new(0, 1, 0);
                var denied = DcsProcess.EndStuck();
                Require(denied is { Ended: 0, Denied: 1, Lingering: 0 }, "the refusal is reported");
                Require(DcsProcess.EndFailure(denied!, stillRunning: true)!.Contains("administrator rights", StringComparison.Ordinal), "without the CLI: told plainly why");
                Require(DcsProcess.EndFailure(denied!, true, declined: true)!.Contains("prompt was declined", StringComparison.Ordinal), "the Windows prompt declined");
                Require(DcsProcess.EndFailure(denied!, true, DcsProcess.NotEndedCode)!.Contains("even with administrator rights", StringComparison.Ordinal), "refused even elevated");
                Require(DcsProcess.EndFailure(denied!, false, DcsProcess.EndedCode) is null, "ended by the elevated CLI: nothing to tell");
                Require(DcsProcess.EndFailure(denied!, true, DcsProcess.HealthyCode)!.Contains("responding again", StringComparison.Ordinal), "a DCS healthy as seen elevated is not ended");
                Require(DcsProcess.EndFailure(new(0, 0, 1), true)!.Contains("still closing", StringComparison.Ordinal), "ended but not gone yet");
                Require(DcsProcess.EndFailure(new(1, 0, 0), false) is null, "ended");
                // The elevated command: one Windows prompt, hidden, only "end-dcs" (it checks again that DCS still looks stuck).
                var cli = Make("end-dcs-cli/DcsVr.Cli.exe", "cli");
                var start = DcsProcess.ElevatedEndStart(Path.GetDirectoryName(cli));
                Require(start is { Verb: "runas", UseShellExecute: true } && start.ArgumentList.SequenceEqual([DcsProcess.EndCommand]), "elevated end-dcs");
                Require(DcsProcess.ElevatedEndStart(Path.Combine(root, "no-cli")) is null, "no CLI, no elevated try");
                // Only this Windows session's DCS is read and ended (elevated, another signed-in user's could be ended too).
                using (var self = Process.GetCurrentProcess()) Require(DcsProcess.InThisSession(self.SessionId) && !DcsProcess.InThisSession(self.SessionId + 1), "another session's DCS is never ended");
                var output = new StringWriter();
                DcsProcess.HealthProvider = () => DcsHealth.Healthy;
                Require(DcsProcess.EndFromCommand(output) == DcsProcess.HealthyCode, "the command leaves a healthy DCS running");
                DcsProcess.HealthProvider = () => DcsHealth.NotResponding; DcsProcess.Ender = () => new(1, 0, 0); DcsProcess.Provider = () => [];
                Require(DcsProcess.EndFromCommand(output) == DcsProcess.EndedCode, "the command ends a stuck DCS");
                DcsProcess.Ender = () => new(0, 1, 0); DcsProcess.Provider = () => [new(4242, null)];
                Require(DcsProcess.EndFromCommand(output) == DcsProcess.NotEndedCode, "and says when it could not");
                // Another signed-in user's DCS is not this pilot's to end: it does not make the command report a failure.
                using (var self = Process.GetCurrentProcess())
                {
                    DcsProcess.Ender = () => new(1, 0, 0); DcsProcess.Provider = () => [new(4243, null, self.SessionId + 1)];
                    Require(DcsProcess.EndFromCommand(output) == DcsProcess.EndedCode && DcsProcess.AnyRunning() && !DcsProcess.AnyRunningHere(), "another session's DCS is not counted");
                    DcsProcess.Provider = () => [new(4243, null, self.SessionId + 1), new(4244, null, self.SessionId)];
                    Require(DcsProcess.EndFromCommand(output) == DcsProcess.NotEndedCode, "this session's DCS still running is");
                }
            }
            finally { DcsProcess.HealthProvider = health; DcsProcess.Ender = ender; DcsProcess.Provider = provider; }
        });
        Test("End DCS ends only the DCS it warned about: one started since, also under a reused id, is never ended (review 07)", () =>
        {
            var (source, provider, health, ender, instances) = (DcsProcess.Source, DcsProcess.Provider, DcsProcess.HealthProvider, DcsProcess.Ender, DcsProcess.InstancesProvider);
            try
            {
                // The real readers over a fake process list.
                DcsProcess.Provider = DcsProcess.ReadRunning; DcsProcess.HealthProvider = DcsProcess.ReadHealth; DcsProcess.Ender = DcsProcess.EndProcesses; DcsProcess.InstancesProvider = DcsProcess.ReadInstances;
                int session; using (var self = Process.GetCurrentProcess()) session = self.SessionId;
                FakeDcsEntry[] list = []; DcsProcess.Source = () => list;
                var now = DateTimeOffset.UnixEpoch;
                using var watch = new DcsStuckWatch(Timeout.InfiniteTimeSpan, () => now);
                // An old DCS with no window stays that way long enough to be offered: the offer names it.
                var old = new FakeDcsEntry(FakeDcsEntry.NoProcess + 4242, session, started: 100);
                list = [old];
                for (var elapsed = TimeSpan.Zero; elapsed <= DcsStuckTracker.NoWindowPatience; elapsed += DcsStuckWatch.Interval) { watch.Read(); now += DcsStuckWatch.Interval; }
                Require(watch.Read() == DcsHealth.NoWindow && watch.Judged.SequenceEqual([new DcsInstance(FakeDcsEntry.NoProcess + 4242, 100)]), "offered, for the DCS it judged");
                var judged = watch.Judged;
                // Between the offer and the confirm the old DCS exits and a new one starts, still without a window: nothing is ended.
                var fresh = new FakeDcsEntry(FakeDcsEntry.NoProcess + 4300, session, started: 200);
                list = [fresh];
                var restarted = DcsProcess.EndStuck(judged);
                Require(restarted is { Restarted: true, Ended: 0, OnlyExited: false } && fresh.Kills == 0 && old.Kills == 0, "a DCS started since is not ended");
                Require(DcsProcess.EndFailure(restarted!, stillRunning: true) == DcsProcess.RestartedMessage && DcsProcess.RestartedMessage == "DCS restarted meanwhile; nothing was ended.", "and the page says so");
                // The watch does not count the old and the new DCS as one stuck stretch.
                now += DcsStuckWatch.Interval;
                Require(watch.Read() is null && watch.Judged.Count == 0, "the count starts again for the new DCS");
                Require(new DcsStuckTracker().Update(DcsHealth.NoWindow, now, [new(1, 1)]) is null, "a tracker alone too");
                {   // One DCS for 56 s, then another one: its own 60 s start at its first reading.
                    var t = new DcsStuckTracker(); var at = now;
                    for (var i = 0; i < 8; i++, at += DcsStuckWatch.Interval) Require(t.Update(DcsHealth.NoWindow, at, [new(1, 1)]) is null, "the first DCS is not offered yet");
                    var second = at;
                    for (; at - second < DcsStuckTracker.NoWindowPatience; at += DcsStuckWatch.Interval) Require(t.Update(DcsHealth.NoWindow, at, [new(2, 2)]) is null, "another set of DCS starts the patience again");
                    Require(t.Update(DcsHealth.NoWindow, at, [new(2, 2)]) == DcsHealth.NoWindow && t.Instances.SequenceEqual([new DcsInstance(2, 2)]), "offered after its own patience");
                }
                // The new DCS under the old one's id (Windows reuses ids): another start time, not the same DCS.
                var reused = new FakeDcsEntry(FakeDcsEntry.NoProcess + 4242, session, started: 300);
                list = [reused];
                Require(DcsProcess.EndStuck(judged) is { Restarted: true } && reused.Kills == 0, "a reused id is not the DCS it warned about");
                // The original DCS, back and answering: left running. Still stuck: ended. Gone: it had exited.
                var back = new FakeDcsEntry(FakeDcsEntry.NoProcess + 4242, session, window: new("DCS", "Digital Combat Simulator", true), started: 100);
                list = [back]; Require(DcsProcess.EndStuck(judged) is null && back.Kills == 0, "the original DCS answering again is left running");
                list = [old]; Require(DcsProcess.EndStuck(judged) is { Ended: 1, Restarted: false } && old.Kills == 1, "the original DCS still stuck is ended");
                list = []; Require(DcsProcess.EndStuck(judged) is { Exited: 1, OnlyExited: true } r && DcsProcess.EndedMessage(r) == "DCS had already closed.", "the original DCS gone: it had exited");
                // Several DCS: the ones judged are ended; a third one started since means none is.
                var a = new FakeDcsEntry(FakeDcsEntry.NoProcess + 5000, session, started: 1); var b = new FakeDcsEntry(FakeDcsEntry.NoProcess + 5001, session, window: new("DCS", "Digital Combat Simulator", false), started: 2);
                list = [a, b];
                var both = DcsProcess.Instances();
                Require(DcsProcess.Health() == DcsHealth.NotResponding && DcsInstance.SameSet(both, [new(FakeDcsEntry.NoProcess + 5001, 2), new(FakeDcsEntry.NoProcess + 5000, 1)]), "both judged");
                var c = new FakeDcsEntry(FakeDcsEntry.NoProcess + 5002, session, started: 3);
                list = [a, b, c];
                Require(DcsProcess.EndStuck(both) is { Restarted: true } && a.Kills + b.Kills + c.Kills == 0, "a third DCS started since: none is ended");
                list = [b];
                Require(DcsProcess.EndStuck(both) is { Ended: 1, Exited: 1 } && b.Kills == 1 && a.Kills == 0, "one judged DCS gone, the other still stuck: that one is ended");
                // A dedicated server and another session's DCS are neither judged nor a restart, and never ended.
                var d = new FakeDcsEntry(FakeDcsEntry.NoProcess + 5003, session, started: 4); var server = new FakeDcsEntry(FakeDcsEntry.NoProcess + 5100, session, commandLine: "DCS.exe --server --norender", started: 5); var other = new FakeDcsEntry(FakeDcsEntry.NoProcess + 5101, session + 1, started: 6);
                list = [d, server, other];
                Require(DcsProcess.Instances().SequenceEqual([new DcsInstance(FakeDcsEntry.NoProcess + 5003, 4)]) && DcsProcess.EndStuck([new(FakeDcsEntry.NoProcess + 5003, 4)]) is { Ended: 1, Restarted: false } && d.Kills == 1 && server.Kills == 0 && other.Kills == 0, "only this session's game DCS");
                // An unreadable start time (0) is matched by the id alone.
                Require(new DcsInstance(1, 0).Same(new(1, 5)) && new DcsInstance(1, 5).Same(new(1, 0)) && !new DcsInstance(1, 4).Same(new(1, 5)) && !new DcsInstance(2, 5).Same(new(1, 5)), "start times");
                // Real start ticks are about 6.4e17, past JavaScript's 53-bit integers: they go to the page as a string and come back exact.
                {
                    const long real = 639012345678901234;
                    var json = JsonData.Serialize(new { ids = new[] { new DcsInstance(4242, real) } });
                    var parsed = System.Text.Json.JsonSerializer.Deserialize<DcsInstance>("{\"Pid\":4242,\"StartTicks\":\"639012345678901234\"}");
                    Require(json.Contains("\"639012345678901234\"") && parsed!.StartTicks == real, "start ticks travel as a string: " + json);
                }
                // The elevated command gets the same instances and refuses the same way.
                Require(DcsInstance.ParseList("4242:100, 4243:0") is [{ Pid: 4242, StartTicks: 100 }, { Pid: 4243, StartTicks: 0 }] && DcsInstance.ParseList("4242") is null && DcsInstance.ParseList("-1:2") is null && DcsInstance.ParseList(null) is null, "the command line's list");
                var cli = Make("end-dcs-cli-judged/DcsVr.Cli.exe", "cli");
                Require(DcsProcess.ElevatedEndStart(Path.GetDirectoryName(cli), [new(4242, 100), new(4243, 0)])!.ArgumentList.SequenceEqual([DcsProcess.EndCommand, DcsProcess.InstancesOption, "4242:100,4243:0"]), "elevated end-dcs names them");
                Require(DcsProcess.ElevatedEndStart(Path.GetDirectoryName(cli))!.ArgumentList.SequenceEqual([DcsProcess.EndCommand]), "without them as before");
                var output = new StringWriter(); var late = new FakeDcsEntry(FakeDcsEntry.NoProcess + 4400, session, started: 7);
                list = [late];
                Require(DcsProcess.EndFromCommand(output, judged) == DcsProcess.RestartedCode && output.ToString().Contains(DcsProcess.RestartedMessage, StringComparison.Ordinal) && late.Kills == 0, "the elevated command ends nothing either");
                Require(DcsProcess.EndFailure(new(0, 1, 0), true, DcsProcess.RestartedCode) == DcsProcess.RestartedMessage, "and the app says so");
            }
            finally { DcsProcess.Source = source; DcsProcess.Provider = provider; DcsProcess.HealthProvider = health; DcsProcess.Ender = ender; DcsProcess.InstancesProvider = instances; }
        });
        Test("A stuck DCS is counted on the app's own clock, not by how often the page asks (GitHub #21)", () =>
        {
            var running = DcsProcess.Provider; var health = DcsProcess.HealthProvider;
            try
            {
                DcsProcess.Provider = () => [new(4242, null)]; DcsProcess.HealthProvider = () => DcsHealth.NoWindow;
                var now = DateTimeOffset.UnixEpoch;
                // What the page alone gives: it asks, the window is minimised for minutes, it asks again. Every look starts the
                // count again, so a pilot who looks now and then is never told.
                var page = new DcsStuckTracker();
                for (var look = 0; look < 5; look++) Require(page.Update(DcsHealth.NoWindow, now + TimeSpan.FromMinutes(3 * look)) is null, "the page's looks alone never add up");
                // The watch reads in between, with nobody asking.
                using var watch = new DcsStuckWatch(Timeout.InfiniteTimeSpan, () => now);
                Require(watch.Read() is null && watch.Last is null, "not at the first reading");
                for (var elapsed = TimeSpan.Zero; elapsed < DcsStuckTracker.NoWindowPatience; elapsed += DcsStuckWatch.Interval) { now += DcsStuckWatch.Interval; watch.Read(); }
                Require(watch.Last == DcsHealth.NoWindow, "counted while the page was away");
                // The window comes back minutes later (the watch kept reading): the page's first question is answered at once.
                for (var away = 0; away < 30; away++) { now += DcsStuckWatch.Interval; watch.Read(); }
                now += TimeSpan.FromSeconds(1); Require(watch.Read(true) == DcsHealth.NoWindow && watch.Last == DcsHealth.NoWindow, "told at the first look");
                // A reading may wait 5 seconds for a DCS that does not answer: the readings still are one stretch.
                Require(DcsStuckWatch.Interval + TimeSpan.FromSeconds(5) < DcsStuckTracker.MaxGap);
                // Healthy, or gone, clears it at the next reading; a DCS known to be gone is not asked.
                DcsProcess.HealthProvider = () => DcsHealth.Healthy; now += TimeSpan.FromSeconds(4);
                Require(watch.Read(true) is null && watch.Last is null, "a DCS that answers again clears it");
                DcsProcess.HealthProvider = () => throw new InvalidOperationException("not asked");
                Require(watch.Read(false) is null, "no DCS, nothing read");
                DcsProcess.Provider = () => []; Require(watch.Read() is null && watch.Last is null, "the watch finds no DCS itself");
                // The timer: readings come without anyone calling, and a failed one does not stop the next.
                var reads = 0; DcsProcess.Provider = () => [new(4242, null)];
                DcsProcess.HealthProvider = () => Interlocked.Increment(ref reads) == 1 ? throw new InvalidOperationException("one bad reading") : DcsHealth.NoWindow;
                using var timed = new DcsStuckWatch(TimeSpan.FromMilliseconds(20));
                Require(SpinWait.SpinUntil(() => Volatile.Read(ref reads) >= 4, TimeSpan.FromSeconds(60)), "the watch reads on its own timer");
            }
            finally { DcsProcess.Provider = running; DcsProcess.HealthProvider = health; }
        });
        Test("A DCS that has exited but is still listed (OpenKneeboard holds a handle to it, GitHub #49) is not running", () =>
        {
            var (source, provider, health, ender) = (DcsProcess.Source, DcsProcess.Provider, DcsProcess.HealthProvider, DcsProcess.Ender);
            try
            {
                // The real readers, over a fake process list.
                DcsProcess.Provider = DcsProcess.ReadRunning; DcsProcess.HealthProvider = DcsProcess.ReadHealth; DcsProcess.Ender = DcsProcess.EndProcesses;
                int session; using (var self = Process.GetCurrentProcess()) session = self.SessionId;
                var gameWindow = new DcsWindow("DCS", "Digital Combat Simulator", true);
                FakeDcsEntry[] list = [];
                DcsProcess.Source = () => list;
                // The reporter's case: DCS exited, the entry stays (no threads, no window, exit code set).
                var zombie = new FakeDcsEntry(FakeDcsEntry.NoProcess + 4242, session, exited: true);
                list = [zombie];
                Require(!DcsProcess.AnyRunning() && !DcsProcess.AnyRunningHere() && DcsProcess.Running().Count == 0, "an exited DCS is not running");
                Require(DcsProcess.Health() == DcsHealth.NotRunning && zombie.WindowReads == 0, "nor read as a DCS with no window");
                Require(zombie.Disposed == 4, "the listing is disposed after every reading");
                using (var watch = new DcsStuckWatch(Timeout.InfiniteTimeSpan, () => DateTimeOffset.UnixEpoch))
                    Require(watch.Read() is null && watch.Last is null, "the stuck watch never offers it");
                Require(new DcsStuckTracker().Update(DcsHealth.NotRunning, DateTimeOffset.UnixEpoch) is null);
                // End DCS on it (the page offered it just before DCS exited): nothing is killed, and it is said plainly.
                var result = DcsProcess.EndStuck();
                Require(result is { Ended: 0, Denied: 0, Lingering: 0, Exited: 1, OnlyExited: true } && zombie.Kills == 0, "End DCS does not try to end an exited DCS");
                Require(DcsProcess.EndFailure(result!, DcsProcess.AnyRunningHere()) is null && DcsProcess.EndedMessage(result!) == "DCS had already closed.", "and reports that DCS had already exited");
                var output = new StringWriter();
                Require(DcsProcess.EndFromCommand(output) == DcsProcess.EndedCode && output.ToString().Contains("already exited: 1", StringComparison.Ordinal), "the elevated command says the same");
                Require(DcsProcess.EndedMessage(new(1, 0, 0)) == "DCS ended.", "a real end is said as before");
                // A live DCS with no window (what ending it from Task Manager's app list leaves, GitHub #21) is still offered.
                var noWindow = new FakeDcsEntry(FakeDcsEntry.NoProcess + 4243, session);
                list = [noWindow];
                Require(DcsProcess.AnyRunning() && DcsProcess.Health() == DcsHealth.NoWindow, "a live DCS with no window is still seen");
                var ended = DcsProcess.EndStuck();
                Require(ended is { Ended: 1, Exited: 0 } && noWindow.Kills == 1 && DcsProcess.EndedMessage(ended!) == "DCS ended.", "and ended");
                // Next to an exited one (the last flight's), the new DCS is the one read.
                list = [new FakeDcsEntry(FakeDcsEntry.NoProcess + 4242, session, exited: true), new FakeDcsEntry(FakeDcsEntry.NoProcess + 4244, session, window: gameWindow)];
                Require(DcsProcess.Running().Single().Pid == FakeDcsEntry.NoProcess + 4244 && DcsProcess.Health() == DcsHealth.Healthy, "the flying DCS next to an exited one is healthy");
                list = [new FakeDcsEntry(FakeDcsEntry.NoProcess + 4242, session, exited: true), new FakeDcsEntry(FakeDcsEntry.NoProcess + 4245, session)];
                Require(DcsProcess.Health() == DcsHealth.NoWindow, "and a stuck one next to it still stuck");
                // A crash window (GitHub #21) is still told apart, also next to an exited DCS.
                var crashed = new FakeDcsEntry(FakeDcsEntry.NoProcess + 4246, session, window: new("#32770", "DCS Crash", true));
                list = [new FakeDcsEntry(FakeDcsEntry.NoProcess + 4242, session, exited: true), crashed];
                Require(DcsProcess.AnyRunning() && DcsProcess.Health() == DcsHealth.Crashed, "a crash window is still a crash");
                // A DCS Windows refuses to end is counted as before; one that cannot be read at all counts as running (session -1).
                list = [new FakeDcsEntry(FakeDcsEntry.NoProcess + 4247, session, refuse: true)];
                Require(DcsProcess.EndAll() is { Denied: 1, Ended: 0, Exited: 0 }, "a refusal is still a refusal");
                list = [new FakeDcsEntry(FakeDcsEntry.NoProcess + 4248, -1)];
                Require(DcsProcess.AnyRunning() && DcsProcess.Health() == DcsHealth.Healthy, "an unreadable DCS is running but not judged");
                list = [];
                Require(!DcsProcess.AnyRunning() && DcsProcess.Health() == DcsHealth.NotRunning);
            }
            finally { DcsProcess.Source = source; DcsProcess.Provider = provider; DcsProcess.HealthProvider = health; DcsProcess.Ender = ender; }
            // The real check on a real process opened as the app opens DCS (found by id, not started by it), read before and
            // after it exits while a handle to it stays open, as OpenKneeboard keeps one to DCS.
            using var child = Process.Start(new ProcessStartInfo(Path.Combine(Environment.SystemDirectory, "cmd.exe"), "/d /c set /p line=") { UseShellExecute = false, CreateNoWindow = true, RedirectStandardInput = true })!;
            using var found = Process.GetProcessById(child.Id);
            Require(!DcsProcess.HasExited(found), "a running process does not read as exited");
            child.StandardInput.Close(); Require(child.WaitForExit(10000), "the child exits");
            Require(DcsProcess.HasExited(found), "an exited process whose handle is still open reads as exited");
        });
        Test("A DCS.exe started as a dedicated server is not DCS running and is never ended (GitHub #62)", () =>
        {
            // The command line: --server/-server/--norender/-norender, any case, and -w as the Saved Games folder.
            Require(DcsProcess.ParseCommandLine("\"C:\\Program Files\\Eagle Dynamics\\DCS World\\bin\\DCS.exe\" --server --norender -w DCS_Server") == new DcsCommandLine(true, "DCS_Server"), "the reporter's server");
            Require(DcsProcess.ParseCommandLine("DCS.exe -SERVER") is { Server: true, SavedGames: null } && DcsProcess.ParseCommandLine("DCS.exe --norender") is { Server: true }
                && DcsProcess.ParseCommandLine("DCS.exe -w \"DCS Server 2\" -server") == new DcsCommandLine(true, "DCS Server 2"), "other spellings, a quoted folder");
            Require(DcsProcess.ParseCommandLine("\"C:\\DCS World\\bin\\DCS.exe\" --force_enable_VR -w DCS_VR") == new DcsCommandLine(false, "DCS_VR") && DcsProcess.ParseCommandLine("\"C:\\server-tools\\DCS.exe\"") is { Server: false }
                && DcsProcess.ParseCommandLine("DCS.exe --servers") is { Server: false } && DcsProcess.ParseCommandLine(null) is null && DcsProcess.ParseCommandLine("  ") is null, "a game DCS, a path that only looks like it, no command line");
            var (source, provider, health, ender) = (DcsProcess.Source, DcsProcess.Provider, DcsProcess.HealthProvider, DcsProcess.Ender);
            try
            {
                DcsProcess.Provider = DcsProcess.ReadRunning; DcsProcess.HealthProvider = DcsProcess.ReadHealth; DcsProcess.Ender = DcsProcess.EndProcesses;
                int session; using (var self = Process.GetCurrentProcess()) session = self.SessionId;
                FakeDcsEntry[] list = [];
                DcsProcess.Source = () => list;
                // Only the server (no window: it renders nothing): DCS is not running, nothing to judge or end.
                var server = new FakeDcsEntry(FakeDcsEntry.NoProcess + 5000, session, commandLine: "\"C:\\DCS World\\bin\\DCS.exe\" --server --norender -w DCS_Server");
                list = [server];
                Require(!DcsProcess.AnyRunning() && !DcsProcess.AnyRunningHere() && DcsProcess.Health() == DcsHealth.NotRunning && server.WindowReads == 0, "a server alone is not DCS running");
                Require(DcsProcess.EndAll() is { Ended: 0, Denied: 0, Lingering: 0, Exited: 0 } && server.Kills == 0, "End DCS leaves the server alone");
                Require(DcsProcess.ReadServers().Single() is { Pid: FakeDcsEntry.NoProcess + 5000, Name: DcsProcess.ServerName, SavedGames: "DCS_Server", Server: true, FileName: "DCS.exe" }, "listed as a dedicated server with its -w folder");
                // Next to the pilot's DCS: the game is the one seen, judged and ended.
                var game = new FakeDcsEntry(FakeDcsEntry.NoProcess + 5001, session, window: new DcsWindow("DCS", "Digital Combat Simulator", true), commandLine: "\"C:\\DCS World\\bin\\DCS.exe\" -w DCS_VR");
                list = [server, game];
                Require(DcsProcess.Running().Single().Pid == FakeDcsEntry.NoProcess + 5001 && DcsProcess.Health() == DcsHealth.Healthy && DcsProcess.ReadServers().Single().Pid == FakeDcsEntry.NoProcess + 5000, "the game next to the server");
                Require(DcsProcess.EndAll() is { Ended: 1 } && game.Kills == 1 && server.Kills == 0, "End DCS ends the game only");
                // A command line that cannot be read (an elevated or another user's DCS): DCS running, as before.
                var unreadable = new FakeDcsEntry(FakeDcsEntry.NoProcess + 5002, session);
                list = [unreadable];
                Require(DcsProcess.AnyRunning() && DcsProcess.ReadServers().Count == 0, "unreadable: counted as DCS running");
                // An exited server is not listed at all.
                list = [new FakeDcsEntry(FakeDcsEntry.NoProcess + 5003, session, exited: true, commandLine: "DCS.exe --server")];
                Require(!DcsProcess.AnyRunning() && DcsProcess.ReadServers().Count == 0, "an exited server is gone");
            }
            finally { DcsProcess.Source = source; DcsProcess.Provider = provider; DcsProcess.HealthProvider = health; DcsProcess.Ender = ender; }
            // EnsureDcsClosed: the server blocks only writes into its bin folder and its own -w Saved Games folder.
            var bin = Path.GetDirectoryName(Make("server-62/game/bin/DCS.exe", "fixture"))!;
            var managed = Path.Combine(root, "server-62/managed");
            var pilotOptions = Path.Combine(SystemPaths.DefaultSavedGames, "DCS_VR", "Config", "options.lua");
            var serverOptions = Path.Combine(SystemPaths.DefaultSavedGames, "DCS_Server", "Config", "options.lua");
            var (helpers, running) = (DcsProcess.HelperProvider, DcsProcess.Provider);
            void Refused(Action action, Func<string, bool> message) { try { action(); } catch (InvalidOperationException e) { Require(message(e.Message), e.Message); return; } throw new Exception("not refused"); }
            try
            {
                DcsProcess.Provider = () => [];
                DcsProcess.HelperProvider = () => [new(5000, DcsProcess.ServerName, Path.Combine(bin, "DCS.exe"), "DCS_Server")];
                ControlService.EnsureDcsClosed([Path.Combine(bin, "DCS.exe"), pilotOptions], managed, writes: () => [pilotOptions, Path.Combine(managed, "layer.dll")]);
                Refused(() => ControlService.EnsureDcsClosed([Path.Combine(bin, "DCS.exe")], managed, writes: () => [Path.Combine(bin, "nvngx_dlssnr.dll")]),
                    m => m.StartsWith("DCS.exe (DCS's dedicated server) is running", StringComparison.Ordinal) && m.Contains("bin folder"));
                Refused(() => ControlService.EnsureDcsClosed([serverOptions], managed, writes: () => [serverOptions]),
                    m => m.Contains("Saved Games folder DCS_Server"));
                // Without -w the server uses the install's default Saved Games folder (REVIEW_R1 #6): Saved Games\DCS, or
                // DCS.<variant> from dcs_variant.txt. A write there waits; another folder (DCS_Server, the pilot's -w) does not.
                DcsProcess.HelperProvider = () => [new(5000, DcsProcess.ServerName, Path.Combine(bin, "DCS.exe"))];
                ControlService.EnsureDcsClosed([serverOptions], managed, writes: () => [serverOptions]);
                var defaultOptions = Path.Combine(SystemPaths.DefaultSavedGames, "DCS", "Config", "options.lua");
                Refused(() => ControlService.EnsureDcsClosed([defaultOptions], managed, writes: () => [defaultOptions]), m => m.Contains("Saved Games folder DCS,"));
                var variantFile = Path.Combine(Path.GetDirectoryName(bin)!, "dcs_variant.txt");
                File.WriteAllText(variantFile, "openbeta");
                try
                {
                    var betaOptions = Path.Combine(SystemPaths.DefaultSavedGames, "DCS.openbeta", "Config", "options.lua");
                    Refused(() => ControlService.EnsureDcsClosed([betaOptions], managed, writes: () => [betaOptions]), m => m.Contains("Saved Games folder DCS.openbeta"));
                    ControlService.EnsureDcsClosed([defaultOptions], managed, writes: () => [defaultOptions]);
                }
                finally { File.Delete(variantFile); }
                // DCS_server.exe (its own folder, not known here): only its bin folder waits, as before.
                DcsProcess.HelperProvider = () => [new(5000, "DCS_server", Path.Combine(bin, "DCS_server.exe"))];
                ControlService.EnsureDcsClosed([defaultOptions], managed, writes: () => [defaultOptions]);
                DcsProcess.HelperProvider = () => [new(5000, DcsProcess.ServerName, Path.Combine(bin, "DCS.exe"))];
                Require(DcsProcess.HelperCheck(DcsProcess.HelperProvider().Single()).StartsWith("DCS.exe (DCS's dedicated server) is running. Launch DCS works next to it", StringComparison.Ordinal));
            }
            finally { DcsProcess.HelperProvider = helpers; DcsProcess.Provider = running; }
        });
        Test("A running DCS is held by one handle that closes the moment it exits", () =>
        {
            var ping = Path.Combine(Environment.SystemDirectory, "PING.EXE");
            if (!File.Exists(ping)) { Skip("no PING.EXE"); return; }
            using var process = Process.Start(new ProcessStartInfo(ping, "-n 30 127.0.0.1") { CreateNoWindow = true, UseShellExecute = false, RedirectStandardOutput = true })!;
            try
            {
                DcsProcess.Hold(process.Id);
                Require(DcsProcess.Holding, "held while it runs");
                process.Kill(); process.WaitForExit();
                var deadline = DateTime.UtcNow.AddSeconds(60);
                while (DcsProcess.Holding && DateTime.UtcNow < deadline) Thread.Sleep(20);
                Require(!DcsProcess.Holding, "released at exit");
            }
            finally { if (!process.HasExited) process.Kill(); }
        });
        Test("DCS-running guard compares canonical paths through junctions, Saved Games and the managed folder", () =>
        {
            var install = PathPolicy.UnderRoot(root, "guard/install/DCS World"); Directory.CreateDirectory(Path.Combine(install, "bin"));
            var link = PathPolicy.UnderRoot(root, "guard/linked-dcs");
            using (var mklink = Process.Start(new ProcessStartInfo("cmd.exe") { ArgumentList = { "/c", "mklink", "/J", link, install }, UseShellExecute = false, CreateNoWindow = true, RedirectStandardOutput = true })!)
            { mklink.StandardOutput.ReadToEnd(); mklink.WaitForExit(); }
            var savedGames = PathPolicy.UnderRoot(root, "guard/Saved Games"); var managed = PathPolicy.UnderRoot(root, "guard/state/managed");
            Directory.CreateDirectory(Path.Combine(savedGames, "DCS.openbeta", "Config")); Directory.CreateDirectory(managed);
            var sg = new[] { savedGames };
            Require(Directory.Exists(Path.Combine(link, "bin")), "junction created");
            Require(ControlService.UsedByRunningDcs(Path.Combine(link, "bin", "dxgi.dll"), install, sg, managed), "a file reached through a junction is inside the running install");
            Require(ControlService.UsedByRunningDcs(Path.Combine(install, "bin", "dxgi.dll"), link, sg, managed), "the running install seen through a junction");
            Require(ControlService.UsedByRunningDcs(Path.Combine(savedGames, "DCS.openbeta", "Config", "options.lua"), install, sg, managed));
            Require(ControlService.UsedByRunningDcs(Path.Combine(managed, "cheeky", "dxgi.dll"), install, sg, managed), "managed components are in use while DCS runs");
            Require(!ControlService.UsedByRunningDcs(Path.Combine(savedGames, "Other", "file.txt"), install, sg, managed));
            Require(!ControlService.UsedByRunningDcs(PathPolicy.UnderRoot(root, "guard/fixture/options.lua"), install, sg, managed), "fixture files elsewhere stay allowed");
            Require(!ControlService.UsedByRunningDcs(install + "-other\\bin\\DCS.exe", install, sg, managed), "a sibling with a common prefix is not inside");
            Directory.Delete(link); // removes the junction only
        });
        Test("A running DCS refuses Apply and Restore for its files; none running, or files elsewhere, are allowed", () =>
        {
            var install = PathPolicy.UnderRoot(root, "running-dcs/DCS World"); var exe = Make("running-dcs/DCS World/bin/DCS.exe", "fixture");
            var managed = PathPolicy.UnderRoot(root, "running-dcs/state/managed"); var elsewhere = PathPolicy.UnderRoot(root, "running-dcs/elsewhere/file.txt");
            var previous = DcsProcess.Provider;
            try
            {
                ControlService.EnsureDcsClosed([Path.Combine(install, "bin", "dxgi.dll")], managed); // the test seam: none running
                DcsProcess.Provider = () => [new(4242, exe)];
                Require(DcsProcess.AnyRunning());
                Throws<InvalidOperationException>(() => ControlService.EnsureDcsClosed([Path.Combine(install, "bin", "dxgi.dll")], managed));
                Throws<InvalidOperationException>(() => ControlService.EnsureDcsClosed([Path.Combine(managed, "cheeky", "dxgi.dll")], managed));
                Throws<InvalidOperationException>(() => ControlService.EnsureDcsClosed(null, managed));
                ControlService.EnsureDcsClosed([elsewhere], managed);
                DcsProcess.Provider = () => [new(4242, null)]; // location unreadable: any DCS blocks
                Throws<InvalidOperationException>(() => ControlService.EnsureDcsClosed([elsewhere], managed));
            }
            finally { DcsProcess.Provider = previous; }
        });
        Test("DcsStuckWatch reads the processes once per reading", () =>
        {
            var (source, provider, health) = (DcsProcess.Source, DcsProcess.Provider, DcsProcess.HealthProvider);
            var listings = 0;
            try
            {
                DcsProcess.Source = () => { listings++; return []; };
                DcsProcess.Provider = DcsProcess.ReadRunning; DcsProcess.HealthProvider = DcsProcess.ReadHealth;
                using var watch = new DcsStuckWatch(Timeout.InfiniteTimeSpan);
                Require(watch.Read() is null && listings == 1, $"{listings} listings for one reading");
                // Readers replaced (tests, the page's own answer): as before, running first.
                DcsProcess.Provider = () => []; DcsProcess.HealthProvider = () => DcsHealth.NoWindow;
                Require(watch.Read() is null, "not running: no health asked");
            }
            finally { (DcsProcess.Source, DcsProcess.Provider, DcsProcess.HealthProvider) = (source, provider, health); }
        });
        Test("DcsStuckWatch asks the held DCS's window and lists no processes while it answers", () =>
        {
            var ping = Path.Combine(Environment.SystemDirectory, "PING.EXE");
            if (!File.Exists(ping)) { Skip("no PING.EXE"); return; }
            var (source, provider, health, heldEntry) = (DcsProcess.Source, DcsProcess.Provider, DcsProcess.HealthProvider, DcsProcess.HeldEntry);
            using var process = Process.Start(new ProcessStartInfo(ping, "-n 30 127.0.0.1") { CreateNoWindow = true, UseShellExecute = false, RedirectStandardOutput = true })!;
            try
            {
                int session; using (var self = Process.GetCurrentProcess()) session = self.SessionId;
                var listings = 0; DcsWindow? window = new("DCS", "Digital Combat Simulator", true);
                DcsProcess.Source = () => { listings++; return []; };
                DcsProcess.Provider = DcsProcess.ReadRunning; DcsProcess.HealthProvider = DcsProcess.ReadHealth;
                DcsProcess.Hold(process.Id); Require(DcsProcess.Holding, "held");
                DcsProcess.HeldEntry = () => new FakeDcsEntry(process.Id, session, window: window);
                for (var i = 0; i < 3; i++) Require(DcsProcess.HealthIfRunning() == DcsHealth.Healthy, "a held DCS with a healthy window is healthy");
                Require(listings == 0, $"{listings} process listings while the held DCS answers");
                // Its window stops answering: the processes are listed, as before.
                window = new("DCS", "Digital Combat Simulator", false);
                DcsProcess.HealthIfRunning(); Require(listings == 1, "a window that does not answer is judged from a listing");
            }
            finally { (DcsProcess.Source, DcsProcess.Provider, DcsProcess.HealthProvider, DcsProcess.HeldEntry) = (source, provider, health, heldEntry); if (!process.HasExited) process.Kill(); }
        });
        Test("Stuck watch: the held DCS's session is read once, not at every reading", () =>
        {
            var ping = Path.Combine(Environment.SystemDirectory, "PING.EXE");
            if (!File.Exists(ping)) { Skip("no PING.EXE"); return; }
            var (source, provider, health, reader) = (DcsProcess.Source, DcsProcess.Provider, DcsProcess.HealthProvider, DcsProcess.SessionReader);
            using var process = Process.Start(new ProcessStartInfo(ping, "-n 30 127.0.0.1") { CreateNoWindow = true, UseShellExecute = false, RedirectStandardOutput = true })!;
            try
            {
                using (var self = Process.GetCurrentProcess()) Require(DcsProcess.ReadSession(self) == self.SessionId, "the session as Process.SessionId says");
                var reads = 0;
                DcsProcess.SessionReader = p => { reads++; return DcsProcess.ReadSession(p); };
                DcsProcess.Source = () => []; DcsProcess.Provider = DcsProcess.ReadRunning; DcsProcess.HealthProvider = DcsProcess.ReadHealth;
                // An earlier test's process may still be held for a moment, until its exit is seen.
                for (var i = 0; i < 1200 && DcsProcess.HeldEntry()?.Pid != process.Id; i++) { DcsProcess.Hold(process.Id); Thread.Sleep(50); }
                Require(DcsProcess.HeldEntry()?.Pid == process.Id, "held");
                // PING has no window: each reading asks the held one, then lists (none here).
                for (var i = 0; i < 4; i++) DcsProcess.HealthIfRunning();
                Require(reads == 1, $"session read {reads} times in 4 readings");
                using var entry = DcsProcess.HeldEntry()!;
                using (var self = Process.GetCurrentProcess()) Require(entry.SessionId == self.SessionId, "the held DCS's session");
            }
            finally { (DcsProcess.Source, DcsProcess.Provider, DcsProcess.HealthProvider, DcsProcess.SessionReader) = (source, provider, health, reader); if (!process.HasExited) process.Kill(); }
        });
        Test("Stuck watch: a window's title is read only for the crash dialog's class, with the same verdicts", () =>
        {
            foreach (var windowClass in new[] { "DCS", "#32770", null, "Edit" })
                foreach (var title in new[] { null, "DCS Crash", "DCS failure (report)", "dcs crash", "Digital Combat Simulator", "" })
                    foreach (var responding in new[] { true, false })
                        Require(DcsProcess.Classify(windowClass, DcsProcess.ReadsTitle(windowClass) ? title : null, responding) == DcsProcess.Classify(windowClass, title, responding), $"{windowClass}/{title}/{responding}");
            Require(DcsProcess.ReadsTitle("#32770") && !DcsProcess.ReadsTitle("DCS") && !DcsProcess.ReadsTitle(null), "only the dialog's class");
        });
        Test("Stuck watch: each reading says whether DCS runs", () =>
        {
            var (provider, health) = (DcsProcess.Provider, DcsProcess.HealthProvider);
            try
            {
                DcsProcess.HealthProvider = () => DcsHealth.Healthy;
                using var watch = new DcsStuckWatch(Timeout.InfiniteTimeSpan);
                var told = new List<bool>(); watch.RunningRead += told.Add;
                watch.Read(true); watch.Read(false);
                DcsProcess.Provider = () => [new(4242, "DCS.exe")]; watch.Read();
                DcsProcess.Provider = () => []; watch.Read();
                Require(told.SequenceEqual([true, false, true, false]), string.Join(",", told));
            }
            finally { (DcsProcess.Provider, DcsProcess.HealthProvider) = (provider, health); }
        });
    }
}
