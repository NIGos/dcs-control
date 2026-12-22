namespace DcsVr.Core;

/// <summary>What a feature did in the last flight, for its switch in the interface.</summary>
/// <param name="State">"ran", "stopped" (it turned itself, or a part of it, off) or "failed" (it did not start).</param>
/// <param name="Detail">What stopped, in the log's words; null when there is nothing to add.</param>
public sealed record FeatureRan(string State, string? Detail = null);

/// <summary>The features the logs of the last flight speak of, by the setting that switches them (VrProfile's JSON name).
/// Strictly what a log says about this flight: a feature without a log of its own, or whose log is from another flight,
/// is left out, so the interface says nothing about it.</summary>
public static class FlightFeatures
{
    public static IReadOnlyDictionary<string, FeatureRan> Read(FlightSummary flight, QuadViewsRun? quad = null, PupilShiftStatus? pupil = null)
    {
        var ran = new Dictionary<string, FeatureRan>(StringComparer.Ordinal);
        if (flight.Engine is { Configured: > 0 } engine)
        {
            if (engine.TurnedOff.Count > 0) ran["engineOptimizations"] = new("stopped", string.Join(", ", engine.TurnedOff));
            else if (engine.On > 0) ran["engineOptimizations"] = new("ran");
        }
        if (flight.Boost is { State: "restored" or "running" }) ran["cpuBoost"] = new("ran");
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
            if (pupil.Depth is { State: "working", Seconds: > 0 }) ran["depthBoost"] = new("ran");
        }
        return ran;
    }

    private static bool During(FlightSummary flight, DateTime local) =>
        local >= flight.Start.LocalDateTime.AddMinutes(-1) && local <= flight.End.LocalDateTime.AddMinutes(2);
}
