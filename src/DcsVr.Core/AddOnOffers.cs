namespace DcsVr.Core;

/// <summary>What Home offers about the VR add-ons and other programs found on this PC: one click for what this profile needs. Each goes
/// away when its choice is made (or closed for good on the page).</summary>
public static class AddOnOffers
{
    /// <summary>Keep VectorXR head rotation (<see cref="VectorXr.OffersHeadRotation"/>).</summary>
    public const string HeadRotation = "headRotation";
    /// <summary>OpenXR Toolkit off for DCS (<see cref="OtherLayers.OffersToolkitOff"/>).</summary>
    public const string ToolkitOff = "toolkitOff";
    /// <summary>CPU Boost or Process Lasso, not both (<see cref="ProcessLasso.BesideCpuBoost"/>).</summary>
    public const string OneCpuManager = "oneCpuManager";

    /// <summary>ReShade loads into DCS and keeps parts of Engine Optimizations off: alone, with VREM, or with another add-on.</summary>
    public const string ReShade = "reShade", ReShadeVrem = "reShadeVrem", ReShadeAddOn = "reShadeAddOn";

    /// <param name="graphics">What wraps DCS's graphics with this profile (<see cref="ControlService.LoadedGraphicsAddon"/>).</param>
    /// <param name="perceptionLayerPresent">As for <see cref="DeploymentPlanner.LoadsOwnLayers"/>.</param>
    public static IReadOnlyList<string> For(VrProfile profile, InventorySnapshot inventory, bool perceptionLayerPresent = true, GraphicsAddon? graphics = null) =>
        [.. new (bool On, string Id)[]
        {
            (OtherLayers.OffersToolkitOff(profile, inventory, perceptionLayerPresent), ToolkitOff),
            (ProcessLasso.BesideCpuBoost(profile, inventory), OneCpuManager),
            (VectorXr.OffersHeadRotation(profile, inventory), HeadRotation),
            (profile.EngineRuns && graphics is { IsReShade: true, Loads: true }, graphics is { HasOtherAddOn: true } ? ReShadeAddOn : graphics is { HasVrem: true } ? ReShadeVrem : ReShade),
        }.Where(o => o.On).Select(o => o.Id)];
}
