using System.Text.Json;

namespace DcsVr.Core;

/// <summary>A part of DLSS improvements (<see cref="VrProfile.DlssImprovements"/>): everything the app knows about it in
/// one place. <see cref="DlssParts.All"/> drives the engine module's [DLSS] lines (ConfigurationWriters), the live table
/// (LiveSettings), the profile's JSON rule and migration (JsonData), Last flight (LastFlight, DiagnosticsRan) and the
/// interface's Parts fold (sent to the page as window.dcsCatalog), so a new part is one entry here plus its profile
/// property.</summary>
/// <param name="Json">The profile property's JSON name (profile.json, the interface's field id).</param>
/// <param name="Get">The part's own switch.</param>
/// <param name="Set">The profile with the part's switch set.</param>
/// <param name="PreviewDefault">Its default in the 0.7.4 preview builds (30ed7cc) that wrote a part only when it differed
/// from that default: a profile with "dlssImprovements" and without this key had this value.</param>
/// <param name="IniKey">The engine module's [DLSS] key.</param>
/// <param name="IniOn">The value written while the part runs.</param>
/// <param name="IniOff">The value written while DLSS improvements run and the part is off; null: not written (the
/// module's default is off).</param>
/// <param name="IniComment">The comment above the key, without "(live)".</param>
/// <param name="Live">The module applies it in flight; false: DCS's next mission load (the DLSS creation flags).</param>
/// <param name="Label">The interface's label: it names the trouble it removes.</param>
/// <param name="Help">The interface's one-line help.</param>
/// <param name="SummaryName">Its name in the module's "dlss repair: summary" line; null: none (auto exposure).</param>
/// <param name="LogCounters">Its own work counters in that line (key=value tokens): the part worked when any of them is above 0.</param>
public sealed record DlssPart(string Json, Func<VrProfile, bool> Get, Func<VrProfile, bool, VrProfile> Set, bool PreviewDefault,
    string IniKey, string IniOn, string? IniOff, string IniComment, bool Live, string Label, string Help,
    string? SummaryName, IReadOnlyList<string> LogCounters)
{
    /// <summary>Its value in a new profile.</summary>
    public bool Default => Get(new VrProfile());
}

public static class DlssParts
{
    /// <summary>The parts in the order of the [DLSS] lines (the engine module's test fixtures pin it, native/dcsqvcull/test/app_ini).</summary>
    public static IReadOnlyList<DlssPart> All { get; } =
    [
        new("dlssAutoExposure", p => p.DlssAutoExposure, (p, v) => p with { DlssAutoExposure = v }, false,
            "ForceAutoExposure", "1", null, "DLSS works out the exposure itself", false,
            "DLSS auto exposure", "DLSS sets the exposure itself.",
            null, []),
        new("dlssEdgeRepair", p => p.DlssEdgeRepair, (p, v) => p with { DlssEdgeRepair = v }, true,
            "EdgeRepair", "1", null, "Trails behind canopy frames and aircraft: what a nearer object just uncovered, from the current frame", true,
            "Canopy frame and aircraft trails", "Cuts down the trail of copies that canopy frames and aircraft leave behind when you turn your head.",
            "edge trails", ["applied"]),
        // Always written (0 when off); the module's own default is 0 as well.
        new("dlssLightMotion", p => p.DlssLightMotion, (p, v) => p with { DlssLightMotion = v }, true,
            "EdgeRepairLightMotion", "1", "0", "Lights and afterburner flames take the motion of the aircraft they sit on", true,
            "Light and afterburner trails", "Lights and afterburner flames move with the aircraft instead of leaving dots behind.",
            "light motion", ["lightinj"]),
        new("dlssEdgeRepairEffects", p => p.DlssEdgeRepairEffects, (p, v) => p with { DlssEdgeRepairEffects = v }, true,
            "EdgeRepairParticles", "25", null, "Wing vapour and LERX vortices take the motion of their aircraft", true,
            "Wing vapour trails", "Wing vapour and LERX vortices move with the aircraft instead of smearing behind it.",
            "wing vapour", ["vapourdraws", "vapourdepth"]),
        new("dlssEdgeRepairGlass", p => p.DlssEdgeRepairGlass, (p, v) => p with { DlssEdgeRepairGlass = v }, true,
            "EdgeRepairGlass", "10", null, "The edges of the cockpit glass move with the cockpit, not with the world outside", true,
            "Cockpit glass trails", "The edges of the canopy and HUD glass move with the cockpit when you turn your head.",
            "cockpit glass", ["glassdraws"]),
    ];

    /// <summary>The parts as the interface builds its Parts fold from them (window.dcsCatalog.dlssParts): those that work in
    /// flight first, then the one applied at the next mission (auto exposure).</summary>
    public static IEnumerable<object> Catalog => All.OrderBy(p => !p.Live).Select(p => new { json = p.Json, label = p.Label, help = p.Help, live = p.Live, @default = p.Default });
}

/// <summary>The tables the interface builds controls from before its first state arrives, as the script the app runs in
/// the page before any of the page's own (WebHost): window.dcsCatalog = { dlssParts }.</summary>
public static class PageCatalog
{
    public static string Script => "window.dcsCatalog=" + JsonSerializer.Serialize(new { dlssParts = DlssParts.Catalog }) + ";";
}
