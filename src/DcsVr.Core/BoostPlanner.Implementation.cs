using System.Runtime.InteropServices;

namespace DcsVr.Core;

/// <summary>One running process as CPU Boost sees it. <paramref name="AccessibleForSetInfo"/> is false when the
/// process is owned by another account or session and cannot be opened for PROCESS_SET_INFORMATION without
/// administrator rights. <paramref name="SessionId"/> is its Windows session (0: services), -1 when unknown.
/// <paramref name="ImagePath"/> is read only for names in <see cref="BoostPlanner.OtherPrograms"/>.</summary>
public sealed record BoostProcessFact(int Pid, string Name, int ParentPid, bool AccessibleForSetInfo, int SessionId = -1, string? ImagePath = null);

/// <summary>A snapshot of running processes plus the real DCS PID, if any. Pure input to plan building, so plans can be
/// tested without touching real processes. <paramref name="OwnSession"/> is the session of the process that took it:
/// when set, programs signed in under another user's session are never closed or moved.</summary>
public sealed record BoostSnapshot(IReadOnlyList<BoostProcessFact> Processes, int? DcsPid, int? OwnSession = null)
{
    /// <summary>True when the process may not be closed or changed from this session: another user's session, or an
    /// unknown one. Services (session 0) count as this session's only when <paramref name="services"/>: the VR
    /// runtime's services are confined, never closed.</summary>
    public bool OtherSession(BoostProcessFact process, bool services = false) =>
        OwnSession is { } own && process.SessionId != own && !(services && process.SessionId == 0);
}

public static partial class BoostPlanner
{
    public const string DcsProcessName = "DCS";

    /// <summary>True for a process name CPU Boost never moves or closes, whatever pattern matched it; with a profile, also
    /// its route's own streaming processes (<see cref="ProfileValidation.RouteProtectedProcesses"/>).</summary>
    internal static bool IsProtectedName(string name, VrProfile? profile = null)
    {
        var trimmed = TrimExe(name.Trim());
        return ProfileValidation.BoostProtectedProcesses.Contains(trimmed)
            || (profile is not null && ProfileValidation.RouteProtectedProcesses(profile).Contains(trimmed, StringComparer.OrdinalIgnoreCase));
    }

    /// <summary>The one process-name matcher CPU Boost uses (plan, runtime and validation): <c>*</c> matches any run
    /// of characters and <c>?</c> one character, anywhere in the pattern; case-insensitive; a trailing ".exe" on
    /// either side is ignored.</summary>
    public static bool MatchesProcessName(string pattern, string name)
    {
        var p = TrimExe(pattern.Trim());
        var n = TrimExe(name.Trim());
        int pi = 0, ni = 0, star = -1, mark = 0;
        while (ni < n.Length)
        {
            if (pi < p.Length && (p[pi] == '?' || char.ToUpperInvariant(p[pi]) == char.ToUpperInvariant(n[ni]))) { pi++; ni++; }
            else if (pi < p.Length && p[pi] == '*') { star = pi++; mark = ni; }
            else if (star >= 0) { pi = star + 1; ni = ++mark; }
            else return false;
        }
        while (pi < p.Length && p[pi] == '*') pi++;
        return pi == p.Length;
    }

    /// <summary>VR runtime and headset services confined to the common cores, by headset route. Affinity only; their
    /// priority is left alone because the compositor must keep up. SteamVR's own compositor/vrserver are deliberately
    /// absent (see the plan notes). On a CPU with two kinds of cores (<paramref name="topology"/>: Intel performance and
    /// efficiency cores) the common cores are the efficiency cores, so the tracking and eye-tracking services
    /// (<see cref="LatencyServices"/>) are left out: they stay on every CPU.</summary>
    internal static IReadOnlyList<string> VrRuntimeServices(VrProfile profile, CpuTopology? topology = null) => profile.Runtime switch
    {
        RuntimeKind.Pimax =>
        [
            .. new[] { "pi_server", "pi_overlay", "PiPlayService", "pi_vst", "PimaxClient", "platform_runtime_*_service", "Tobii.Service" }
                .Where(s => topology?.MixedCoreTypes != true || !LatencyServices.Contains(s))
        ],
        _ => []
    };

    /// <summary>The headset's tracking (pi_server, PiPlayService) and eye-tracking (Tobii.Service) services: never confined
    /// to slower cores.</summary>
    internal static readonly IReadOnlySet<string> LatencyServices = new HashSet<string>(["pi_server", "PiPlayService", "Tobii.Service"], StringComparer.OrdinalIgnoreCase);

    /// <summary>Builds the plan from a profile, a CPU ranking and a process snapshot, plus the video memory per process
    /// and the displays for the flight helpers. Pure: changes nothing.</summary>
    internal static BoostPlan Compose(VrProfile profile, CpuTopology topology, BoostSnapshot snapshot, IReadOnlyDictionary<int, long>? videoMemory = null, IDisplayModes? displays = null)
    {
        var cpu = ComposeCpu(profile, topology, snapshot);
        var excluded = new HashSet<int>(AncestorPids(snapshot));
        if (snapshot.DcsPid is { } dcsPid) excluded.Add(dcsPid);
        var vram = FreeVram.Describe(snapshot, profile.FreeVramApps, excluded, videoMemory);
        var monitor = displays is null ? null : FlightDisplay.Describe(displays, FlightDisplay.Target(profile));
        var small = $"graphics.width = {VrProfile.SmallWindowWidth}, graphics.height = {VrProfile.SmallWindowHeight}, graphics.fullScreen = false";
        return cpu with { FreeVram = vram, FreeVramBytes = videoMemory is null ? null : vram.Sum(v => v.DedicatedBytes ?? 0), Monitor = monitor, SmallWindow = small, TobiiServices = TobiiDesktop.InstalledServices() };
    }

    /// <summary>The priority CPU Boost gives DCS. Above normal lets other threads of DCS reach the priority of its render
    /// thread; where a render core runs one thread at a time they then hold it up for 16 ms or more (GitHub #86), so DCS
    /// stays at Normal there. High is the pilot's own choice and is kept.</summary>
    internal static BoostPriority DcsPriority(VrProfile profile, CpuTopology topology) =>
        profile.BoostDcsPriority == BoostPriority.AboveNormal && topology.OneThreadPerRenderCore ? BoostPriority.Normal : profile.BoostDcsPriority;

    private static BoostPlan ComposeCpu(VrProfile profile, CpuTopology topology, BoostSnapshot snapshot)
    {
        var notes = new List<string>();
        var processes = new List<BoostProcess>();
        var ancestors = AncestorPids(snapshot);

        static bool Matches(string pattern, string name) => MatchesProcessName(pattern, name);

        // Returns the first running, confinable instance of a configured name, or null, and records why it was skipped.
        BoostProcessFact? Resolve(string pattern, out bool skippedAsLauncher)
        {
            skippedAsLauncher = false;
            BoostProcessFact? first = null;
            foreach (var p in snapshot.Processes.Where(p => Matches(pattern, p.Name) && !snapshot.OtherSession(p, services: true)))
            {
                if (p.Pid == snapshot.DcsPid || ancestors.Contains(p.Pid) || IsProtectedName(p.Name, profile)) { skippedAsLauncher = true; continue; }
                first ??= p;
            }
            return first;
        }

        // DCS always keeps every CPU; only its priority changes.
        var priority = DcsPriority(profile, topology);
        if (priority != profile.BoostDcsPriority)
            notes.Add("DCS stays at normal priority: this CPU runs one thread per core, and DCS stutters there at a higher one.");
        var dcs = snapshot.Processes.FirstOrDefault(p => string.Equals(TrimExe(p.Name), DcsProcessName, StringComparison.OrdinalIgnoreCase));
        processes.Add(new BoostProcess(DcsProcessName, "DCS",
            $"Priority {Describe(priority)}" + (topology.HasRanking ? $", all {topology.LogicalCount} CPUs" : ", CPU affinity unchanged"),
            Running: dcs is not null, NeedsAdministrator: dcs is { AccessibleForSetInfo: false }));

        var canMove = topology.HasRanking;
        if (!canMove)
            notes.Add($"No CPU core ranking available ({topology.Description}). " + (topology.OtherProgramCores.Count == 0
                ? "Only DCS priority is applied; no process is moved between cores." : "Headset services and background apps are not moved between cores."));

        // VR runtime services.
        if (profile.Runtime == RuntimeKind.SboysSteamVr && !profile.OnPicoConnect && !profile.Desktop)
            notes.Add("SteamVR route: the OpenXR compositor (vrcompositor) and vrserver are left untouched. Confining them has not been shown to be safe and can stall presentation.");
        if (profile.Runtime == RuntimeKind.VirtualDesktop && !profile.Desktop)
            notes.Add(profile.MetaLink ? HeadsetRoute.MetaLinkName + ": Meta's Link services are never moved; confining them can make the stream stutter."
                : (profile.QuestPro ? "Meta Quest Pro" : "Meta Quest 3") + ": Virtual Desktop's Streamer and Service are never moved; confining them can make the stream stutter.");
        if (profile.Desktop)
            notes.Add("Optimizations only: no VR runtime runs, so none is moved.");
        else if (!profile.BoostMoveVrRuntime)
            notes.Add("VR runtime confinement is turned off in this profile.");
        // A small CPU (CpuTopology.LimitToSystem keeps fewer than 4 common logical CPUs out): the helper moves nothing
        // (BoostRuntime: no mask), so the plan lists nothing either.
        else if (canMove && topology.VrRuntimeCores.Count == 0 && VrRuntimeServices(profile).Count > 0)
            notes.Add("Headset services stay on every CPU: this CPU has too few cores outside DCS's render cores to give them their own.");
        else if (canMove)
        {
            if (topology.MixedCoreTypes == true && profile.Runtime == RuntimeKind.Pimax)
                notes.Add($"This CPU has performance and efficiency cores: {string.Join(", ", LatencyServices.Order(StringComparer.OrdinalIgnoreCase))} stay on every CPU, so head and eye tracking never wait for an efficiency core.");
            foreach (var pattern in VrRuntimeServices(profile, topology))
            {
                var match = Resolve(pattern, out var skipped);
                if (skipped) notes.Add($"Skipped {pattern} where it is DCS, an ancestor of DCS or a protected process; confining it could confine DCS.");
                processes.Add(new BoostProcess(pattern, "VR runtime",
                    $"Common cores ({Format(topology.VrRuntimeCores)}), priority unchanged",
                    Running: match is not null, NeedsAdministrator: match is { AccessibleForSetInfo: false }));
            }
        }

        // Background apps.
        if (!profile.BoostMoveBackgroundApps)
            notes.Add("Background apps are not moved in this profile.");
        else if (canMove)
            foreach (var name in profile.BoostBackgroundApps.Where(n => !string.IsNullOrWhiteSpace(n)))
            {
                var match = Resolve(name, out var skipped);
                if (skipped) notes.Add($"Skipped background app {name} where it is DCS, an ancestor of DCS or a protected process.");
                processes.Add(new BoostProcess(name, "Background",
                    $"Slowest cores ({Format(topology.BackgroundCores)}), below normal priority",
                    Running: match is not null, NeedsAdministrator: match is { AccessibleForSetInfo: false }));
            }

        processes.AddRange(DescribeOthers(profile, topology, snapshot, ancestors));

        if (profile.BoostElevated && processes.Any(p => p.NeedsAdministrator))
            notes.Add("Some targets run under another account; they can be changed only with the administrator rights this profile requests.");

        return new BoostPlan(profile.CpuBoost, topology.Source, topology.Description,
            topology.RenderCores, topology.VrRuntimeCores, topology.BackgroundCores, processes, notes) { DcsPriority = priority };
    }

    internal static string TrimExe(string name) =>
        name.EndsWith(".exe", StringComparison.OrdinalIgnoreCase) ? name[..^4] : name;
    static string Describe(BoostPriority priority) => priority switch
    {
        BoostPriority.AboveNormal => "Above normal",
        BoostPriority.High => "High",
        _ => "Normal"
    };
    static string Format(IReadOnlyList<int> cores) => cores.Count == 0 ? "none" : string.Join(", ", cores);

    /// <summary>PIDs on the parent chain from DCS up to the root. DCS itself is not included.</summary>
    internal static IReadOnlySet<int> AncestorPids(BoostSnapshot snapshot)
    {
        var result = new HashSet<int>();
        if (snapshot.DcsPid is not { } pid) return result;
        var byPid = new Dictionary<int, BoostProcessFact>();
        foreach (var p in snapshot.Processes) byPid.TryAdd(p.Pid, p);
        var current = byPid.TryGetValue(pid, out var start) ? start.ParentPid : 0;
        var guard = 0;
        while (current != 0 && byPid.TryGetValue(current, out var parent) && result.Add(current) && guard++ < 128)
            current = parent.ParentPid;
        return result;
    }

    // --- Real process capture (toolhelp snapshot: PID, parent PID and name; access tested read-only) ---

    /// <summary>One toolhelp snapshot of all processes with their real parent PIDs. Names are returned without
    /// ".exe". <paramref name="trackedDcsPid"/> roots the ancestor walk at the DCS actually being boosted; without it
    /// the first DCS found is used. <paramref name="testAccess"/> additionally opens each process once (read-only
    /// check) to report whether it needs administrator rights; the runtime skips that.</summary>
    internal static BoostSnapshot CaptureProcesses(bool testAccess = true, int? trackedDcsPid = null)
    {
        var facts = new List<BoostProcessFact>();
        int? dcsPid = null;
        int? own = ProcessIdToSessionId((uint)Environment.ProcessId, out var ownSession) ? (int)ownSession : null;
        var snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
        if (snapshot == new IntPtr(-1)) return new BoostSnapshot(facts, trackedDcsPid, own);
        try
        {
            var entry = new PROCESSENTRY32 { dwSize = (uint)Marshal.SizeOf<PROCESSENTRY32>() };
            for (var ok = Process32First(snapshot, ref entry); ok; ok = Process32Next(snapshot, ref entry))
            {
                var name = TrimExe(entry.szExeFile ?? "");
                var pid = (int)entry.th32ProcessID;
                var accessible = !testAccess || IsAccessibleForSetInfo(pid);
                var session = ProcessIdToSessionId(entry.th32ProcessID, out var id) ? (int)id : -1;
                facts.Add(new BoostProcessFact(pid, name, (int)entry.th32ParentProcessID, accessible, session, IsOtherProgramName(name) ? SystemPaths.ProcessImagePath(pid) : null));
                // An exited DCS that another program still holds a handle to stays listed with no threads (GitHub #49): not the DCS flying.
                if (entry.cntThreads > 0 && string.Equals(name, DcsProcessName, StringComparison.OrdinalIgnoreCase)) dcsPid ??= pid;
            }
        }
        finally { CloseHandle(snapshot); }
        return new BoostSnapshot(facts, trackedDcsPid ?? dcsPid, own);
    }

    static bool IsAccessibleForSetInfo(int pid)
    {
        var handle = OpenProcess(PROCESS_SET_INFORMATION, false, (uint)pid);
        if (handle == IntPtr.Zero) return false;
        CloseHandle(handle);
        return true;
    }

    const uint TH32CS_SNAPPROCESS = 0x2;
    const uint PROCESS_SET_INFORMATION = 0x0200;

    [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
    private struct PROCESSENTRY32
    {
        public uint dwSize;
        public uint cntUsage;
        public uint th32ProcessID;
        public IntPtr th32DefaultHeapID;
        public uint th32ModuleID;
        public uint cntThreads;
        public uint th32ParentProcessID;
        public int pcPriClassBase;
        public uint dwFlags;
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 260)] public string szExeFile;
    }

    [DllImport("kernel32.dll", SetLastError = true)] private static extern IntPtr CreateToolhelp32Snapshot(uint flags, uint processId);
    [DllImport("kernel32.dll", SetLastError = true, CharSet = CharSet.Unicode)] private static extern bool Process32First(IntPtr snapshot, ref PROCESSENTRY32 entry);
    [DllImport("kernel32.dll", SetLastError = true, CharSet = CharSet.Unicode)] private static extern bool Process32Next(IntPtr snapshot, ref PROCESSENTRY32 entry);
    [DllImport("kernel32.dll", SetLastError = true)] private static extern IntPtr OpenProcess(uint access, bool inherit, uint processId);
    [DllImport("kernel32.dll", SetLastError = true)] private static extern bool CloseHandle(IntPtr handle);
    [DllImport("kernel32.dll", SetLastError = true)] private static extern bool ProcessIdToSessionId(uint processId, out uint sessionId);
}
