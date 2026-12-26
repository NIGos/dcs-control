using System.Globalization;
using System.Runtime.InteropServices;

namespace DcsVr.Core;

/// <summary>Who a process holding video memory is, for the pre-flight line: only <see cref="Program"/> is named as
/// something to close (with the virtual machine, the only bytes the line's threshold counts); every kind except <see cref="Dcs"/> counts in the total held outside DCS.</summary>
public enum VramHolderKind { Program, Windows, Headset, Service, Own, Dcs, VirtualMachine }

/// <summary>One process's video memory on the card DCS renders on. <paramref name="Exact"/>: the bytes resident in the
/// card's own memory charged to it (D3DKMT local segment group Usage, what DXGI QueryVideoMemoryInfo reports inside that
/// process). Otherwise the process could not be opened by this user (dwm.exe, services, elevated programs) and the bytes
/// are the GPU Process Memory counter's Dedicated Usage, which counts shared allocations too (dwm.exe read 74 GB on a
/// 32 GB card, 2026-12-08): such a process is never named, and these bytes only count up to what the card holds.</summary>
public sealed record VramHolder(int Pid, string Name, long Bytes, VramHolderKind Kind, bool Exact = true);

/// <param name="ResidentBytes">Everything resident in the card's own memory now (its local segments).</param>
/// <param name="OthersBytes">What every process except DCS holds: the exact reads, plus the counter reads of processes
/// that could not be opened, at most the resident memory the exact reads leave.</param>
/// <param name="UnchargedBytes">Resident memory no process is charged for (the driver, Windows, memory freed but not yet
/// given back); null when the counter could not be read for processes that could not be opened.</param>
/// <param name="Read">Processes read with D3DKMT.</param>
/// <param name="FromCounters">Processes this user cannot open, read from the performance counter instead.</param>
/// <param name="VirtualMachineBytes">What Hyper-V's VM worker (vmwp: WSL 2 or another virtual machine, a GPU shared with
/// it) holds: exact reads, plus its counter reads capped like the others at what the card holds after the exact reads.</param>
/// <param name="WslRunning">A WSL 2 distribution runs now (WSL's vmmemWSL process is there).</param>
public sealed record VramCensus(long ResidentBytes, IReadOnlyList<VramHolder> Holders, long OthersBytes, long? UnchargedBytes, int Read, int FromCounters,
    long VirtualMachineBytes = 0, bool WslRunning = false);

/// <summary>
/// Before a flight: one census of who holds video memory (VRAM audit 2026-12-07, item B; the same D3DKMT query as
/// tools\vram\vramsnap, in process). Without administrator rights D3DKMTQueryStatistics needs PROCESS_QUERY_INFORMATION,
/// so this user's own programs are read exactly; dwm.exe, services and elevated programs come from the GPU Process Memory
/// counter. Home shows one line only when programs that can be closed hold 1.5 GB or more, naming them.
/// Read only: nothing is closed or changed.
/// </summary>
public static class VramCensusReader
{
    public const long GiB = 1024L * 1024 * 1024;
    /// <summary>The line appears from 1.5 GB held by programs that can be closed; the restart note from 1.5 GB nobody is charged for.</summary>
    public const long LineThreshold = GiB * 3 / 2, UnchargedThreshold = GiB * 3 / 2;
    /// <summary>A program is named from 0.1 GB (as rounded on screen), at most three.</summary>
    public const long NameThreshold = GiB / 20;
    const int MaxNamed = 3;

    /// <summary>Replaceable: tests and the offline verification never read the build machine's processes.</summary>
    public static Func<VramCensus?> Provider { get; set; } = Take;

    /// <summary>Windows parts that hold video memory but are never something to close (with CPU Boost's protected names).</summary>
    static readonly HashSet<string> WindowsParts = new(
        ["dwm", "explorer", "csrss", "ShellExperienceHost", "StartMenuExperienceHost", "SearchHost", "SearchApp", "TextInputHost",
         "LockApp", "ShellHost", "Widgets", "WidgetService", "ApplicationFrameHost", "SystemSettings", "ctfmon", "sihost", "taskhostw", "WindowsTerminal"],
        StringComparer.OrdinalIgnoreCase);
    /// <summary>The headset software: Pimax, SteamVR, Meta, Virtual Desktop, Windows Mixed Reality.</summary>
    static readonly HashSet<string> HeadsetParts = new(
        ["pi_server", "pi_overseer", "PimaxClient", "PiService", "PimaxPlay", "PiPlayService", "pi_platform", "PimaxHome-Win64-Shipping",
         "vrserver", "vrcompositor", "vrmonitor", "vrdashboard", "vrwebhelper", "vrstartup",
         "OVRServer_x64", "OVRServiceLauncher", "OculusDash", "OculusClient",
         "VirtualDesktop.Streamer", "VirtualDesktop.Service", "MixedRealityPortal", "WUDFHost"],
        StringComparer.OrdinalIgnoreCase);
    /// <summary>DCS Control's own programs (its WebView2 helpers are found as its child processes).</summary>
    static readonly HashSet<string> OwnNames = new(["DcsControl", "DcsVrControl", "DcsVr.Cli"], StringComparer.OrdinalIgnoreCase);

    /// <summary>What a process is, for the advice.</summary>
    public static VramHolderKind Classify(BoostProcessFact process, IReadOnlySet<int> own, int? ownSession)
    {
        var name = BoostPlanner.TrimExe(process.Name);
        if (string.Equals(name, BoostPlanner.DcsProcessName, StringComparison.OrdinalIgnoreCase)) return VramHolderKind.Dcs;
        if (own.Contains(process.Pid) || OwnNames.Contains(name)) return VramHolderKind.Own;
        if (HeadsetParts.Contains(name)) return VramHolderKind.Headset;
        // Hyper-V's VM worker: the GPU memory of WSL 2 or another virtual machine (a session-0 process, named apart).
        if (string.Equals(name, "vmwp", StringComparison.OrdinalIgnoreCase)) return VramHolderKind.VirtualMachine;
        if (WindowsParts.Contains(name) || BoostPlanner.IsProtectedName(name)) return VramHolderKind.Windows;
        // Services (session 0), another signed-in user's programs and a process whose session cannot be read (Hyper-V's
        // vmwp, protected processes): not this pilot's to close.
        if (process.SessionId == 0 || ownSession is { } session && process.SessionId != session) return VramHolderKind.Service;
        return VramHolderKind.Program;
    }

    /// <summary>This process and every process started from it (WebView2's helpers hold the window's video memory).</summary>
    public static IReadOnlySet<int> OwnTree(BoostSnapshot snapshot, int selfPid)
    {
        var own = new HashSet<int> { selfPid };
        for (var grew = true; grew;)
        {
            grew = false;
            foreach (var p in snapshot.Processes)
                if (p.Pid != p.ParentPid && own.Contains(p.ParentPid) && own.Add(p.Pid)) grew = true;
        }
        return own;
    }

    /// <summary>The census from what was read: <paramref name="charged"/> per process from D3DKMT, <paramref name="counters"/>
    /// (null: unavailable) for those in <paramref name="denied"/>. Processes holding nothing are left out.</summary>
    public static VramCensus Build(BoostSnapshot snapshot, long residentBytes, IReadOnlyDictionary<int, long> charged, IReadOnlySet<int> denied,
        IReadOnlyDictionary<int, long>? counters, int selfPid)
    {
        var own = OwnTree(snapshot, selfPid);
        var holders = new List<VramHolder>();
        var unknown = false;
        int read = 0, fromCounters = 0;
        foreach (var p in snapshot.Processes)
        {
            long bytes;
            var exact = true;
            if (charged.TryGetValue(p.Pid, out var c)) { bytes = c; read++; }
            else if (denied.Contains(p.Pid))
            {
                if (counters is null) { unknown = true; continue; }
                bytes = counters.GetValueOrDefault(p.Pid); fromCounters++; exact = false;
            }
            else continue;
            if (bytes > 0) holders.Add(new(p.Pid, BoostPlanner.TrimExe(p.Name), bytes, Classify(p, own, snapshot.OwnSession), exact));
        }
        // The exact reads are resident memory; the counter reads count only up to what is left of it.
        var exactAll = holders.Where(h => h.Exact).Sum(h => h.Bytes);
        var rest = Math.Max(0, residentBytes - exactAll);
        var counted = Math.Min(rest, holders.Where(h => !h.Exact).Sum(h => h.Bytes));
        var others = holders.Where(h => h.Exact && h.Kind != VramHolderKind.Dcs).Sum(h => h.Bytes) + counted;
        long? uncharged = unknown ? null : rest - counted;
        // The VM worker's counter read is its own allocations (not dwm's shared ones); it still never exceeds what is left.
        var vm = holders.Where(h => h.Exact && h.Kind == VramHolderKind.VirtualMachine).Sum(h => h.Bytes)
            + Math.Min(rest, holders.Where(h => !h.Exact && h.Kind == VramHolderKind.VirtualMachine).Sum(h => h.Bytes));
        var wsl = snapshot.Processes.Any(p => string.Equals(BoostPlanner.TrimExe(p.Name), "vmmemWSL", StringComparison.OrdinalIgnoreCase));
        return new(residentBytes, holders.OrderByDescending(h => h.Bytes).ToArray(), others, uncharged, read, fromCounters, vm, wsl);
    }

    /// <summary>Home's line, or null: shown only when what can be closed (this pilot's programs read exactly, and
    /// WSL or another virtual machine) holds <see cref="LineThreshold"/> or more. Programs are grouped by name (a browser's
    /// processes together), the largest three named, with "wsl --shutdown" when WSL runs. dwm.exe, Windows, the headset
    /// software, services, DCS Control and other processes read only from the counter are never named and never reach the
    /// threshold: they only count in the total held outside DCS, given in brackets.</summary>
    const string VirtualMachineName = "WSL or a virtual machine";

    public static string? Line(VramCensus? census)
    {
        if (census is null) return null;
        var programs = census.Holders.Where(h => h.Kind == VramHolderKind.Program && h.Exact)
            .GroupBy(h => h.Name, StringComparer.OrdinalIgnoreCase)
            .Select(g => (Name: g.First().Name, Bytes: g.Sum(h => h.Bytes)))
            .Append((Name: VirtualMachineName, Bytes: census.VirtualMachineBytes)).ToArray();
        if (programs.Sum(g => g.Bytes) < LineThreshold) return null;
        var named = programs.Where(g => g.Bytes >= NameThreshold)
            .OrderByDescending(g => g.Bytes).ThenBy(g => g.Name, StringComparer.OrdinalIgnoreCase)
            .Take(MaxNamed).ToArray();
        if (named.Length == 0) return null;
        var line = $"Video memory: {string.Join(", ", named.Select(n => n.Name + " " + Gb(n.Bytes)))} GB can be closed ({Gb(census.OthersBytes)} GB held outside DCS).";
        if (census.WslRunning && named.Any(n => n.Name == VirtualMachineName)) line += " wsl --shutdown closes WSL.";
        if (census.UnchargedBytes is { } uncharged && uncharged >= UnchargedThreshold)
            line += $" Another {Gb(uncharged)} GB is held by Windows or the graphics driver; restarting the PC frees it.";
        return line;
    }

    /// <summary>The app log's line: totals by kind of holder, never a program's name (app.log goes into diagnostic packages
    /// that pilots post in public issues), and how the census was read. A kind's figure counts the exact reads and the
    /// counter reads as read; the counter reads count only up to what the card holds after the exact reads ("counted").</summary>
    public static string Summary(VramCensus census)
    {
        static long Mb(long bytes) => bytes / (1024 * 1024);
        long Of(params VramHolderKind[] kinds) => census.Holders.Where(h => kinds.Contains(h.Kind)).Sum(h => h.Bytes);
        var counter = census.Holders.Where(h => !h.Exact).Sum(h => h.Bytes);
        var exact = census.Holders.Where(h => h.Exact).Sum(h => h.Bytes);
        var counted = Math.Min(counter, Math.Max(0, census.ResidentBytes - exact));
        return $"others {Gb(census.OthersBytes)} GB, resident {Gb(census.ResidentBytes)} GB, uncharged {(census.UnchargedBytes is { } u ? Gb(u) + " GB" : "unknown")}; "
            + $"DCS {Mb(Of(VramHolderKind.Dcs))} MB, headset software {Mb(Of(VramHolderKind.Headset))} MB, Windows {Mb(Of(VramHolderKind.Windows))} MB, "
            + $"services {Mb(Of(VramHolderKind.Service))} MB, DCS Control {Mb(Of(VramHolderKind.Own))} MB, virtual machine {Mb(Of(VramHolderKind.VirtualMachine))} MB, "
            + $"other programs {Mb(Of(VramHolderKind.Program))} MB; counter reads {Mb(counter)} MB, counted {Mb(counted)} MB; read {census.Read}, from counters {census.FromCounters}";
    }

    /// <summary>Gigabytes with one decimal, as on screen: "3.4".</summary>
    public static string Gb(long bytes) => (bytes / (double)GiB).ToString("0.0", CultureInfo.InvariantCulture);

    // --- Reading this PC (read only) ---

    /// <summary>Video memory per process for the Free VRAM figure: exact where the process can be read, the performance
    /// counter otherwise, never more than the card holds. The counter alone charges a surface shared between processes to
    /// each of them, so its sum could exceed the card's memory. Null when neither can be read.</summary>
    public static IReadOnlyDictionary<int, long>? PerProcess() => Take() is { } census ? PerProcess(census) : FreeVram.DedicatedVideoMemory();

    internal static IReadOnlyDictionary<int, long> PerProcess(VramCensus census)
    {
        // A counter read is at most what the exact reads leave of the card's resident memory.
        var left = Math.Max(0, census.ResidentBytes - census.Holders.Where(h => h.Exact).Sum(h => h.Bytes));
        return census.Holders.ToDictionary(h => h.Pid, h => h.Exact ? h.Bytes : Math.Min(h.Bytes, left));
    }

    /// <summary>One census of the card with the most memory of its own (the one DCS renders on, as <see cref="GpuInfo.DcsAdapter"/>).
    /// Null when no adapter can be read.</summary>
    public static VramCensus? Take()
    {
        try
        {
            if (Adapter() is not { } adapter) return null;
            var snapshot = BoostPlanner.CaptureProcesses(testAccess: false);
            var charged = new Dictionary<int, long>();
            var denied = new HashSet<int>();
            var buffer = Marshal.AllocHGlobal(QuerySize);
            try
            {
                foreach (var p in snapshot.Processes)
                {
                    if (p.Pid == 0 || p.Pid == 4) continue; // Idle and System
                    var handle = OpenProcess(PROCESS_QUERY_INFORMATION, false, (uint)p.Pid);
                    if (handle == IntPtr.Zero) { denied.Add(p.Pid); continue; }
                    // Opened but the query fails: the process never used this card (no D3DKMT process context), so it holds nothing.
                    try { charged[p.Pid] = Query(buffer, QueryProcessSegmentGroup, adapter.Luid, handle, 0) ? Marshal.ReadInt64(buffer, ResultOffset + 16) : 0; }
                    finally { CloseHandle(handle); }
                }
            }
            finally { Marshal.FreeHGlobal(buffer); }
            var counters = denied.Count > 0 ? FreeVram.DedicatedVideoMemory() : null;
            return Build(snapshot, adapter.Resident, charged, denied, counters, Environment.ProcessId);
        }
        catch (Exception e) when (e is DllNotFoundException or EntryPointNotFoundException) { return null; }
    }

    // D3DKMT_QUERYSTATISTICS on x64 (offsets from the Windows SDK's d3dkmthk.h, checked with offsetof): 808 bytes; Type at 0,
    // AdapterLuid at 4, hProcess at 16, QueryResult at 24, the segment id / segment group at 800.
    const int QuerySize = 808, ResultOffset = 24, TailOffset = 800;
    const int QueryAdapter = 0, QuerySegment = 3, QueryProcessSegmentGroup = 9;
    const uint PROCESS_QUERY_INFORMATION = 0x0400;

    readonly record struct AdapterRead(Luid Luid, long Limit, long Resident);

    /// <summary>The adapter with the largest local (non-aperture) commit limit, with its resident local bytes.</summary>
    static AdapterRead? Adapter()
    {
        var enumerate = new D3DKMT_ENUMADAPTERS2();
        if (D3DKMTEnumAdapters2(ref enumerate) < 0 || enumerate.NumAdapters == 0) return null;
        var size = Marshal.SizeOf<D3DKMT_ADAPTERINFO>();
        enumerate.pAdapters = Marshal.AllocHGlobal(size * (int)enumerate.NumAdapters);
        var buffer = Marshal.AllocHGlobal(QuerySize);
        try
        {
            if (D3DKMTEnumAdapters2(ref enumerate) < 0) return null;
            AdapterRead? best = null;
            for (var i = 0; i < enumerate.NumAdapters; i++)
            {
                var info = Marshal.PtrToStructure<D3DKMT_ADAPTERINFO>(enumerate.pAdapters + i * size);
                var close = new D3DKMT_CLOSEADAPTER { hAdapter = info.hAdapter };
                D3DKMTCloseAdapter(ref close);
                if (!Query(buffer, QueryAdapter, info.AdapterLuid, IntPtr.Zero, 0)) continue;
                var segments = (uint)Marshal.ReadInt32(buffer, ResultOffset);
                long limit = 0, resident = 0;
                for (uint s = 0; s < segments && s < 64; s++)
                {
                    if (!Query(buffer, QuerySegment, info.AdapterLuid, IntPtr.Zero, s)) continue;
                    if (Marshal.ReadInt32(buffer, ResultOffset + 40) != 0) continue; // Aperture: system memory seen by the GPU
                    limit += Marshal.ReadInt64(buffer, ResultOffset);
                    resident += Marshal.ReadInt64(buffer, ResultOffset + 16);
                }
                if (limit > 0 && (best is null || limit > best.Value.Limit)) best = new(info.AdapterLuid, limit, resident);
            }
            return best;
        }
        finally { Marshal.FreeHGlobal(buffer); Marshal.FreeHGlobal(enumerate.pAdapters); }
    }

    static bool Query(IntPtr buffer, int type, Luid luid, IntPtr process, uint tail)
    {
        for (var i = 0; i < QuerySize; i += 8) Marshal.WriteInt64(buffer, i, 0);
        Marshal.WriteInt32(buffer, 0, type);
        Marshal.WriteInt32(buffer, 4, (int)luid.LowPart);
        Marshal.WriteInt32(buffer, 8, luid.HighPart);
        Marshal.WriteIntPtr(buffer, 16, process);
        Marshal.WriteInt32(buffer, TailOffset, (int)tail);
        return D3DKMTQueryStatistics(buffer) >= 0;
    }

    [StructLayout(LayoutKind.Sequential)] struct Luid { public uint LowPart; public int HighPart; }
    [StructLayout(LayoutKind.Sequential)] struct D3DKMT_ADAPTERINFO { public uint hAdapter; public Luid AdapterLuid; public uint NumOfSources; public int bPrecisePresentRegionsPreferred; }
    [StructLayout(LayoutKind.Sequential)] struct D3DKMT_ENUMADAPTERS2 { public uint NumAdapters; public IntPtr pAdapters; }
    [StructLayout(LayoutKind.Sequential)] struct D3DKMT_CLOSEADAPTER { public uint hAdapter; }

    [DllImport("gdi32.dll")] static extern int D3DKMTQueryStatistics(IntPtr statistics);
    [DllImport("gdi32.dll")] static extern int D3DKMTEnumAdapters2(ref D3DKMT_ENUMADAPTERS2 enumerate);
    [DllImport("gdi32.dll")] static extern int D3DKMTCloseAdapter(ref D3DKMT_CLOSEADAPTER close);
    [DllImport("kernel32.dll", SetLastError = true)] static extern IntPtr OpenProcess(uint access, bool inherit, uint processId);
    [DllImport("kernel32.dll", SetLastError = true)] static extern bool CloseHandle(IntPtr handle);
}

/// <summary>
/// The app's census before a flight, off the scan's path: every scan (start, Rescan, Launch DCS) used to wait for a full
/// census (one D3DKMT query per process and the GPU Process Memory counter over every process), so Launch DCS waited for it
/// too. Now a scan starts one in the background and goes on; Home's line appears when it lands. A census younger
/// than <see cref="MaxAge"/> is kept, and only one runs at a time. Read only, like the census itself.
/// </summary>
public sealed class VramCensusCache(Func<VramCensus?> provider, Func<DateTime>? clock = null, Action<Exception>? failed = null)
{
    public static readonly TimeSpan MaxAge = TimeSpan.FromSeconds(30);
    readonly Func<DateTime> now = clock ?? (() => DateTime.UtcNow);
    readonly object gate = new();
    VramCensus? census;
    DateTime? takenAt;
    Task<VramCensus?>? running;
    int generation;

    /// <summary>The last census that landed (null: none yet, the census failed, or DCS runs).</summary>
    public VramCensus? Census { get { lock (gate) return census; } }

    /// <summary>Starts a census in the background unless one younger than <see cref="MaxAge"/> is there or one is running;
    /// returns at once with the census to come (completed when the kept one is used).</summary>
    public Task<VramCensus?> Refresh()
    {
        lock (gate)
        {
            if (running is { } inFlight) return inFlight;
            if (takenAt is { } at && now() - at < MaxAge) return Task.FromResult(census);
            var mine = generation;
            var task = Task.Run(provider);
            running = task.ContinueWith(t =>
            {
                // A census that throws leaves no line, and says why.
                if (t.Exception is { } error) failed?.Invoke(error.GetBaseException());
                var result = t.IsCompletedSuccessfully ? t.Result : null;
                lock (gate)
                {
                    // DCS started while it was read (Clear): the census is dropped, a running DCS has no line, and a census
                    // started since then is left as it is (its own task, its own result).
                    if (mine != generation) return null;
                    running = null; census = result; takenAt = now();
                }
                return result;
            }, TaskScheduler.Default);
            return running;
        }
    }

    /// <summary>Reads again, at most every <see cref="MaxAge"/>, while the last census gives a line: once the pilot closes the
    /// programs it names, the line goes. Without a line the page's poll reads nothing.</summary>
    public void RefreshWhileShown() { if (VramCensusReader.Line(Census) is not null) _ = Refresh(); }

    /// <summary>DCS runs: no census and no line; the next scan with DCS closed reads again.</summary>
    public void Clear() { lock (gate) { census = null; takenAt = null; running = null; generation++; } }
}
