namespace DcsVr.Core;

/// <summary>What another program's OpenXR layer (registered in Windows, so it loads above this profile's layers) means
/// for a VR profile. Nothing here turns a layer off: the pilot decides, in the program's own app or with OpenXR API
/// Layers GUI.</summary>
public enum OtherLayerKind
{
    /// <summary>Known to work next to these add-ons (a kneeboard, a mirror): a short info line.</summary>
    Harmless,
    /// <summary>XRNeckSafer (head rotation): works next to these add-ons, with its own line, since its author now points
    /// to VectorXR, which a profile can keep on for the same job (VrProfile.KeepVectorXrHeadRotation).</summary>
    NeckSafer,
    /// <summary>OpenXR Toolkit: not compatible with Quad Views.</summary>
    OpenXrToolkit,
    /// <summary>Motion compensation (OpenXR-MotionCompensation, Next Level Racing's MotionSystems): not tested with
    /// Pupil shift and frame generation.</summary>
    MotionCompensation,
    /// <summary>Anything else: today's general warning.</summary>
    Unknown
}

public static class OtherLayers
{
    /// <summary>The known harmless layers by a part of their layer name, with the name a pilot knows them by.</summary>
    private static readonly (string Part, string Title)[] HarmlessNames =
    [
        ("OpenKneeboard", "OpenKneeboard"),
        ("OBSMirror", "OBS Mirror"),
        ("HandTrackedCockpitClicking", "Hand Tracked Cockpit Clicking"),
    ];

    /// <summary>OpenXR Toolkit's layer name (its manifest XR_APILAYER_MBUCCHIA_toolkit.json).</summary>
    public const string ToolkitLayer = "XR_APILAYER_MBUCCHIA_toolkit";

    public static OtherLayerKind Classify(LayerFact layer)
    {
        var name = layer.Name ?? "";
        var file = Path.GetFileName(layer.ManifestPath ?? "");
        if (name.Equals(ToolkitLayer, StringComparison.OrdinalIgnoreCase)) return OtherLayerKind.OpenXrToolkit;
        // OpenXR-MotionCompensation (XR_APILAYER_NOVENDOR_motion_compensation); Next Level Racing Platform Manager's
        // MotionSystems VRHeadWay (XR_APILAYER_MOSY_VRHW, MotionSystems_XVRMC64.json, GitHub #23).
        if (name.Contains("motion_compensation", StringComparison.OrdinalIgnoreCase) || name.StartsWith("XR_APILAYER_MOSY_", StringComparison.OrdinalIgnoreCase)
            || file.StartsWith("MotionSystems", StringComparison.OrdinalIgnoreCase))
            return OtherLayerKind.MotionCompensation;
        // XR_APILAYER_NOVENDOR_XRNeckSafer.
        if (name.Contains("XRNeckSafer", StringComparison.OrdinalIgnoreCase) || file.Contains("XRNeckSafer", StringComparison.OrdinalIgnoreCase)) return OtherLayerKind.NeckSafer;
        if (HarmlessTitle(layer) is not null) return OtherLayerKind.Harmless;
        return OtherLayerKind.Unknown;
    }

    /// <summary>The name a pilot knows a harmless layer by; null for any other layer.</summary>
    public static string? HarmlessTitle(LayerFact layer)
    {
        var name = layer.Name ?? Path.GetFileName(layer.ManifestPath ?? "");
        return HarmlessNames.FirstOrDefault(h => name.Contains(h.Part, StringComparison.OrdinalIgnoreCase)).Title;
    }

    /// <summary>What a layer is called in the checks: its layer name, else its manifest's file name.</summary>
    public static string Label(LayerFact layer) => layer.Name ?? Path.GetFileName(layer.ManifestPath);

    /// <summary>The Checks entries for the other programs' layers that are on (<paramref name="layers"/>): one per kind.</summary>
    public static IEnumerable<ReadinessCheck> Checks(VrProfile profile, IReadOnlyList<LayerFact> layers)
    {
        if (profile.Desktop || layers.Count == 0) yield break;
        var byKind = layers.GroupBy(Classify).ToDictionary(g => g.Key, g => g.ToArray());
        if (byKind.TryGetValue(OtherLayerKind.OpenXrToolkit, out _))
            yield return new("layer-openxr-toolkit", CheckState.Warning, "OpenXR Toolkit",
                (profile.QuadViews != QuadProvider.None ? "OpenXR Toolkit is on, and it does not work with Quad Views." : "OpenXR Toolkit is on, and it can clash with this profile's add-ons.")
                + " Open the OpenXR Toolkit companion app and disable it for DCS. Other games keep it.");
        if (byKind.TryGetValue(OtherLayerKind.MotionCompensation, out var motion))
            yield return new("layer-motion-compensation", CheckState.Manual, "Motion compensation",
                "Motion compensation is on (" + string.Join(", ", motion.Select(Label)) + "). It has not been tested with Pupil shift and frame generation. If the view drifts, shakes or doubles, try a flight with it off.");
        if (byKind.ContainsKey(OtherLayerKind.NeckSafer))
            yield return new("layer-xrnecksafer", CheckState.Pass, "XRNeckSafer",
                "XRNeckSafer is on and works with these settings. Its author now recommends VectorXR"
                + (profile.KeepsVectorXr ? "." : ", which you can keep on for DCS with Keep VectorXR head rotation (DCS & headset page)."));
        if (byKind.TryGetValue(OtherLayerKind.Harmless, out var harmless))
        {
            var titles = harmless.Select(l => HarmlessTitle(l)!).Distinct(StringComparer.OrdinalIgnoreCase).ToArray();
            yield return new("layer-known", CheckState.Pass, "Other VR add-ons", string.Join(", ", titles)
                + (titles.Length == 1 ? " is on. It works" : " are on. They work") + " alongside these settings.");
        }
        // A registration whose file is gone loads nothing (an uninstalled tool's leftover): its own Manual line, and one
        // entry per add-on when it is registered twice (audit 2026-12-13).
        if (byKind.TryGetValue(OtherLayerKind.Unknown, out var all) && all.Where(l => !l.LibraryExists).Select(Label).Distinct(StringComparer.OrdinalIgnoreCase).ToArray() is { Length: > 0 } leftovers)
            yield return new("layer-leftovers", CheckState.Manual, "Leftover OpenXR registrations", "Registered in Windows but their files are gone, so they do not load: " + string.Join(", ", leftovers)
                + ". Nothing to do for DCS; OpenXR API Layers GUI can remove them.");
        if (byKind.TryGetValue(OtherLayerKind.Unknown, out var unknownAll) && unknownAll.Where(l => l.LibraryExists).Select(Label).Distinct(StringComparer.OrdinalIgnoreCase).ToArray() is { Length: > 0 } unknown)
            yield return new("implicit-layers", CheckState.Warning, "Other VR add-ons (OpenXR layers)", "Other OpenXR add-ons are installed: " + string.Join(", ", unknown) + ". They load before this profile's add-ons and can change the image, eye tracking or frame timing. If something looks wrong, turn them off (for example with OpenXR API Layers GUI).");
    }
}
