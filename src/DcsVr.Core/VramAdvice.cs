namespace DcsVr.Core;

/// <summary>
/// Video memory and the heavy features. Frame generation and DLSS 5 were tuned on a 32 GB card (artifacts/perf-07,
/// vram.md): in the rig, DCS with foveated frame generation used about 16 GB in flight at the Pimax's resolution, normal
/// frame generation about 23-24 GB (its fixed cost is about 4 GB in the menu and 6-7 GB in flight), and DLSS 5 adds
/// Cheeky's own device (about 0.5 GB) and 1.0-1.2 GB per mission. A card with 16 GB or less runs out with either of
/// them on, and DCS then stutters; 20 GB and more keeps today's behaviour (no note).
/// </summary>
public static class VramAdvice
{
    /// <summary>"16 GB or less": a 16 GB card reports 16 GiB, a little less on some drivers; 20 GB cards are above.</summary>
    public const long LowLimitBytes = 16L * 1024 * 1024 * 1024 + 512L * 1024 * 1024;

    public static bool IsLow(long? bytes) => bytes is > 0 and <= LowLimitBytes;
    /// <summary>Normal frame generation leaves too little room: 16 GB or less, and 24 GB or less at a Pimax's resolution,
    /// where DCS with it used 22.5 GB (round 20261224-0607). An unknown card is not short.</summary>
    public static bool IsShortForFrameGen(VrProfile profile, long? bytes) => IsLow(bytes) || (profile.OnPimaxHeadset && bytes is > 0 && Gb(bytes.Value) <= 24);
    /// <summary>Whole gigabytes, as the card is sold: 12884901888 bytes is "12".</summary>
    public static int Gb(long bytes) => (int)Math.Round(bytes / (1024.0 * 1024 * 1024));

    /// <summary>Room for the 156 MB of <see cref="VrProfile.EngineComputeCull"/> (automatic): more than 16 GB, or a 16 GB card
    /// without frame generation and DLSS 5, which fill it. Not on smaller cards, nor when the memory is unknown: DCS alone
    /// fills 12 GB in VR, and a card that runs out stutters for far more than the 0.2 ms it saves. While it runs the
    /// module still gives the memory back when DCS gets short of it.</summary>
    public static bool HasRoomForComputeCull(VrProfile profile, long? bytes) =>
        bytes is { } b && Gb(b) is var gb && (gb > 16 || gb == 16 && profile.FrameGen == FrameGeneration.Off && !profile.NeuralRendering);

    /// <summary>The Checks entry for <paramref name="adapter"/> (the card DCS renders on): a warning when frame generation
    /// or DLSS 5 is on with 16 GB or less, with the lighter choice; null otherwise (more memory, nothing heavy on, or the
    /// memory is unknown).</summary>
    public static ReadinessCheck? Check(VrProfile profile, GpuAdapter? adapter)
    {
        if (profile.Desktop || adapter?.MemoryBytes is not { } bytes || !IsLow(bytes)) return null;
        var frameGen = profile.FrameGen != FrameGeneration.Off;
        if (!frameGen && !profile.NeuralRendering) return null;
        var what = frameGen && profile.NeuralRendering ? "Frame generation and DLSS 5 were" : frameGen ? "Frame generation was" : "DLSS 5 was";
        return new("vram", CheckState.Warning, "Video memory",
            $"Your {adapter.Name} has {Gb(bytes)} GB of video memory. {what} tuned on a 32 GB card; with 16 GB or less DCS can run out and stutter. If it does: {Lighter(profile)}");
    }

    /// <summary>What to change first on such a card, lightest first.</summary>
    public static string Lighter(VrProfile profile)
    {
        var steps = new List<string>();
        if (profile.NeuralRendering) steps.Add("turn off DLSS 5 (about 1.5 GB)");
        if (profile.FrameGen != FrameGeneration.Off)
            steps.Add(profile.UsesFoveatedFrameGen ? "turn off frame generation"
                : CanUseFoveatedFrameGen(profile) ? "turn on Foveated frame generation, or turn frame generation off"
                : !profile.UsesLowMemoryFrameGen ? "turn on Low-memory frame generation (up to 2 GB), then turn off frame generation (4-7 GB)"
                : "turn off frame generation (4-7 GB)");
        return string.Join(", then ", steps) + ".";
    }

    /// <summary>Foveated frame generation is offered for this profile (the app's foveatedFgCan).</summary>
    private static bool CanUseFoveatedFrameGen(VrProfile profile) => (profile with { FrameGenFoveated = true }).UsesFoveatedFrameGen;
}
