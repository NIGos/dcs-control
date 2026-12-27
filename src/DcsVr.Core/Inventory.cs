using System.Text.Json.Serialization;

namespace DcsVr.Core;

public sealed record FileFact(string Path, bool Exists, string? Version, string? Sha256);
public sealed record LayerFact(string Scope, string ManifestPath, bool Enabled, string? Name, string? LibraryPath, bool LibraryExists);
public sealed record DriverFact(string Name, string Directory, bool LibraryExists, bool Blocked, string? Version = null);
public sealed record InventorySnapshot
{
    public DateTimeOffset CapturedAt { get; init; } = DateTimeOffset.UtcNow;
    public string? DcsExecutable { get; init; }
    public string? OptionsPath { get; init; }
    public string? ActiveRuntime { get; init; }
    public string? PimaxRuntime { get; init; }
    public string? SteamVrRuntime { get; init; }
    /// <summary>Virtual Desktop's OpenXR runtime manifest (VDXR, virtualdesktop-openxr.json); null when not installed.</summary>
    public string? VirtualDesktopRuntime { get; init; }
    /// <summary>Meta's own OpenXR runtime manifest (the Link software, oculus_openxr_64.json); null when not installed.</summary>
    [JsonIgnore(Condition = JsonIgnoreCondition.WhenWritingNull)] public string? MetaRuntime { get; init; }
    /// <summary>PICO Connect's OpenXR runtime manifest; null when it is not installed.</summary>
    [JsonIgnore(Condition = JsonIgnoreCondition.WhenWritingNull)] public string? PicoRuntime { get; init; }
    public string? PimaxVersion { get; init; }
    /// <summary>The active OpenXR runtime's name when it is neither Pimax's nor SteamVR's (Varjo, Meta, Virtual Desktop,
    /// Windows Mixed Reality…); null for those two or when none is registered.</summary>
    public string? OtherOpenXrRuntime => OpenXrRuntimeNames.Other(ActiveRuntime);
    public bool DcsRunning { get; init; }
    public TrackingKind Tracking { get; init; }
    public IReadOnlyList<FileFact> Files { get; init; } = [];
    public IReadOnlyList<LayerFact> Layers { get; init; } = [];
    public IReadOnlyList<DriverFact> Drivers { get; init; } = [];
    public IReadOnlyDictionary<string, string> DcsSettings { get; init; } = new Dictionary<string, string>();
    public IReadOnlyList<string> Observations { get; init; } = [];
    public IReadOnlyList<string> LimiterProcesses { get; init; } = [];
    /// <summary>Process Lasso runs (<see cref="ProcessLasso"/>).</summary>
    [JsonIgnore(Condition = JsonIgnoreCondition.WhenWritingDefault)] public bool ProcessLassoRunning { get; init; }
    public string? AutoexecPath { get; init; }
    public string? AutoexecMaxFps { get; init; }
    public bool AutoexecPacingUnknown { get; init; }
    /// <summary>autoexec.cfg sets HUD_MFD_after_DLSS = true (DCS draws the HUD and MFDs after DLSS, so DLSS 5 never
    /// smears them); null when there is no autoexec.cfg.</summary>
    public bool? AutoexecHudAfterDlss { get; init; }
}
