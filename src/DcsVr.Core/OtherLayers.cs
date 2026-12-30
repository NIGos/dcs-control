namespace DcsVr.Core;

/// <summary>What another program's OpenXR layer (registered in Windows, so it loads above this profile's layers) means
/// for a VR profile. The pilot can turn one off for DCS alone (<see cref="VrProfile.LayersOffForDcs"/>), when its manifest
/// names a disable_environment variable; otherwise in the program's own app or with OpenXR API Layers GUI.</summary>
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
        // Registered by Virtual Desktop Streamer itself: part of the headset's software, not an add-on of the pilot's.
        ("VIRTUALDESKTOP_oculus_compatibility", "Virtual Desktop"),
        // With the prefix: other programs also have "DesktopXR" in their name (Virtual Desktop's VirtualDesktopXR).
        ("XR_APILAYER_DESKTOPXR", "DesktopXR"),
        ("NOVA314_vr_overlay", "NOVA VR Overlay"),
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

    /// <summary>The variable that turns this registration off for one process (its manifest's disable_environment); null
    /// when it names none or cannot be read.</summary>
    public static string? DisableVariable(LayerFact layer)
    {
        try { return File.Exists(layer.ManifestPath) ? GazeBridge.DisableVariable(File.ReadAllText(layer.ManifestPath)) : null; }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException or ArgumentException or NotSupportedException) { return null; }
    }

    /// <summary>A layer the app itself turns off, moves or loads for DCS (VectorXR, Ultraleap, the eye-tracker bridge, the
    /// pilot's own Quad Views, and a Cheeky or OFXR of the pilot's own that the launch turns off): its own settings decide,
    /// never <see cref="VrProfile.LayersOffForDcs"/>.</summary>
    public static bool HandledByApp(LayerFact layer, VrProfile profile) =>
        VectorXr.Is(layer) || GazeBridge.IsGazeLayer(layer) || layer.Name is { } name && AppLayers.Contains(name, StringComparer.OrdinalIgnoreCase)
        || CheekyReplaced(layer, profile) || OfxrReplaced(layer, profile);
    private static readonly string[] AppLayers = [DeploymentPlanner.QuadViewsLayerName, HandTrackingLayer.LayerName];
    internal const string CheekyLayerName = "XR_APILAYER_CHEEKY_foveated_dlss", OfxrLayerName = "XR_APILAYER_XRFrameBridge_diagnostic";
    /// <summary>A registered Cheeky that the profile's own Cheeky turns off (CHEEKY_OPENXR_LAYER_DISABLE, DeploymentPlanner).</summary>
    private static bool CheekyReplaced(LayerFact layer, VrProfile profile) =>
        string.Equals(layer.Name, CheekyLayerName, StringComparison.OrdinalIgnoreCase) && !profile.Desktop && profile.UsesCheeky
        && string.Equals(DisableVariable(layer), "CHEEKY_OPENXR_LAYER_DISABLE", StringComparison.Ordinal);
    /// <summary>A registered OFXR that every VR launch turns off (XRFG_DISABLE_OFXR_BRIDGE, DeploymentPlanner), with DCS
    /// Control's frame generation on or off.</summary>
    private static bool OfxrReplaced(LayerFact layer, VrProfile profile) =>
        string.Equals(layer.Name, OfxrLayerName, StringComparison.OrdinalIgnoreCase) && !profile.Desktop
        && string.Equals(DisableVariable(layer), "XRFG_DISABLE_OFXR_BRIDGE", StringComparison.Ordinal);

    /// <summary>The registrations of one layer name (HKLM and HKCU) can be turned off for DCS alone: every one on in Windows
    /// that loads names its disable variable and none is <see cref="HandledByApp"/>. One without the variable would still
    /// load, so the switch would not do what it says.</summary>
    public static bool CanTurnOff(IEnumerable<LayerFact> registrations, VrProfile profile)
    {
        var live = registrations.Where(l => l.Enabled && l.LibraryExists).ToArray();
        return live.Length > 0 && live.All(l => l.Name is not null && !HandledByApp(l, profile) && DisableVariable(l) is not null);
    }

    /// <summary>The layer names this profile turns off for DCS (<see cref="VrProfile.LayersOffForDcs"/>) that can be.</summary>
    public static IReadOnlySet<string> OffForDcs(VrProfile profile, IEnumerable<LayerFact> layers) =>
        layers.Where(l => l.Name is { } n && profile.LayersOffForDcs.Contains(n, StringComparer.OrdinalIgnoreCase))
            .GroupBy(l => l.Name!, StringComparer.OrdinalIgnoreCase).Where(g => CanTurnOff(g, profile)).Select(g => g.Key)
            .ToHashSet(StringComparer.OrdinalIgnoreCase);

    /// <summary>The disable variables Launch DCS sets for the layers this profile turns off for DCS: every registration of
    /// each named layer (HKLM and HKCU, on or off in Windows) whose manifest names one.</summary>
    public static IEnumerable<string> LaunchDisables(VrProfile profile, InventorySnapshot inventory)
    {
        var off = OffForDcs(profile, inventory.Layers);
        return inventory.Layers.Where(l => l.Name is { } n && off.Contains(n)).Select(DisableVariable).OfType<string>().Distinct(StringComparer.OrdinalIgnoreCase);
    }

    /// <summary>Every disable variable the registered layers' manifests name: what a launch environment can hold for them.</summary>
    public static IReadOnlyList<string> AllDisableVariables(InventorySnapshot inventory) =>
        [.. inventory.Layers.Select(DisableVariable).OfType<string>().Distinct(StringComparer.OrdinalIgnoreCase)];

    /// <summary>Launch DCS loads Ultraleap's layer below Quad Views (the profile's, VectorXR's, or the pilot's own in the
    /// chain) instead of where Windows registers it, by the planner's own rule.</summary>
    /// <param name="perceptionLayerPresent">As for <see cref="DeploymentPlanner.LoadsOwnLayers"/>.</param>
    public static bool HandsBelowQuadViews(VrProfile profile, InventorySnapshot inventory, bool perceptionLayerPresent = true) =>
        !profile.Desktop && DeploymentPlanner.RegisteredLayersLoaded(profile, inventory, perceptionLayerPresent).Contains(HandTrackingLayer.LayerName, StringComparer.OrdinalIgnoreCase);

    /// <summary>DCS gets quad views with this profile: from the profile's Quad Views, from VectorXR, or from the pilot's own
    /// install that this launch leaves on.</summary>
    /// <param name="perceptionLayerPresent">As for <see cref="DeploymentPlanner.LoadsOwnLayers"/>.</param>
    public static bool QuadViewsInDcs(VrProfile profile, InventorySnapshot inventory, bool perceptionLayerPresent = true) =>
        !profile.Desktop && (profile.QuadViews != QuadProvider.None || VectorXr.RunsQuadViews(profile, inventory)
            || DeploymentPlanner.OwnQuadViewsInstall(inventory) is not null && !DeploymentPlanner.OwnQuadViewsOff(profile, inventory, perceptionLayerPresent));

    /// <summary>Home offers to turn OpenXR Toolkit off for DCS: it is on, DCS gets quad views, which it does not work with,
    /// and it can be turned off for DCS alone.</summary>
    /// <param name="perceptionLayerPresent">As for <see cref="DeploymentPlanner.LoadsOwnLayers"/>.</param>
    public static bool OffersToolkitOff(VrProfile profile, InventorySnapshot inventory, bool perceptionLayerPresent = true) =>
        CanTurnOff(inventory.Layers.Where(l => string.Equals(l.Name, ToolkitLayer, StringComparison.OrdinalIgnoreCase)), profile)
        && !OffForDcs(profile, inventory.Layers).Contains(ToolkitLayer) && QuadViewsInDcs(profile, inventory, perceptionLayerPresent);

    /// <summary>One line of the VR add-ons page: a registered layer as the pilot knows it.</summary>
    /// <param name="Name">The layer name (the key of <see cref="VrProfile.LayersOffForDcs"/>).</param>
    /// <param name="State">ok, warn or info: how the line is marked.</param>
    /// <param name="CanTurnOff">The Off for DCS switch is offered (<see cref="CanTurnOff(IEnumerable{LayerFact}, VrProfile)"/>).</param>
    public sealed record AddOn(string Name, string Title, string Note, string State, bool CanTurnOff);

    /// <summary>The other programs' layers registered in Windows, one line per layer name, for the card. Layers off in
    /// Windows are left out (they load nowhere); a registration whose file is gone gets a short line.</summary>
    /// <param name="perceptionLayerPresent">As for <see cref="DeploymentPlanner.LoadsOwnLayers"/>.</param>
    public static IReadOnlyList<AddOn> AddOns(VrProfile profile, InventorySnapshot inventory, bool perceptionLayerPresent = true)
    {
        var lines = new List<AddOn>();
        foreach (var group in inventory.Layers.Where(l => l.Enabled).GroupBy(l => l.Name ?? Path.GetFileName(l.ManifestPath), StringComparer.OrdinalIgnoreCase))
        {
            var layer = group.FirstOrDefault(l => l.LibraryExists) ?? group.First();
            var name = group.Key;
            if (name.StartsWith("XR_APILAYER_DCSVR_", StringComparison.OrdinalIgnoreCase)) continue;
            var title = Title(layer);
            if (!group.Any(l => l.LibraryExists))
                lines.Add(new(name, title, "Its files are gone, so it does not load. Nothing to do.", "info", false));
            // Optimizations only moves and turns off none of them (the planner's VR blocks): they load as in other games.
            else if (profile.Desktop && HandledByApp(layer, profile))
                lines.Add(new(name, title, "Loads as in other games.", "ok", false));
            // A registration without its disable variable loads where Windows puts it, whatever Launch DCS sets (VectorXr.Checks).
            else if (VectorXr.Is(layer) && HandTrackingLayer.PlanFor(inventory, VectorXr.LayerName).Load is null)
                lines.Add(new(name, title, profile.KeepsVectorXr
                    ? "This version loads above Quad Views, so DCS may lose quad views. Update VectorXR."
                    : "This version can't be turned off for DCS alone, so it loads in DCS too. Update VectorXR.", "warn", false));
            else if (VectorXr.Is(layer))
                lines.Add(new(name, title, profile.KeepsVectorXr
                    ? "Head rotation kept, below Quad Views. Turn off its other modules for DCS in VectorXR."
                    : "Off for DCS: DCS Control does its work. Other games keep it.", "ok", false));
            else if (string.Equals(name, DeploymentPlanner.QuadViewsLayerName, StringComparison.OrdinalIgnoreCase))
                lines.Add(new(name, "Your own Quad Views", "Quad Views decides whether DCS uses it.", "info", false));
            else if (string.Equals(name, HandTrackingLayer.LayerName, StringComparison.OrdinalIgnoreCase) && HandsBelowQuadViews(profile, inventory, perceptionLayerPresent))
                lines.Add(new(name, title, "Loaded below Quad Views, so DCS keeps its quad views.", "ok", false));
            else if (string.Equals(name, HandTrackingLayer.LayerName, StringComparison.OrdinalIgnoreCase) && layer.LibraryExists)
                lines.Add(new(name, title, "Loads as in other games.", "ok", false));
            else if (GazeBridge.IsGazeLayer(layer))
                lines.Add(new(name, title, !profile.Desktop && DeploymentPlanner.RegisteredLayersLoaded(profile, inventory, perceptionLayerPresent).Contains(name, StringComparer.OrdinalIgnoreCase)
                    ? "Loaded where eye tracking needs it." : "Loads as in other games.", "ok", false));
            else if (CheekyReplaced(layer, profile))
                lines.Add(new(name, title, "Its own copy stays off for DCS: DCS Control loads its own.", "ok", false));
            // Every registration that loads: a second one without the variable would still run beside DCS Control's.
            else if (group.Where(l => l.LibraryExists).All(l => OfxrReplaced(l, profile)))
                lines.Add(profile.FrameGen != FrameGeneration.Off ? new(name, title, "Its own copy stays off for DCS: DCS Control loads its own.", "ok", false)
                    : new(name, title, "Its own copy stays off for DCS. Use Frame generation under Picture instead.", "info", false));
            else
            {
                var can = CanTurnOff(group, profile);
                if (can && profile.LayersOffForDcs.Contains(name, StringComparer.OrdinalIgnoreCase))
                { lines.Add(new(name, title, "Off for DCS. Other games keep it.", "info", true)); continue; }
                var ofxr = string.Equals(name, OfxrLayerName, StringComparison.OrdinalIgnoreCase);
                var (note, state) = Classify(layer) switch
                {
                    // An OFXR of its own: the profile's frame generation loads DCS Control's copy, and two can clash.
                    _ when ofxr && !profile.Desktop && DeploymentPlanner.LoadsOfxr(profile) => ("Can clash with DCS Control's own frame generation.", "warn"),
                    _ when ofxr || string.Equals(name, CheekyLayerName, StringComparison.OrdinalIgnoreCase) => ("Loads in DCS as in other games.", "info"),
                    OtherLayerKind.Harmless => ("Works alongside these settings.", "ok"),
                    OtherLayerKind.NeckSafer => ("Works alongside these settings.", "ok"),
                    OtherLayerKind.OpenXrToolkit => (QuadViewsInDcs(profile, inventory, perceptionLayerPresent) ? "Does not work with Quad Views." : "Can clash with these add-ons.", "warn"),
                    OtherLayerKind.MotionCompensation => ("Not tested with Pupil shift and frame generation.", "info"),
                    _ => ("Not known to DCS Control. It loads first and can change the image, eye tracking or frame rate.", "warn"),
                };
                if (!can && state == "warn") note += " It can be turned off for DCS only in its own app.";
                lines.Add(new(name, title, note, state, can));
            }
        }
        return lines;
    }

    /// <summary>The name a pilot knows a layer by: a known title, else its layer name without the XR_APILAYER_ prefix.</summary>
    public static string Title(LayerFact layer) => Classify(layer) switch
    {
        _ when VectorXr.Is(layer) => "VectorXR",
        _ when string.Equals(layer.Name, HandTrackingLayer.LayerName, StringComparison.OrdinalIgnoreCase) => "Ultraleap hand tracking",
        _ when GazeBridge.IsGazeLayer(layer) => "Eye-tracker bridge",
        _ when string.Equals(layer.Name, CheekyLayerName, StringComparison.OrdinalIgnoreCase) => "Cheeky (DLSS)",
        _ when string.Equals(layer.Name, OfxrLayerName, StringComparison.OrdinalIgnoreCase) => "OpenXR frame generation (OFXR)",
        OtherLayerKind.OpenXrToolkit => "OpenXR Toolkit",
        OtherLayerKind.NeckSafer => "XRNeckSafer",
        OtherLayerKind.Harmless => HarmlessTitle(layer)!,
        OtherLayerKind.MotionCompensation => "Motion compensation (" + Label(layer) + ")",
        _ => System.Text.RegularExpressions.Regex.Replace(Label(layer), "^XR_APILAYER_", "", System.Text.RegularExpressions.RegexOptions.IgnoreCase).Replace('_', ' '),
    };

    /// <summary>The Checks entries for the other programs' layers that are on (<paramref name="layers"/>): one per kind.
    /// Those the profile turns off for DCS get one line of their own instead.</summary>
    /// <param name="quadViewsInDcs"><see cref="QuadViewsInDcs"/>; null: the profile's own Quad Views decides alone.</param>
    public static IEnumerable<ReadinessCheck> Checks(VrProfile profile, IReadOnlyList<LayerFact> layers, bool? quadViewsInDcs = null)
    {
        if (profile.Desktop || layers.Count == 0) yield break;
        var names = OffForDcs(profile, layers);
        var turnedOff = layers.Where(l => l.Name is { } n && names.Contains(n)).ToArray();
        if (turnedOff.Length > 0)
        {
            var titles = turnedOff.Select(Title).Distinct(StringComparer.OrdinalIgnoreCase).ToArray();
            yield return new("layers-off-for-dcs", CheckState.Pass, "Turned off for DCS", string.Join(", ", titles)
                + (titles.Length == 1 ? " is" : " are") + " off for DCS (VR add-ons). Other games keep " + (titles.Length == 1 ? "it." : "them."));
            layers = layers.Where(l => l.Name is null || !names.Contains(l.Name)).ToArray();
            if (layers.Count == 0) yield break;
        }
        var byKind = layers.GroupBy(Classify).ToDictionary(g => g.Key, g => g.ToArray());
        if (byKind.TryGetValue(OtherLayerKind.OpenXrToolkit, out _))
            yield return new("layer-openxr-toolkit", CheckState.Warning, "OpenXR Toolkit",
                (quadViewsInDcs ?? profile.QuadViews != QuadProvider.None ? "OpenXR Toolkit is on, and it does not work with Quad Views." : "OpenXR Toolkit is on, and it can clash with this profile's add-ons.")
                + " Open the OpenXR Toolkit companion app and disable it for DCS. Other games keep it.");
        if (byKind.TryGetValue(OtherLayerKind.MotionCompensation, out var motion))
            yield return new("layer-motion-compensation", CheckState.Manual, "Motion compensation",
                "Motion compensation is on (" + string.Join(", ", motion.Select(Label)) + "). It has not been tested with Pupil shift and frame generation. If the view drifts, shakes or doubles, try a flight with it off.");
        if (byKind.ContainsKey(OtherLayerKind.NeckSafer))
            yield return new("layer-xrnecksafer", CheckState.Pass, "XRNeckSafer",
                "XRNeckSafer is on and works with these settings. Its author now recommends VectorXR"
                + (profile.KeepsVectorXr ? "." : ", which you can keep on for DCS with Keep VectorXR head rotation (VR add-ons)."));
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
