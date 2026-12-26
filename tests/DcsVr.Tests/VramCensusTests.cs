using DcsVr.Core;

namespace DcsVr.Tests;

/// <summary>The pre-flight video memory line (VramCensusReader, VRAM audit 2026-12-07 item B): thresholds, who is named,
/// grouping, the restart note and the wording, from fake censuses only. One read-only census of the build machine checks
/// that the D3DKMT query answers without administrator rights; it never asserts what runs there.</summary>
static class VramCensusTests
{
    const long MiB = 1024L * 1024, GiB = 1024 * MiB;
    const int Self = 100, Session = 1;

    static BoostProcessFact P(int pid, string name, int parent = 1, int session = Session) => new(pid, name, parent, true, session);

    /// <summary>The audit's idle PC (vramsnap, 2026-12-07): a browser, dwm, Discord and the headset software.</summary>
    static readonly BoostProcessFact[] Pc =
    [
        P(1, "explorer.exe"), P(Self, "DcsControl.exe"), P(101, "msedgewebview2.exe", Self), P(102, "msedgewebview2.exe", 101),
        P(10, "msedge.exe"), P(11, "msedge.exe", 10), P(20, "dwm.exe", session: Session), P(30, "Discord.exe"), P(31, "Discord.exe", 30),
        P(40, "pi_server.exe", session: 0), P(41, "PimaxClient.exe"), P(50, "NVDisplay.Container.exe", session: 0), P(60, "Spotify.exe"),
        P(70, "vrcompositor.exe"), P(80, "notepad.exe"),
    ];

    static VramCensus Census(Dictionary<int, long> charged, long resident, Dictionary<int, long>? counters = null, HashSet<int>? denied = null, BoostProcessFact[]? pc = null) =>
        VramCensusReader.Build(new BoostSnapshot(pc ?? Pc, null, Session), resident, charged, denied ?? [], counters, Self);

    public static void Register(Action<string, Action> test, Action<bool, string> require)
    {
        test("Pre-flight VRAM line: names the programs to close, keeps dwm, headset, services and DCS Control in the total only", () =>
        {
            // msedge 0.9 over two processes, Discord 0.5, Spotify 0.2; dwm 0.8 and pi_server 0.6 (services, from the counter).
            var census = Census(new()
            {
                [10] = 700 * MiB, [11] = 222 * MiB, [30] = 400 * MiB, [31] = 112 * MiB, [60] = 205 * MiB, [80] = 20 * MiB,
                [Self] = 60 * MiB, [101] = 150 * MiB, [102] = 0, [41] = 300 * MiB, [70] = 0, [1] = 90 * MiB,
            }, resident: 5 * GiB, counters: new() { [20] = 820 * MiB, [40] = 600 * MiB, [50] = 30 * MiB }, denied: [20, 40, 50]);
            var line = VramCensusReader.Line(census);
            require(line == "Video memory: msedge 0.9, Discord 0.5, Spotify 0.2 GB can be closed (3.6 GB held outside DCS).", "the line, largest three, grouped by name: " + line);
            var kinds = census.Holders.ToDictionary(h => h.Pid, h => h.Kind);
            require(kinds[20] == VramHolderKind.Windows && kinds[1] == VramHolderKind.Windows, "dwm and explorer are Windows");
            require(kinds[40] == VramHolderKind.Headset && kinds[41] == VramHolderKind.Headset, "the Pimax runtime and client are headset software");
            require(kinds[50] == VramHolderKind.Service, "a session 0 process is a service");
            require(kinds[Self] == VramHolderKind.Own && kinds[101] == VramHolderKind.Own, "DCS Control and its WebView2 helpers are its own");
            require(census.Read == 12 && census.FromCounters == 3, "12 read with D3DKMT, 3 from the counter");
            require(census.UnchargedBytes == 5 * GiB - census.Holders.Sum(h => h.Bytes), "uncharged = resident minus every holder");
            require(!census.Holders.Any(h => h.Bytes == 0), "processes holding nothing are left out");
            // The app log's line (app.log goes into public diagnostic packages): totals by kind, no program's name.
            var summary = VramCensusReader.Summary(census);
            require(summary == "others 3.6 GB, resident 5.0 GB, uncharged 1.4 GB; DCS 0 MB, headset software 900 MB, Windows 910 MB, services 30 MB, "
                + "DCS Control 210 MB, virtual machine 0 MB, other programs 1659 MB; counter reads 1450 MB, counted 1450 MB; read 12, from counters 3", summary);
            require(!new[] { "msedge", "Discord", "Spotify", "notepad", "dwm", "pi_server", "NVDisplay", "explorer" }.Any(n => summary.Contains(n, StringComparison.OrdinalIgnoreCase)), "no program named: " + summary);
        });

        test("Pimax Home is part of the headset software: the video memory line never offers it as a program to close", () =>
        {
            var census = Census(new() { [42] = 1500 * MiB, [10] = 1600 * MiB }, resident: 4 * GiB, pc: [.. Pc, P(42, "PimaxHome-Win64-Shipping.exe")]);
            require(census.Holders.Single(h => h.Pid == 42).Kind == VramHolderKind.Headset, "headset software, not a program");
            require(VramCensusReader.Line(census) is { } line && line.Contains("msedge") && !line.Contains("PimaxHome", StringComparison.OrdinalIgnoreCase), "not in the line: " + VramCensusReader.Line(census));
        });

        test("Free VRAM's figure never exceeds the card: exact reads as they are, a counter read capped at what they leave", () =>
        {
            // dwm's counter once said 74 GB on a 32 GB card (shared surfaces charged to every process holding them).
            var per = VramCensusReader.PerProcess(Census(new() { [10] = 700 * MiB, [30] = 400 * MiB }, resident: 5 * GiB, counters: new() { [20] = 74 * GiB, [60] = 300 * MiB }, denied: [20, 60]));
            require(per[10] == 700 * MiB && per[30] == 400 * MiB && per[60] == 300 * MiB, "exact reads and a small counter read stay");
            require(per[20] == 5 * GiB - 1100 * MiB && !per.ContainsKey(80), "dwm capped at the rest; nothing for a process that holds nothing");
        });

        test("Pre-flight VRAM line: nothing below 1.5 GB to close, nothing without a program to close, DCS never counted", () =>
        {
            require(VramCensusReader.Line(null) is null, "no census, no line");
            var below = Census(new() { [10] = 1000 * MiB, [30] = 500 * MiB }, resident: 4 * GiB);
            require(VramCensusReader.Line(below) is null, "1.46 GB: no line");
            var at = Census(new() { [10] = 1024 * MiB, [30] = 512 * MiB }, resident: 2 * GiB);
            require(VramCensusReader.Line(at) == "Video memory: msedge 1.0, Discord 0.5 GB can be closed (1.5 GB held outside DCS).", "exactly 1.5 GB to close: the line");
            // Only Windows, the headset and DCS Control: nothing to close, so nothing said.
            var noProgram = Census(new() { [1] = 400 * MiB, [41] = 900 * MiB, [101] = 400 * MiB, [80] = 40 * MiB }, resident: 4 * GiB);
            require(VramCensusReader.Line(noProgram) is null, "1.7 GB but no program from 0.1 GB: no line");
            // The threshold counts only what can be closed (audit 2026-12-08, F2): the headset software, dwm and DCS Control's
            // own WebView2 holding 3.6 GB with Spotify 0.4 GB make no line.
            var notClosable = Census(new() { [41] = 1200 * MiB, [60] = 400 * MiB, [101] = 1000 * MiB }, resident: 4 * GiB, counters: new() { [20] = 1024 * MiB }, denied: [20]);
            require(notClosable.OthersBytes == 3624 * MiB && VramCensusReader.Line(notClosable) is null, "3.5 GB outside DCS, 0.4 GB to close: no line");
            var one = Census(new() { [41] = 1200 * MiB, [60] = 1600 * MiB }, resident: 3 * GiB);
            require(VramCensusReader.Line(one) == "Video memory: Spotify 1.6 GB can be closed (2.7 GB held outside DCS).", "one program: " + VramCensusReader.Line(one));
            // DCS itself (a census taken while it runs) is neither in the total nor named.
            var dcs = Census(new() { [90] = 12 * GiB, [60] = 400 * MiB }, resident: 14 * GiB, pc: [.. Pc, P(90, "DCS.exe")]);
            require(dcs.OthersBytes == 400 * MiB && VramCensusReader.Line(dcs) is null, "DCS is not another program");
            // Another signed-in user's program is not this pilot's to close.
            var other = Census(new() { [95] = 2 * GiB }, resident: 4 * GiB, pc: [.. Pc, P(95, "chrome.exe", session: 2)]);
            require(other.Holders.Single().Kind == VramHolderKind.Service && VramCensusReader.Line(other) is null, "another session's program is never named");
        });

        test("Pre-flight VRAM line: the restart note from 1.5 GB nobody is charged for, never when a process could not be read", () =>
        {
            var charged = new Dictionary<int, long> { [10] = 1200 * MiB, [30] = 600 * MiB };
            var note = VramCensusReader.Line(Census(charged, resident: 1800 * MiB + 1536 * MiB));
            require(note == "Video memory: msedge 1.2, Discord 0.6 GB can be closed (1.8 GB held outside DCS). Another 1.5 GB is held by Windows or the graphics driver; restarting the PC frees it.", "1.5 GB uncharged: the note: " + note);
            require(!VramCensusReader.Line(Census(charged, resident: 1800 * MiB + 1500 * MiB))!.Contains("restarting"), "1.46 GB uncharged: no note");
            // dwm could not be opened and the counter is unavailable: uncharged is unknown, so no note.
            var unknown = Census(charged, resident: 8 * GiB, counters: null, denied: [20]);
            require(unknown.UnchargedBytes is null && !VramCensusReader.Line(unknown)!.Contains("restarting"), "unknown uncharged: no note");
            require(VramCensusReader.Line(Census(new() { [10] = 200 * MiB }, resident: 6 * GiB)) is null, "uncharged alone never makes a line");
            require(VramCensusReader.Gb(1288490189) == "1.2" && VramCensusReader.Gb(0) == "0.0", "one decimal, invariant");
            var culture = Thread.CurrentThread.CurrentCulture;
            try { Thread.CurrentThread.CurrentCulture = new System.Globalization.CultureInfo("it-IT"); require(VramCensusReader.Gb(3 * GiB / 2) == "1.5", "a decimal point in any culture"); }
            finally { Thread.CurrentThread.CurrentCulture = culture; }
        });

        test("Pre-flight VRAM line: counter reads count only up to what the card holds and are never named", () =>
        {
            // This PC on 2026-12-08: the counter gave dwm.exe 74 GB on a 32 GB card, NVIDIA Overlay (elevated) 9 GB, and
            // Hyper-V's vmwp (its session unreadable) 21 GB; 24.6 GB resident, msedge read exactly.
            BoostProcessFact[] pc = [.. Pc, P(200, "NVIDIA Overlay.exe"), P(201, "vmwp.exe", session: -1)];
            var census = Census(new() { [10] = 341 * MiB, [30] = 200 * MiB }, resident: 25190 * MiB,
                counters: new() { [20] = 74346 * MiB, [200] = 9199 * MiB, [201] = 21254 * MiB }, denied: [20, 200, 201], pc: pc);
            require(census.OthersBytes == 25190 * MiB && census.UnchargedBytes == 0, "never more than the card holds; nothing left uncharged");
            require(census.Holders.Single(h => h.Pid == 201).Kind == VramHolderKind.VirtualMachine && census.Holders.Single(h => h.Pid == 200).Kind == VramHolderKind.Program, "vmwp is the virtual machine");
            require(VramCensusReader.Line(census) == "Video memory: WSL or a virtual machine 20.8, msedge 0.3, Discord 0.2 GB can be closed (24.6 GB held outside DCS).",
                "exact reads and the virtual machine are named, never a counter-read program (NVIDIA Overlay): " + VramCensusReader.Line(census));
        });

        test("Pre-flight VRAM line: WSL or a virtual machine, its counter capped at what the card holds, with wsl --shutdown only while WSL runs", () =>
        {
            // vmwp's counter says 30 GB on a card holding 8 GB, 1 GB of it read exactly: it counts at most the 7 GB left.
            BoostProcessFact[] vm = [.. Pc, P(201, "vmwp.exe", session: 0)];
            var capped = Census(new() { [10] = 1024 * MiB }, resident: 8 * GiB, counters: new() { [201] = 30 * GiB }, denied: [201], pc: vm);
            require(capped.VirtualMachineBytes == 7 * GiB && capped.OthersBytes == 8 * GiB && capped.UnchargedBytes == 0 && !capped.WslRunning, "capped at the rest of the card");
            require(VramCensusReader.Line(capped) == "Video memory: WSL or a virtual machine 7.0, msedge 1.0 GB can be closed (8.0 GB held outside DCS).", "another VM: no WSL hint: " + VramCensusReader.Line(capped));
            var wsl = Census(new() { [10] = 100 * MiB }, resident: 2200 * MiB, counters: new() { [201] = 2 * GiB }, denied: [201], pc: [.. vm, P(202, "vmmemWSL", session: 0)]);
            require(wsl.WslRunning && VramCensusReader.Line(wsl) == "Video memory: WSL or a virtual machine 2.0, msedge 0.1 GB can be closed (2.1 GB held outside DCS). wsl --shutdown closes WSL.",
                "WSL running: the hint: " + VramCensusReader.Line(wsl));
            // Only the virtual machine: it alone is something to close.
            var alone = Census(new(), resident: 3 * GiB, counters: new() { [201] = 2 * GiB }, denied: [201], pc: vm);
            require(VramCensusReader.Line(alone) == "Video memory: WSL or a virtual machine 2.0 GB can be closed (2.0 GB held outside DCS).", "the virtual machine alone: " + VramCensusReader.Line(alone));
        });

        test("Pre-flight VRAM census off the scan's path: no wait, one at a time, kept 30 s, dropped while DCS runs", () =>
        {
            var clock = new DateTime(2026, 12, 8, 16, 0, 0, DateTimeKind.Utc);
            var calls = 0; using var release = new ManualResetEventSlim(false);
            var census = Census(new() { [10] = 2 * GiB }, resident: 4 * GiB);
            var cache = new VramCensusCache(() => { Interlocked.Increment(ref calls); release.Wait(10000); return census; }, () => clock);
            // Not blocked: Refresh came back while the census is still held at its gate (no clock needed to tell).
            var first = cache.Refresh();
            require(!first.IsCompleted && cache.Census is null, "the scan goes on while the census is read");
            require(ReferenceEquals(cache.Refresh(), first), "a second scan waits for the same census, not a second one");
            release.Set(); require(first.Wait(10000) && first.Result == census && cache.Census == census, "it lands");
            clock += TimeSpan.FromSeconds(29);
            require(cache.Refresh() is { IsCompleted: true } kept && kept.Result == census && calls == 1, "kept below 30 s");
            clock += TimeSpan.FromSeconds(2);
            require(cache.Refresh().Wait(10000) && calls == 2, "read again from 30 s");
            // DCS starts while a census is read: it is dropped, and nothing is shown.
            clock += TimeSpan.FromSeconds(60); release.Reset();
            var late = cache.Refresh(); cache.Clear(); release.Set();
            require(late.Wait(10000) && late.Result is null && cache.Census is null, "a census that lands after DCS started is dropped");
            Exception? logged = null;
            var failing = new VramCensusCache(() => throw new InvalidOperationException("no adapter"), () => clock, e => logged = e);
            require(failing.Refresh().Wait(10000) && failing.Census is null && logged is InvalidOperationException { Message: "no adapter" }, "a census that fails leaves no line, and is logged");
        });

        test("Pre-flight VRAM line: read again while it is shown, so it goes once its programs are closed; without a line nothing is read", () =>
        {
            var clock = new DateTime(2026, 12, 26, 15, 0, 0, DateTimeKind.Utc); var calls = 0;
            var full = Census(new() { [10] = 2 * GiB }, resident: 4 * GiB); var closed = Census([], resident: 1 * GiB);
            var cache = new VramCensusCache(() => Interlocked.Increment(ref calls) == 1 ? full : closed, () => clock);
            cache.RefreshWhileShown(); require(calls == 0, "no census yet: the scan reads the first");
            require(cache.Refresh().Wait(10000) && VramCensusReader.Line(cache.Census) is not null, "a line");
            cache.RefreshWhileShown(); require(calls == 1, "not read at every poll");
            clock += TimeSpan.FromSeconds(31); cache.RefreshWhileShown();
            require(cache.Refresh().Wait(10000) && calls == 2 && cache.Census == closed && VramCensusReader.Line(cache.Census) is null, "the programs were closed: no line");
            clock += TimeSpan.FromSeconds(31); cache.RefreshWhileShown(); require(calls == 2, "no line, nothing read");
        });

        test("Pre-flight VRAM census: one dropped by DCS starting does not clear the census started after it (round 7 M3)", () =>
        {
            var clock = new DateTime(2026, 12, 8, 18, 0, 0, DateTimeKind.Utc);
            var calls = 0; using var first = new ManualResetEventSlim(false); using var second = new ManualResetEventSlim(false);
            var census = Census(new() { [10] = 2 * GiB }, resident: 4 * GiB);
            var cache = new VramCensusCache(() => { var n = Interlocked.Increment(ref calls); (n == 1 ? first : second).Wait(10000); return census; }, () => clock);
            var dropped = cache.Refresh();
            // The provider picks its gate by call order: the dropped census must be call 1 before the new one starts.
            require(SpinWait.SpinUntil(() => Volatile.Read(ref calls) == 1, 10000), "the first census started"); cache.Clear();
            var current = cache.Refresh();
            require(SpinWait.SpinUntil(() => Volatile.Read(ref calls) == 2, 10000), "the new census started");
            // The dropped one lands while the new one still runs: the new one stays the one in flight.
            first.Set(); require(dropped.Wait(10000) && dropped.Result is null, "dropped");
            require(ReferenceEquals(cache.Refresh(), current) && calls == 2 && cache.Census is null, $"still one census in flight ({calls} started)");
            second.Set(); require(current.Wait(10000) && cache.Census == census, "the new one lands");
        });

        test("Pre-flight VRAM census reads this PC without administrator rights (read only)", () =>
        {
            // m4's measurement: what Launch DCS waited for before (one census) and what it waits for now (starting one).
            var watch = System.Diagnostics.Stopwatch.StartNew();
            var census = VramCensusReader.Take();
            var blocking = watch.Elapsed.TotalMilliseconds;
            var cache = new VramCensusCache(VramCensusReader.Take);
            watch.Restart(); var started = cache.Refresh(); var background = watch.Elapsed.TotalMilliseconds; started.Wait(30000);
            Console.WriteLine($"  census timing: awaited in the scan {blocking:0.0} ms, started in the background {background:0.000} ms");
            if (census is null) return; // no hardware adapter (a virtual machine): nothing to read, the line stays away
            Console.WriteLine("  census: " + VramCensusReader.Summary(census) + " | line: " + (VramCensusReader.Line(census) ?? "none"));
            require(census.ResidentBytes > 0 && census.Read > 0, "the card's resident memory and at least this user's own processes are read");
            require(census.Holders.All(h => h.Bytes > 0), "holders hold memory");
        });
    }
}
