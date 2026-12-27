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

    /// <param name="perceptionLayerPresent">As for <see cref="DeploymentPlanner.LoadsOwnLayers"/>.</param>
    public static IReadOnlyList<string> For(VrProfile profile, InventorySnapshot inventory, bool perceptionLayerPresent = true) =>
        [.. new (bool On, string Id)[]
        {
            (OtherLayers.OffersToolkitOff(profile, inventory, perceptionLayerPresent), ToolkitOff),
            (ProcessLasso.BesideCpuBoost(profile, inventory), OneCpuManager),
            (VectorXr.OffersHeadRotation(profile, inventory), HeadRotation),
        }.Where(o => o.On).Select(o => o.Id)];
}
