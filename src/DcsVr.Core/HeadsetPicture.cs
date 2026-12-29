namespace DcsVr.Core;

/// <summary>How large the picture bundled Quad Views hands to the headset is (<see cref="VrProfile.HeadsetPicture"/>).</summary>
public enum HeadsetPictureSize
{
    /// <summary>As fine as the focus area, but the headset's own size where normal frame generation would need several GB more.</summary>
    Recommended,
    /// <summary>As fine as the focus area DCS draws, like Quad-Views-Foveated without the app.</summary>
    FocusArea,
    /// <summary>The pilot's own size, at most as fine as the focus area.</summary>
    Custom,
}

/// <summary>The picture for the headset with a draft: its size per eye and the video memory it needs with frame generation.</summary>
/// <param name="Scale">Times the size the headset asks for.</param>
/// <param name="GigabytesAt100">The same settings at the headset's own size.</param>
public sealed record HeadsetPictureEstimate(double Scale, int Width, int Height, double Gigabytes, double GigabytesAt100, bool FrameGeneration);

/// <summary>
/// The size of the composed picture (Quad Views' stereo_output_multiplier, OFXR's foveated_single_layer_scale) and what it
/// costs. DCS's own work does not depend on it: it draws the focus area at Focus resolution either way (GitHub #94).
/// The memory is counted in pictures of one eye at 4 bytes a pixel. Sources, all at 5424 × 5356 on an RTX 5090: OFXR's own
/// count (vram_registry) and DCS's usage, rounds 20261222-0850 and 20261224-0607; the model gives 10.9 GB for the 10.7 GB
/// seen at 125% before the size was held at 100%. Another runtime can keep more or fewer copies, so it is shown as "about".
/// </summary>
public static class HeadsetPicture
{
    /// <summary>The composed swapchain: three images for each eye. All there is without frame generation, or with the foveated
    /// kind, which works on the two Quad Views pictures before they are composed.</summary>
    private const double Composed = 6;
    /// <summary>Normal frame generation at 2× to 3×, the runtime's own copies included; always 2× has one generated image less.</summary>
    private const double Normal = 65, NormalTwice = 52, LowMemory = 26;
    /// <summary>Foveated frame generation, in pictures of one eye's focus area and periphery together.</summary>
    private const double FoveatedLayers = 30;

    public const double Least = .7, Most = 2;

    /// <summary>Normal frame generation works on the whole picture, so its memory grows with it.</summary>
    private static bool WholePictureFrameGen(VrProfile p) => p.FrameGen != FrameGeneration.Off && !p.Desktop && !p.UsesFoveatedFrameGen;

    /// <summary>Times the size the headset asks for. <paramref name="memoryBytes"/>: the card's, null when unknown.</summary>
    public static double Scale(VrProfile p, long? memoryBytes)
    {
        var focus = Math.Max(1, p.QuadFocusScale);
        return p.HeadsetPicture switch
        {
            HeadsetPictureSize.FocusArea => focus,
            HeadsetPictureSize.Custom => Math.Min(p.HeadsetPictureScale, focus),
            // Pimax asks for a picture far larger than its panel already; a card short of memory has no room to spare.
            _ => WholePictureFrameGen(p) && (VramAdvice.IsShortForFrameGen(p, memoryBytes) || (p.OnPimaxHeadset && !p.UsesLowMemoryFrameGen)) ? 1 : focus,
        };
    }

    /// <summary>For the draft with the focus values it flies (Pimax Play's when it follows them); null without bundled Quad
    /// Views, or while the size the headset asks for is not known (<see cref="PimaxFovea.ReadEyeResolution"/>).</summary>
    public static HeadsetPictureEstimate? Estimate(VrProfile draft, (int Width, int Height)? eye, long? memoryBytes)
    {
        if (draft.Desktop || !draft.UsesBundledQuadViews || eye is not { Width: > 0, Height: > 0 } size) return null;
        var p = PimaxFovea.Resolve(draft).Profile; var scale = Scale(p, memoryBytes);
        double pixels = (double)size.Width * size.Height;
        var layers = pixels * (p.FoveaWidth * p.FoveaHeight * p.QuadFocusScale * p.QuadFocusScale + p.PeripheralScale * p.PeripheralScale);
        double Gigabytes(double at) => ((!WholePictureFrameGen(p) ? Composed : p.UsesLowMemoryFrameGen ? LowMemory : p.FrameGenFactor == 2 ? NormalTwice : Normal) * pixels * at * at
            + (p.UsesFoveatedFrameGen ? FoveatedLayers * layers : 0)) * 4 / (1024.0 * 1024 * 1024);
        return new(scale, (int)Math.Round(size.Width * scale), (int)Math.Round(size.Height * scale), Math.Round(Gigabytes(scale), 1), Math.Round(Gigabytes(1), 1), p.FrameGen != FrameGeneration.Off);
    }
}
