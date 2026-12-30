using System.IO;
using System.Text.Json;
using DcsVr.Core;

namespace DcsVr.App;

// The checks: after every edit, Check this PC, and the profile proposed from what this PC runs.
internal sealed partial class WebBridge
{
    /// <summary>Every edit: the checks and the dxgi.dll question follow the draft as it is now (the page shows them
    /// without a full refresh). A draft that cannot be read yet (a value being typed) only drops the plan.
    /// The DCS-status poll asks again with the same draft (keep): Review files and the checks stay.</summary>
    private async Task<string> Changed(string? id, JsonElement data)
    {
        if (!(data.ValueKind == JsonValueKind.Object && data.TryGetProperty("keep", out var keep) && keep.ValueKind == JsonValueKind.True)) Invalidate();
        if (data.ValueKind != JsonValueKind.Object || !data.TryGetProperty("profile", out _)) return Reply(id, new { invalidated = true });
        try { ReadDraft(data); }
        catch (Exception e) when (e is JsonException or InvalidDataException or KeyNotFoundException or InvalidOperationException) { return Reply(id, new { invalidated = true }); }
        // Off the UI thread: the checks read the applied record (its lock) and the dxgi.dll check hashes files.
        var draftNow = _profile; await RereadDcsSettings();
        var (route, issues, foreignDxgi, headsetRefresh, ownQuadViews, addOnOffers, addOns) = await Task.Run(() => { var active = ActiveRoute(); return (active, Issues(active), service.ForeignDxgi(draftNow, CurrentInventory), HeadsetRefresh.Detect(draftNow), OwnQuadViewsView(draftNow), AddOnOffers.For(draftNow, CurrentInventory, service.PerceptionLayerPresent, service.LoadedGraphicsAddon(draftNow, CurrentInventory)), OtherLayers.AddOns(draftNow, CurrentInventory, service.PerceptionLayerPresent)); });
        // The headset button is drawn from the same look at this PC as the checks.
        return Reply(id, new { invalidated = true, issues, activeRoute = new { route = route.Id, summary = route.Summary }, headsetPicture = HeadsetPicture.Estimate(draftNow, _eyeResolution, GpuInfo.DcsAdapter?.MemoryBytes), foreignDxgi, headsetRefresh, ownQuadViews, addOnOffers, addOns, engine = EngineView(draftNow), dcsSettings = _inventory.DcsSettings });
    }
    /// <summary>Check this PC: a new scan, then every automatic check.</summary>
    /// <param name="guidedSetup">The draft is the guided setup's candidate (<see cref="Handle"/>): the reply is the report alone.</param>
    private async Task<string?> CheckReadiness(string? id, bool guidedSetup)
    {
        Invalidate(); await Capture();
        _readiness = await Task.Run(() => Readiness.Check(_profile, CurrentInventory, service));
        if (FoveaFact(_profile) is { } fact)
            _readiness = _readiness with { Checks = [.. _readiness.Checks, new("pimax-fovea", fact.Severity == IssueSeverity.Warning ? CheckState.Warning : CheckState.Pass, "Focus area from Pimax Play", fact.Message)] };
        _status = _readiness.CanPrepare ? "Automatic checks done. Confirm the items under Check yourself." : "Setup needs attention. Resolve the listed blockers, then check again.";
        // The wizard reads this report; afterwards (in Handle, even on an error) the page's draft, paths and scan come
        // back, and the Checks page does not show a check made with the candidate.
        if (guidedSetup) return Reply(id, new { readiness = _readiness });
        _report = JsonData.Serialize(_readiness);
        return null;
    }
    /// <summary>Proposes a profile from the running headset route and existing tool settings. Nothing is applied
    /// until the user accepts it and previews.</summary>
    private async Task<string> Detect(string? id)
    {
        EnsureInteractive();
        await Capture();
        var detection = await Task.Run(() => SetupDetection.Detect(_profile, CurrentInventory, new DetectionSources { SavedRuntimes = service.SavedRuntime }));
        _activeRoute = (DateTime.UtcNow, detection.Active);
        var detectedRefresh = await Task.Run(() => HeadsetRefresh.Detect(detection.Profile));
        return Reply(id, new { profile = JsonData.ProfileNode(detection.Profile), detected = detection.Detected, notes = detection.Notes, active = detection.Active.Summary,
            activeRoute = new { route = detection.Active.Id, summary = detection.Active.Summary }, headsetRefresh = detectedRefresh });
    }
}
