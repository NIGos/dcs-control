namespace DcsVr.Core;

/// <summary>What a feature did in the last flight, for its switch in the interface.</summary>
/// <param name="State">"ran", "stopped" (it, or a part of it, turned itself off or does not support this DCS version) or
/// "failed" (it did not start).</param>
/// <param name="Detail">What stopped, in the log's words; null when there is nothing to add.</param>
public sealed record FeatureRan(string State, string? Detail = null);

/// <summary>The features the logs of the last flight speak of, by the setting that switches them (VrProfile's JSON name).
/// Strictly what a log says about this flight: a feature without a log of its own, or whose log is from another flight,
/// is left out, so the interface says nothing about it.</summary>
public static class FlightFeatures
{
    public static IReadOnlyDictionary<string, FeatureRan> Read(FlightSummary flight, QuadViewsRun? quad = null, PupilShiftStatus? pupil = null, EngineStatus? engineStatus = null)
    {
        var ran = new Dictionary<string, FeatureRan>(StringComparer.Ordinal);
        if (flight.Engine is { Configured: > 0 } engine)
        {
            if (engine.TurnedOff.Count > 0) ran["engineOptimizations"] = new("stopped", string.Join(", ", engine.TurnedOff));
            else if (engine.On > 0) ran["engineOptimizations"] = new("ran");
        }
        // The module's log also names parts the summary line does not (trees, terrain items, water): its warnings say why.
        if (engineStatus is { LogPath: { } log } && File.Exists(log) && During(flight, File.GetLastWriteTime(log)))
        {
            var off = engineStatus.Warnings.Where(w => w.Contains(" turned itself off: ", StringComparison.Ordinal) || w.Contains(" did not start: ", StringComparison.Ordinal) || w.Contains("not support this DCS version", StringComparison.Ordinal)).ToList();
            foreach (var (start, setting) in new[] { ("Depth boost is off", "depthBoost"), ("Sharp HUD is off", "frameGenHudSymbology") }.Concat(EngineOptimizations.LightFixes))
                if (off.FindAll(w => w.StartsWith(start, StringComparison.Ordinal)) is { Count: > 0 } own) { ran[setting] = new("stopped", string.Join(" ", own)); off.RemoveAll(own.Contains); }
            off.RemoveAll(w => w.StartsWith("Own aircraft at true depth", StringComparison.Ordinal) || w.StartsWith("Some frame timing helpers", StringComparison.Ordinal));
            if (off.Count > 0) ran["engineOptimizations"] = new("stopped", string.Join(" ", off));
        }
        if (flight.Boost is { State: "restored" or "active", CpuBoost: not false }) ran["cpuBoost"] = new("ran");
        // The layer's log is written anew at each start of an OpenXR program: only one written during this flight counts.
        if (quad is { State: "ran", LogTime: { } written } && During(flight, written)) ran["quadViews"] = new("ran");
        if (flight.Framegen is not null) ran["frameGen"] = new("ran");
        if (flight.Dlss5 is { } neural)
        {
            if (neural.State == "ran") ran["neuralRendering"] = new("ran");
            else if (neural.State == "failed") ran["neuralRendering"] = new("failed", neural.Error);
        }
        if (flight.DlssRepair is { Summaries: > 0 } dlss)
        {
            if (dlss.Faults is { } faults) ran["dlssImprovements"] = new("stopped", faults);
            else if (dlss.Worked.Count > 0) ran["dlssImprovements"] = new("ran");
        }
        if (flight.Audio is { } audio)
        {
            if (audio.State == "running") ran["binauralAudio"] = new("ran");
            else if (audio.State == "off") ran["binauralAudio"] = new("stopped", audio.Reason);
        }
        if (pupil is { LogTime: { } logged, Seconds: > 0 } && During(flight, logged))
        {
            if (pupil.State == "working") ran["pupilShift"] = new("ran");
            if (pupil.Depth is { State: "working", Seconds: > 0 }) ran.TryAdd("depthBoost", new("ran"));
        }
        return ran;
    }

    /// <summary>A log last written at <paramref name="local"/> is from before the DCS start at <paramref name="start"/>.</summary>
    internal static bool Before(DateTimeOffset start, DateTime local) => local < start.LocalDateTime.AddMinutes(-1);
    private static bool During(FlightSummary flight, DateTime local) =>
        !Before(flight.Start, local) && local <= flight.End.LocalDateTime.AddMinutes(2);
}
