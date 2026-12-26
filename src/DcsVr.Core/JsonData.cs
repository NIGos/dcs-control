using System.Text.Json;
using System.Text.Json.Serialization;

namespace DcsVr.Core;

/// <summary>A profile setting written to the JSON only when it differs from a new profile's value (JsonData), so a
/// profile that never changed a setting new since 0.7.0 is one 0.7.0 opens.</summary>
[AttributeUsage(AttributeTargets.Property)]
public sealed class WrittenWhenChangedAttribute : Attribute;

public static class JsonData
{
    /// <summary>The first whole number in <paramref name="json"/> the page cannot hold exactly (past 2^53 - 1, where a
    /// JavaScript number rounds), as "path = digits"; null when there is none. Such a value has to travel as a string
    /// (<see cref="DcsInstance.StartTicks"/>). Numbers written with a fraction or an exponent are approximate by intent.</summary>
    public static string? UnsafeInteger(string json)
    {
        using var document = JsonDocument.Parse(json);
        return UnsafeInteger(document.RootElement, "$");
    }

    private static string? UnsafeInteger(JsonElement element, string path)
    {
        switch (element.ValueKind)
        {
            case JsonValueKind.Object:
                foreach (var property in element.EnumerateObject())
                    if (UnsafeInteger(property.Value, path + "." + property.Name) is { } inside) return inside;
                return null;
            case JsonValueKind.Array:
                var index = 0;
                foreach (var item in element.EnumerateArray())
                    if (UnsafeInteger(item, path + "[" + (index++).ToString(System.Globalization.CultureInfo.InvariantCulture) + "]") is { } inside) return inside;
                return null;
            case JsonValueKind.Number:
                var text = element.GetRawText();
                if (text.AsSpan().IndexOfAny('.', 'e', 'E') >= 0) return null;
                // Past 64 bits it is no long: unsafe all the same.
                return System.Numerics.BigInteger.Abs(System.Numerics.BigInteger.Parse(text, System.Globalization.CultureInfo.InvariantCulture)) > DcsInstance.MaxPageInteger ? path + " = " + text : null;
            default: return null;
        }
    }

    public static JsonSerializerOptions Options { get; } = Create(withProfileConverter: true);

    private static JsonSerializerOptions Create(bool withProfileConverter)
    {
        var options = new JsonSerializerOptions
        {
            WriteIndented = true,
            PropertyNamingPolicy = JsonNamingPolicy.CamelCase,
            UnmappedMemberHandling = JsonUnmappedMemberHandling.Disallow,
            Converters = { new JsonStringEnumConverter(allowIntegerValues: false) },
            TypeInfoResolver = new System.Text.Json.Serialization.Metadata.DefaultJsonTypeInfoResolver { Modifiers = { OmitAtDefault } }
        };
        if (withProfileConverter) options.Converters.Add(new VrProfileConverter(Create(withProfileConverter: false)));
        return options;
    }

    /// <summary>A <see cref="VrProfile"/> property marked <see cref="WrittenWhenChangedAttribute"/> is written only when it
    /// differs from the value a new profile has (also when that is not the type's default: 57 cm, true).</summary>
    private static void OmitAtDefault(System.Text.Json.Serialization.Metadata.JsonTypeInfo info)
    {
        if (info.Type != typeof(VrProfile)) return;
        var defaults = new VrProfile();
        var dlssBlock = DlssParts.All.Select(p => p.Json).Append(JsonNamingPolicy.CamelCase.ConvertName(nameof(VrProfile.DlssImprovements))).ToHashSet(StringComparer.Ordinal);
        foreach (var property in info.Properties)
            if (property.AttributeProvider is System.Reflection.PropertyInfo member && member.IsDefined(typeof(WrittenWhenChangedAttribute), false))
            {
                var initial = member.GetValue(defaults);
                property.ShouldSerialize = dlssBlock.Contains(JsonNamingPolicy.CamelCase.ConvertName(member.Name))
                    ? (owner, value) => !Equals(value, initial) || DlssBlockWritten((VrProfile)owner)
                    : (_, value) => !Equals(value, initial);
            }
    }

    /// <summary>The DLSS switches of the first 0.7.4 preview builds (JSON names): separate, off by default and written only
    /// when on; the edge repair also moved the lights.</summary>
    private static readonly string[] OldDlssKeys = ["dlssAutoExposure", "dlssEdgeRepair", "dlssEdgeRepairEffects", "dlssEdgeRepairGlass"];
    /// <summary>DLSS improvements' switch or a part differs from its default: the switch and every part are then written
    /// (false included). A profile without "dlssImprovements" is therefore at the defaults or from before the switch, and
    /// one with it names every part, so a later change of a part's default never changes what a saved profile had.</summary>
    private static bool DlssBlockWritten(VrProfile p)
    {
        var d = new VrProfile();
        return p.DlssImprovements != d.DlssImprovements || DlssParts.All.Any(part => part.Get(p) != part.Get(d));
    }

    /// <summary>DLSS improvements as the pilot had them, from three generations of profile files.
    /// <list type="bullet">
    /// <item>With "dlssImprovements" (the 0.7.4 preview builds from 30ed7cc, and this version): a part that is not written
    /// takes its <see cref="DlssPart.PreviewDefault"/>, the default of the builds that wrote a part only when it differed
    /// from it. So a profile saved there with the switch on and every part at that build's default keeps auto exposure
    /// off, although a new profile has it on. This version writes every part with the switch (and every profile JSON the
    /// app passes around has every part, <see cref="ProfileNode"/>), so nothing is missing then.</item>
    /// <item>Without it, and with one of the separate switches of the first 0.7.4 preview builds on (off by default,
    /// written only when on): the master switch is on, the light motion follows the edge repair (its part then), and every
    /// part keeps the value it had (a part not written was off; vapour and glass ran only with the edge repair).</item>
    /// <item>Without it and with none of those on: the new defaults. The switch was off (nothing of it ran), and turning it
    /// on gives every part (this also covers a preview profile at every default, whose parts had other defaults
    /// then).</item>
    /// </list>
    /// Remove after 0.8 (noted 2026-12-01), with <see cref="OldDlssKeys"/> and <see cref="DlssPart.PreviewDefault"/>: only
    /// the unreleased 0.7.4 trial builds wrote these profiles.</summary>
    public static VrProfile MigrateDlssImprovements(VrProfile profile, JsonElement root)
    {
        if (root.ValueKind != JsonValueKind.Object) return profile;
        if (root.TryGetProperty("dlssImprovements", out _))
        {
            foreach (var part in DlssParts.All)
                if (!root.TryGetProperty(part.Json, out _) && part.Get(profile) != part.PreviewDefault) profile = part.Set(profile, part.PreviewDefault);
            return profile;
        }
        bool On(string key) => root.TryGetProperty(key, out var v) && v.ValueKind == JsonValueKind.True;
        if (!OldDlssKeys.Any(On)) return profile;
        return profile with
        {
            DlssImprovements = true, DlssAutoExposure = On("dlssAutoExposure"), DlssEdgeRepair = On("dlssEdgeRepair"), DlssLightMotion = On("dlssEdgeRepair"),
            // Before, vapour and glass ran only with the edge repair: a part that ran nothing then stays off.
            DlssEdgeRepairEffects = On("dlssEdgeRepairEffects") && On("dlssEdgeRepair"), DlssEdgeRepairGlass = On("dlssEdgeRepairGlass") && On("dlssEdgeRepair"),
        };
    }

    /// <summary>Settings earlier versions saved and this one no longer has: the self-reported limiter, its FPS and the
    /// runtime motion smoothing (preflight lists them as checks you do yourself), the experimental consent and the Sboys
    /// driver folder (the registered driver is used), and Depth boost's transition choice and its key (the dual camera
    /// only moves the depth gradually), the headset tracking (detected, never a setting: it lives on the inventory), and
    /// the derived "usesThreeViews" an earlier 0.7 build saved before Three views was parked, and the derived values earlier 0.7
    /// builds saved and no longer write ([JsonIgnore]: 0.6.6, the release before 0.7, refuses a key it does not know, and these were new in 0.7).
    /// "frameGenFocusLayer", the Focus layer choice of earlier 0.7 builds: foveated frame generation now always sends the
    /// focus as Opaque focus (ConfigurationWriters.QuadViews), whatever an older draft or preset chose. "engineReleaseIdleDlss"
    /// (Free unused DLSS memory, removed in 0.7: on DCS 2.9.31 it released nothing) and its derived "usesReleaseIdleDlss".
    /// "frameGenOcclusionFill" (Fill around moving aircraft, OFXR dcs_motion_occlusion_fill: in the 0.7.1 development
    /// builds only, removed before release: in flight it never fired in the cockpit view and made the external view's
    /// halo worse by day; saved as Off / WithSharpHud / Always,
    /// earlier as a bool), "frameGenOcclusionFillOverHud" (its second bool in the first dev builds).
    /// "usesDepthGrid", a derived value that 0.5.8 alone saved.
    /// Dropped when a profile loads, in any casing.</summary>
    private static readonly HashSet<string> ObsoleteProfileKeys = new(["evenLights", "externalLimiter", "externalLimiterFps", "runtimeReprojection",
        "experimentalAcknowledged", "sboysDriverDirectory", "depthBoostTransition", "depthBoostTransitionKey", "tracking",
        "usesThreeViews", "usesQuadSaccadeTail", "usesQuadLostGazeEase", "usesWaterSkip", "usesIdleEffectSkip", "engineModuleRequired",
        "usesLayerOwnGaze", "usesLayerGaze", "quadSaccadeHoldMs", "quadSaccadeMaxExtend", "frameGenFocusLayer",
        "engineReleaseIdleDlss", "usesReleaseIdleDlss", "frameGenOcclusionFill", "frameGenOcclusionFillOverHud", "usesDepthGrid"], StringComparer.OrdinalIgnoreCase);

    /// <summary>Reads a profile with the plain options, without the <see cref="ObsoleteProfileKeys"/> (unknown keys are
    /// refused), then marks a profile saved without "foveaSource" (written before the setting existed) as using its own
    /// focus values instead of silently switching it to Pimax Play.</summary>
    private sealed class VrProfileConverter(JsonSerializerOptions plain) : JsonConverter<VrProfile>
    {
        public override VrProfile Read(ref Utf8JsonReader reader, Type typeToConvert, JsonSerializerOptions options)
        {
            using var document = JsonDocument.ParseValue(ref reader);
            var profile = (document.RootElement.ValueKind == JsonValueKind.Object && document.RootElement.EnumerateObject().Any(p => ObsoleteProfileKeys.Contains(p.Name))
                ? JsonSerializer.Deserialize<VrProfile>(WithoutObsoleteKeys(document.RootElement), plain)
                : document.Deserialize<VrProfile>(plain)) ?? throw new JsonException("The profile is empty.");
            if (document.RootElement.ValueKind == JsonValueKind.Object && !document.RootElement.TryGetProperty("foveaSource", out _))
                profile = profile with { FoveaSource = FoveaSource.Profile };
            // Periphery DLSS preset K (offered until 0.7) loads as E. M is offered
            // again (fg-ghosting: the transformer model keeps less of old frames than E behind canopy frames).
            if (profile.PeripheryDlssPreset is PeripheryDlssPreset.K) profile = profile with { PeripheryDlssPreset = PeripheryDlssPreset.E };
            // The DLSS card's separate switches of the earlier 0.7.4 preview builds become DLSS improvements and its parts.
            profile = MigrateDlssImprovements(profile, document.RootElement);
            // Without Developer options the developer-only settings load at their safe values (VrProfile.ForPilots).
            return MigrateCloseApps(profile.ForPilots(), document.RootElement.ValueKind == JsonValueKind.Object && document.RootElement.TryGetProperty("freeVram", out _));
        }
        public override void Write(Utf8JsonWriter writer, VrProfile value, JsonSerializerOptions options) => JsonSerializer.Serialize(writer, value, plain);

        private static byte[] WithoutObsoleteKeys(JsonElement profile)
        {
            using var stream = new MemoryStream();
            using (var writer = new Utf8JsonWriter(stream))
            {
                writer.WriteStartObject();
                foreach (var property in profile.EnumerateObject())
                    if (!ObsoleteProfileKeys.Contains(property.Name)) property.WriteTo(writer);
                writer.WriteEndObject();
            }
            return stream.ToArray();
        }
    }

    /// <summary>The CPU Boost "Close when DCS starts" list became Free VRAM before flight. A profile saved before
    /// (<paramref name="hasFreeVram"/> false) keeps doing what it did: the same names are closed when CPU Boost was on,
    /// apps that do not close are ended, nothing is reopened. Names left in the old list of a newer profile join the
    /// Free VRAM list. The old list is always empty afterwards.</summary>
    public static VrProfile MigrateCloseApps(VrProfile profile, bool hasFreeVram)
    {
        var old = profile.BoostCloseApps.Where(n => !string.IsNullOrWhiteSpace(n)).Select(n => n.Trim()).ToArray();
        if (old.Length == 0) return profile.BoostCloseApps.Count == 0 ? profile : profile with { BoostCloseApps = [] };
        if (!hasFreeVram)
            return profile with { FreeVram = profile.CpuBoost, FreeVramApps = old.Distinct(StringComparer.OrdinalIgnoreCase).ToArray(), FreeVramForce = true, FreeVramReopen = false, BoostCloseApps = [] };
        return profile with { FreeVramApps = profile.FreeVramApps.Concat(old).Distinct(StringComparer.OrdinalIgnoreCase).ToArray(), BoostCloseApps = [] };
    }

    /// <summary>The profile settings written only when they differ from their default ([JsonIgnore(WhenWritingDefault)],
    /// [JsonIgnore(WhenWritingNull)] or [WrittenWhenChanged]: profile.json leaves them out at their default, so 0.7.0 still
    /// opens it), camelCase, each with its default as JSON.</summary>
    private static readonly (string Name, System.Text.Json.Nodes.JsonNode? Default)[] WrittenWhenSet = [.. typeof(VrProfile).GetProperties()
        .Where(p => p.IsDefined(typeof(WrittenWhenChangedAttribute), false) || p.GetCustomAttributes(typeof(JsonIgnoreAttribute), false).OfType<JsonIgnoreAttribute>()
            .Any(a => a.Condition is JsonIgnoreCondition.WhenWritingDefault or JsonIgnoreCondition.WhenWritingNull))
        .Select(p => (JsonNamingPolicy.CamelCase.ConvertName(p.Name), JsonSerializer.SerializeToNode(p.GetValue(new VrProfile()), p.PropertyType, Options)))];
    /// <summary>A profile as a JSON object with every setting, those written only when set included at their defaults, so
    /// two profiles compare and merge setting by setting (Live mode: a setting turned off is false, not missing).</summary>
    public static System.Text.Json.Nodes.JsonObject ProfileNode(VrProfile profile)
    {
        var node = System.Text.Json.Nodes.JsonNode.Parse(Serialize(profile))!.AsObject();
        foreach (var (name, value) in WrittenWhenSet)
            if (!node.ContainsKey(name)) node[name] = value?.DeepClone();
        return node;
    }

    public static string Serialize<T>(T value) => JsonSerializer.Serialize(value, Options);
    public static T Deserialize<T>(string text) => JsonSerializer.Deserialize<T>(text, Options)
        ?? throw new InvalidDataException("The JSON document is empty.");
}
