using System.Text.Json;
using System.Text.Json.Serialization;
using System.Text.RegularExpressions;

namespace DcsVr.Core;

/// <summary>Fast head-turn compensation (docs/EDGE_LEAD.md) in the layers' files: OFXR turns DCS's views to where the head will point, and
/// the layer that puts the picture together (OFXR, or Quad Views without frame generation) gives it a soft edge. The keys
/// are written only while the option is on, so without it the files are what they were.</summary>
internal static partial class EdgeLead
{
    /// <summary>The soft edge at the left and right side of the picture, in degrees (the layers take 0 to 4). 0 leaves it out.</summary>
    internal const int RimDegrees = 2;

    /// <summary>OFXR's lines, last in [ofxr]: while <paramref name="on"/> the look ahead, and the soft edge where
    /// <paramref name="p"/> has one drawn. The soft edge stands here also when Quad Views draws it: with it the look ahead
    /// is calmer.</summary>
    internal static string OfxrLines(VrProfile p, bool on) => on ? "\nedge_lead=1" + (p.UsesEdgeRim ? $"\nedge_rim={RimDegrees}" : "") : "";
    /// <summary>Quad Views' line, last in [exe:DCS]: it draws the soft edge itself without frame generation.</summary>
    internal static string QuadLines(VrProfile p, bool on) => on && p.UsesQuadEdgeRim ? $"\ndcsvr_edge_rim={RimDegrees}" : "";

    /// <summary>A planned file of a DCS that runs since <paramref name="started"/>, with the option switched
    /// <paramref name="on"/> or off now. The soft edge goes off and on again only where DCS started with one: its picture is
    /// made that size at the start. Without it the look ahead runs by itself, with its own settings, until the next launch.</summary>
    internal static byte[] InFlight(byte[] content, string file, VrProfile started, bool on)
    {
        var text = IniFile.Decode(content); var quad = file == LiveSettings.QuadFile;
        var wanted = Lines().Replace(text, "");
        if ((quad ? QuadLines(started, on) : OfxrLines(started, on)) is { Length: > 0 } lines
            && wanted.LastIndexOf(quad ? "\ndcsvr_far_depth_toggle=" : "\ncursor_templates=", StringComparison.Ordinal) is >= 0 and var last)
            wanted = wanted.Insert(wanted.IndexOf('\n', last + 1), lines);
        return wanted == text ? content : IniFile.Encode(wanted, content);
    }

    [GeneratedRegex(@"\n(?:edge_lead|edge_rim|dcsvr_edge_rim)=[^\r\n]*")] private static partial Regex Lines();
}

/// <summary>A switch of a profile file that is on only where the file says exactly true. Anything else, also from a later
/// version, is off, and the rest of the profile loads.</summary>
public sealed class OnlyTrueConverter : JsonConverter<bool>
{
    public override bool HandleNull => true;
    public override bool Read(ref Utf8JsonReader reader, Type type, JsonSerializerOptions options)
    {
        var on = reader.TokenType == JsonTokenType.True;
        reader.Skip();
        return on;
    }
    public override void Write(Utf8JsonWriter writer, bool value, JsonSerializerOptions options) => writer.WriteBooleanValue(value);
}
