namespace DcsVr.Core;

/// <summary>Process Lasso runs on this PC (<see cref="InventorySnapshot.ProcessLassoRunning"/>): it can manage DCS's cores
/// and priority, as CPU Boost does. Its rules are not read, so this is something for the pilot to look at.</summary>
public static class ProcessLasso
{
    /// <summary>Its window and the part that applies its rules, which runs without the window too.</summary>
    internal static readonly string[] ProcessNames = ["ProcessLasso", "ProcessGovernor"];

    /// <summary>It runs while this profile uses CPU Boost, on every route.</summary>
    public static bool BesideCpuBoost(VrProfile profile, InventorySnapshot inventory) => profile.CpuBoost && inventory.ProcessLassoRunning;

    public static ReadinessCheck? Check(VrProfile profile, InventorySnapshot inventory) => !BesideCpuBoost(profile, inventory) ? null
        : new("process-lasso", CheckState.Manual, "Process Lasso", "Process Lasso is running, and it does a similar job to CPU Boost. Let only one of them manage DCS: turn off its rules for DCS, or turn off CPU Boost.");
}
