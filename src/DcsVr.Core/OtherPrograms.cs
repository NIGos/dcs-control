using System.Runtime.InteropServices;

namespace DcsVr.Core;

/// <summary>A process of a program CPU Boost moves to DCS's common cores. <paramref name="Folder"/> has to be in its path:
/// CefSharp.BrowserSubprocess is Razer's only when it runs from Razer's folder.</summary>
internal sealed record OtherProgram(string Label, string Process, string Folder);

public static partial class BoostPlanner
{
    internal const string OtherCategory = "Other programs";

    /// <summary>Programs that stay busy during a flight and were found on the core DCS renders on. They go to DCS's common
    /// cores with their priority unchanged. Not listed, because they carry force feedback or tracking: FanatecService,
    /// HapticService and TobiiGameHub.</summary>
    internal static readonly IReadOnlyList<OtherProgram> OtherPrograms =
    [
        new("Razer", "RazerAppEngine", @"\Razer\"),
        new("Razer", "Razer Central", @"\Razer\"),
        new("Razer", "RazerCortex", @"\Razer\"),
        new("Razer", "CefSharp.BrowserSubprocess", @"\Razer\"),
        new("SimHaptic", "SimHaptic", @"\SimHaptic\")
    ];

    internal static string OtherProgramLabels => string.Join(", ", OtherPrograms.Select(p => p.Label).Distinct());

    internal static bool IsOtherProgramName(string name) => OtherPrograms.Any(p => MatchesProcessName(p.Process, name));

    /// <summary>The entry a process belongs to, by name and folder; null without a readable path.</summary>
    internal static OtherProgram? OtherProgramOf(BoostProcessFact fact) => fact.ImagePath is not { } path ? null
        : OtherPrograms.FirstOrDefault(p => MatchesProcessName(p.Process, fact.Name) && path.Contains(p.Folder, StringComparison.OrdinalIgnoreCase));

    /// <summary>The user's Background apps list names this process: it is handled as that list says, not here.</summary>
    static bool ListedAsBackground(VrProfile profile, string process) =>
        profile.BoostBackgroundApps.Any(n => !string.IsNullOrWhiteSpace(n) && MatchesProcessName(n, process));

    /// <summary>The running processes CPU Boost moves to <see cref="CpuTopology.OtherProgramCores"/>: none without such
    /// cores or with Move background apps off. Used by the plan and by the helper. Pure.</summary>
    internal static IReadOnlyList<BoostProcessFact> OtherTargets(VrProfile profile, CpuTopology topology, BoostSnapshot snapshot, IReadOnlySet<int> excluded) =>
        !profile.BoostMoveBackgroundApps || topology.OtherProgramCores.Count == 0 ? []
        : [.. snapshot.Processes.Where(p => OtherProgramOf(p) is not null && p.Pid != snapshot.DcsPid && !excluded.Contains(p.Pid)
            && !IsProtectedName(p.Name, profile) && !snapshot.OtherSession(p) && !ListedAsBackground(profile, p.Name))];

    /// <summary>One plan row per program. A program that runs as administrator is left out when the profile does not ask for
    /// those rights: the helper leaves it alone and logs it.</summary>
    static IEnumerable<BoostProcess> DescribeOthers(VrProfile profile, CpuTopology topology, BoostSnapshot snapshot, IReadOnlySet<int> ancestors)
    {
        if (!profile.BoostMoveBackgroundApps || topology.OtherProgramCores.Count == 0) yield break;
        var targets = OtherTargets(profile, topology, snapshot, ancestors);
        foreach (var program in OtherPrograms.Where(p => !ListedAsBackground(profile, p.Process)).GroupBy(p => p.Label))
        {
            var running = targets.Where(t => OtherProgramOf(t)!.Label == program.Key).ToArray();
            if (!profile.BoostElevated && running.Length > 0 && running.All(t => !t.AccessibleForSetInfo)) continue;
            // Free VRAM closes it first; only what is still open afterwards is moved.
            var closes = profile.FreeVram && profile.FreeVramApps.Any(n => !string.IsNullOrWhiteSpace(n) && program.Any(p => MatchesProcessName(n, p.Process)));
            yield return new BoostProcess(program.Key, OtherCategory,
                $"Common cores ({Format(topology.OtherProgramCores)}), priority unchanged" + (closes ? ", if Free video memory leaves it open" : ""),
                Running: running.Length > 0, NeedsAdministrator: profile.BoostElevated && running.Any(t => !t.AccessibleForSetInfo));
        }
    }
}

/// <summary>The default CPU sets of another process: which CPUs Windows runs it on, without touching its affinity mask or its
/// priority. Programs it starts do not inherit them. Every write checks the start time on the handle it writes with.</summary>
internal static class ProcessCpuSets
{
    /// <summary>Free: may be moved. Moved: it already has these CPU sets. Pinned: it has other CPU sets or not every CPU.
    /// Denied: it may not be changed from here.</summary>
    internal enum State { Free, Moved, Pinned, Denied, Gone }

    internal static State Inspect(int pid, ulong allCpus, IReadOnlyCollection<uint> sets, out long startTicks)
    {
        startTicks = 0;
        var handle = OpenProcess(QueryLimited, false, (uint)pid);
        if (handle == IntPtr.Zero) return OpenFailure() is null ? State.Denied : State.Gone;
        try
        {
            if (Start(handle) is not { } start) return State.Gone;
            startTicks = start;
            if (Read(handle) is not { } current) return State.Denied;
            if (Same(current, sets)) return State.Moved;
            if (current.Length > 0 || !GetProcessAffinityMask(handle, out var affinity, out _) || ((ulong)affinity & allCpus) != allCpus) return State.Pinned;
        }
        finally { CloseHandle(handle); }
        var writable = OpenProcess(QueryLimited | SetLimited, false, (uint)pid);
        if (writable == IntPtr.Zero) return OpenFailure() is null ? State.Denied : State.Gone;
        CloseHandle(writable);
        return State.Free;
    }

    /// <summary>Gives the process these CPU sets (none: every CPU again). False when it is another process now or Windows
    /// refuses.</summary>
    internal static bool Set(int pid, long startTicks, uint[] sets)
    {
        var handle = OpenProcess(QueryLimited | SetLimited, false, (uint)pid);
        if (handle == IntPtr.Zero) return false;
        try { return Start(handle) == startTicks && SetProcessDefaultCpuSets(handle, sets.Length == 0 ? null : sets, (uint)sets.Length); }
        finally { CloseHandle(handle); }
    }

    /// <summary>Takes back <paramref name="applied"/>: true when done or when the process no longer has them (something else
    /// chose since), false when that process is gone, null when it may not be changed from here.</summary>
    internal static bool? Clear(int pid, long startTicks, IReadOnlyCollection<uint> applied)
    {
        var handle = OpenProcess(QueryLimited, false, (uint)pid);
        if (handle == IntPtr.Zero) return OpenFailure();
        try
        {
            if (Start(handle) != startTicks) return false;
            if (Read(handle) is { } current && !Same(current, applied)) return true;
        }
        finally { CloseHandle(handle); }
        return Set(pid, startTicks, []) ? true : null;
    }

    /// <summary>The process's CPU sets, empty when it has none; null when they cannot be read.</summary>
    internal static uint[]? Read(int pid)
    {
        var handle = OpenProcess(QueryLimited, false, (uint)pid);
        if (handle == IntPtr.Zero) return null;
        try { return Read(handle); }
        finally { CloseHandle(handle); }
    }

    static uint[]? Read(IntPtr handle)
    {
        if (GetProcessDefaultCpuSets(handle, null, 0, out var count)) return [];
        if (count == 0) return null;
        var sets = new uint[count];
        return GetProcessDefaultCpuSets(handle, sets, count, out _) ? sets : null;
    }

    internal static bool Same(IReadOnlyCollection<uint> a, IReadOnlyCollection<uint> b) => a.Count == b.Count && a.Order().SequenceEqual(b.Order());

    /// <summary>Start time in UTC ticks, as the ledger keeps it; null when the process has ended.</summary>
    static long? Start(IntPtr handle) =>
        GetExitCodeProcess(handle, out var code) && code == StillActive && GetProcessTimes(handle, out var created, out _, out _, out _) ? DateTime.FromFileTimeUtc(created).Ticks : null;

    /// <summary>Why a process could not be opened: null when access was denied, false when there is no such process.</summary>
    static bool? OpenFailure() => Marshal.GetLastPInvokeError() == AccessDenied ? null : false;

    const uint QueryLimited = 0x1000, SetLimited = 0x2000, StillActive = 259;
    const int AccessDenied = 5;
    [DllImport("kernel32.dll", SetLastError = true)] private static extern IntPtr OpenProcess(uint access, bool inherit, uint processId);
    [DllImport("kernel32.dll")] private static extern bool CloseHandle(IntPtr handle);
    [DllImport("kernel32.dll", SetLastError = true)] private static extern bool GetProcessDefaultCpuSets(IntPtr process, uint[]? cpuSetIds, uint count, out uint required);
    [DllImport("kernel32.dll", SetLastError = true)] private static extern bool SetProcessDefaultCpuSets(IntPtr process, uint[]? cpuSetIds, uint count);
    [DllImport("kernel32.dll", SetLastError = true)] private static extern bool GetProcessAffinityMask(IntPtr process, out UIntPtr processMask, out UIntPtr systemMask);
    [DllImport("kernel32.dll", SetLastError = true)] private static extern bool GetProcessTimes(IntPtr process, out long created, out long exited, out long kernel, out long user);
    [DllImport("kernel32.dll", SetLastError = true)] private static extern bool GetExitCodeProcess(IntPtr process, out uint code);
}
