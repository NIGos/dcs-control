namespace DcsVr.Core;

/// <summary>Per-route facts in one place: the OpenXR runtime a route uses, how messages name it and its setup guide.</summary>
public static class HeadsetRoute
{
    /// <summary>The OpenXR runtime manifest DCS is pointed at: the profile's own file, else the route's runtime found on this PC.</summary>
    public static string? Manifest(VrProfile profile, InventorySnapshot inventory) => profile.RuntimeManifestPath ?? profile.Runtime switch
    {
        RuntimeKind.SboysSteamVr => profile.OnPicoConnect ? inventory.PicoRuntime : inventory.SteamVrRuntime,
        RuntimeKind.VirtualDesktop => profile.MetaLink ? inventory.MetaRuntime : inventory.VirtualDesktopRuntime,
        _ => inventory.PimaxRuntime
    };

    /// <summary>The routes that are a mark on another one (<see cref="VrProfile.SteamVrHeadset"/>,
    /// <see cref="VrProfile.PicoConnect"/>, <see cref="VrProfile.MetaLink"/>), as the interface names them (ui/features.js HEADSETS).</summary>
    public const string SteamVrHeadsetName = "SteamVR headset", MetaLinkName = "Meta Quest (Link)", PicoConnectName = "PICO Connect";

    /// <summary>"This profile uses ..." in route messages.</summary>
    public static string Describe(VrProfile profile) => profile.OnPicoConnect ? PicoConnectName : profile.OnSteamVrHeadset ? "a SteamVR headset" : profile.OnMetaLink ? MetaLinkName : Describe(profile.Runtime);
    public static string Describe(RuntimeKind route) => route switch
    {
        RuntimeKind.SboysSteamVr => "Pimax through SteamVR",
        RuntimeKind.VirtualDesktop => "Meta Quest (Virtual Desktop)",
        _ => "the Pimax runtime"
    };

    /// <summary>The setup guide for the route's runtime software (WebBridge openGuide).</summary>
    public static string RuntimeGuide(VrProfile profile) => profile.OnPicoConnect ? "pico" : profile.OnMetaLink ? "metalink" : RuntimeGuide(profile.Runtime);
    public static string RuntimeGuide(RuntimeKind route) => route switch
    {
        RuntimeKind.SboysSteamVr => "steamvr",
        RuntimeKind.VirtualDesktop => "virtualdesktop",
        _ => "pimax"
    };

    /// <summary>The setup guide for the headset itself.</summary>
    public static string HeadsetGuide(VrProfile profile) => profile.OnPicoConnect ? "pico" : profile.OnSteamVrHeadset ? "steamvr" : profile.OnMetaLink ? "metalink" : HeadsetGuide(profile.Runtime);
    public static string HeadsetGuide(RuntimeKind route) => route switch
    {
        RuntimeKind.SboysSteamVr => "sboys",
        RuntimeKind.VirtualDesktop => "virtualdesktop",
        _ => "pimax"
    };

    /// <summary>
    /// Starting focus values for Quest 3 on Virtual Desktop, which has no Pimax Play to read and no eye tracking. A fixed
    /// focus of 0.55 x 0.75 (tall enough to reach the instruments below the view centre, tested in the headset) keeps them sharp; the periphery is kept at 0.40 (not Pimax's 0.19) because with a
    /// fixed focus the eyes look into it; the focus runs at 1.0x because VD's own quality setting already sets the
    /// resolution. Starting points only, to be tuned in the headset.
    /// </summary>
    public static VrProfile WithQuest3Focus(VrProfile profile) => profile with
    {
        FoveaSource = FoveaSource.Profile, Gaze = GazeMode.Fixed,
        FoveaWidth = 0.55, FoveaHeight = 0.75, PeripheralScale = 0.40, QuadFocusScale = 1.0, QuadEdgeBlend = 0.2,
        QuadVerticalOffset = 0, QuadHorizontalOffset = 0
    };

    /// <summary>
    /// Starting focus values for a Quest Pro on Virtual Desktop: the focus follows the eyes, 0.50 x 0.50 (Quad Views' own
    /// values for Meta headsets, wider than Pimax's because the gaze arrives over the stream), the periphery and focus
    /// resolution as on the Quest 3. Starting points only: not tried in the headset yet.
    /// </summary>
    public static VrProfile WithQuestProFocus(VrProfile profile) => profile with
    {
        QuestPro = true, FoveaSource = FoveaSource.Profile, Gaze = GazeMode.EyeTracked,
        FoveaWidth = 0.50, FoveaHeight = 0.50, PeripheralScale = 0.40, QuadFocusScale = 1.0, QuadEdgeBlend = 0.2,
        QuadVerticalOffset = 0, QuadHorizontalOffset = 0
    };

    /// <summary>
    /// Starting values for a headset with its own SteamVR driver and for a Meta headset over Link: the Quest 3's fixed focus
    /// in the centre, which every headset can run. The pilot chooses Eye tracked where the headset's gaze reaches its
    /// OpenXR runtime. Starting points only: not tried in a headset yet.
    /// </summary>
    public static VrProfile WithSteamVrHeadsetFocus(VrProfile profile) => WithQuest3Focus(profile) with { SteamVrHeadset = true };
    /// <summary>The same for a Pico through PICO Connect.</summary>
    public static VrProfile WithPicoConnectFocus(VrProfile profile) => WithSteamVrHeadsetFocus(profile) with { PicoConnect = true };
    /// <summary>The same for Meta's Link software.</summary>
    public static VrProfile WithMetaLinkFocus(VrProfile profile) => WithQuest3Focus(profile) with { MetaLink = true };

    /// <summary>The Quest Pro rate (72, 80, 90 Hz) nearest to <paramref name="hz"/>; the lower one on a tie.</summary>
    public static double NearestQuestProRefreshHz(double hz) =>
        ProfileValidation.QuestProRefreshHz.OrderBy(rate => Math.Abs(rate - hz)).ThenBy(rate => rate).First();

    /// <summary>The Quest 3 rate (72, 80, 90, 120 Hz) nearest to <paramref name="hz"/>; the lower one on a tie.</summary>
    public static double NearestQuest3RefreshHz(double hz) =>
        ProfileValidation.Quest3RefreshHz.OrderBy(rate => Math.Abs(rate - hz)).ThenBy(rate => rate).First();

    /// <summary>What to do when the route's runtime manifest was not found.</summary>
    public static string RuntimeMissing(VrProfile profile) => profile.OnPicoConnect
        ? "PICO Connect's OpenXR runtime was not found. Install PICO Connect, connect the headset once, then press Check this PC." : profile.OnMetaLink
        ? "Meta's OpenXR runtime was not found. Install Meta Horizon Link, connect the headset once, then press Check this PC." : RuntimeMissing(profile.Runtime);
    public static string RuntimeMissing(RuntimeKind route) => route switch
    {
        RuntimeKind.VirtualDesktop => "Virtual Desktop's OpenXR runtime (VDXR) was not found. Install Virtual Desktop Streamer, then press Check this PC.",
        // Each route reads only its own runtime: SteamVR never provides the Pimax route's, nor Pimax Play the Sboys route's.
        RuntimeKind.SboysSteamVr => "SteamVR's OpenXR runtime was not found. Install SteamVR and start it once, then press Check this PC.",
        _ => "Pimax's OpenXR runtime was not found. Start Pimax Play once, then press Check this PC. With another headset, choose Optimizations only under Headset."
    };
}
