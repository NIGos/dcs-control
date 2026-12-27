namespace DcsVr.Core;

/// <summary>Where the CPU ranking used by CPU Boost came from.</summary>
public enum CoreRankingSource { None, DcsLog, Windows }

/// <summary>One process CPU Boost would change, as shown before launch.</summary>
/// <param name="Category">"DCS", "VR runtime" or "Background".</param>
/// <param name="Action">Plain-language change, e.g. "Priority Above normal, all CPUs".</param>
/// <param name="NeedsAdministrator">Runs under another account (a service): changeable only with administrator rights.</param>
public sealed record BoostProcess(string Name, string Category, string Action, bool Running, bool NeedsAdministrator);

/// <summary>What CPU Boost will do for a profile on this PC. Read-only: building it changes nothing.</summary>
/// <param name="RenderCores">Logical CPUs DCS prefers for its main and render threads.</param>
/// <param name="VrRuntimeCores">Logical CPUs the VR runtime and headset services are confined to.</param>
/// <param name="BackgroundCores">Logical CPUs background apps are confined to (the slowest ones).</param>
/// <param name="FreeVram">Free VRAM before flight: each listed program, what it would close now and the video memory it holds.</param>
/// <param name="FreeVramBytes">Approximate total dedicated video memory of the programs it would close; null when the
/// GPU counters cannot be read.</param>
/// <param name="Monitor">Lower the monitor while flying: the primary display, its current mode, the flight mode and
/// the modes it reports. Null when no display can be read.</param>
/// <param name="SmallWindow">Small DCS window in VR: the options.lua values the profile sets.</param>
public sealed record BoostPlan(
    bool Enabled,
    CoreRankingSource Source,
    string SourceDescription,
    IReadOnlyList<int> RenderCores,
    IReadOnlyList<int> VrRuntimeCores,
    IReadOnlyList<int> BackgroundCores,
    IReadOnlyList<BoostProcess> Processes,
    IReadOnlyList<string> Notes,
    IReadOnlyList<FreeVramApp>? FreeVram = null,
    long? FreeVramBytes = null,
    MonitorPlan? Monitor = null,
    string? SmallWindow = null,
    IReadOnlyList<string>? TobiiServices = null)
{
    /// <summary>The priority DCS gets on this CPU (<see cref="BoostPlanner.DcsPriority"/>).</summary>
    public BoostPriority DcsPriority { get; init; }
}

public static partial class BoostPlanner
{
    /// <summary>Describes what CPU Boost would do; never changes processes.</summary>
    public static BoostPlan Describe(VrProfile profile, string? dcsLogPath = null) =>
        Compose(profile, CpuTopology.Detect(dcsLogPath), CaptureProcesses(), VramCensusReader.PerProcess(), new WindowsDisplayModes());
}

/// <summary>A plan for the CPU Boost page. <paramref name="ReadAt"/>: while DCS runs, when its running programs and video
/// memory were read (before DCS started); null when they were read now, or when DCS runs and none were read before.</summary>
public sealed record BoostPlanReading(BoostPlan Plan, bool DcsRunning, DateTimeOffset? ReadAt);

/// <summary>"What happens at launch" for the CPU Boost page. Listing every process and reading every process's GPU memory
/// counter take time from DCS in flight, so while DCS runs neither is read: the plan uses what the last reading before DCS
/// started found (or nothing, when the app opened during the flight). Everything else is read as before.</summary>
public sealed class BoostPlanReader(Func<BoostSnapshot> capture, Func<IReadOnlyDictionary<int, long>?> videoMemory, Func<IDisplayModes?> displays, Func<DateTimeOffset> now)
{
    public BoostPlanReader() : this(() => BoostPlanner.CaptureProcesses(), VramCensusReader.PerProcess, () => new WindowsDisplayModes(), () => DateTimeOffset.Now) { }
    private readonly Lock _lock = new();
    private (BoostSnapshot Processes, IReadOnlyDictionary<int, long>? VideoMemory, DateTimeOffset At)? _beforeFlight;

    public BoostPlanReading Describe(VrProfile profile, string? dcsLogPath, bool dcsRunning)
    {
        BoostSnapshot processes; IReadOnlyDictionary<int, long>? memory; DateTimeOffset? at = null;
        if (!dcsRunning)
        {
            processes = capture(); memory = videoMemory();
            lock (_lock) _beforeFlight = (processes, memory, now());
        }
        else
        {
            (BoostSnapshot Processes, IReadOnlyDictionary<int, long>? VideoMemory, DateTimeOffset At)? held;
            lock (_lock) held = _beforeFlight;
            if (held is { } h) { processes = h.Processes; memory = h.VideoMemory; at = h.At; }
            else { processes = new BoostSnapshot([], null); memory = null; }
        }
        return new(BoostPlanner.Compose(profile, CpuTopology.Detect(dcsLogPath), processes, memory, displays()), dcsRunning, at);
    }
}
