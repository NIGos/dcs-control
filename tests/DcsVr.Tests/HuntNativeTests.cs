using DcsVr.Core;

namespace DcsVr.Tests;

/// <summary>Frame generation: what is written for the layer and what Last flight says of it afterwards.</summary>
static class HuntNativeTests
{
    public static void Register()
    {
        Test("Motion resolution is NVIDIA's: FidelityFX always runs at its own", () =>
        {
            var p = new VrProfile { FrameGen = FrameGeneration.Nvidia, NvidiaFlowScale = 100 };
            Require(ConfigurationWriters.Ofxr(p).Contains("\nnvidia_input_scale=100") && ConfigurationWriters.Ofxr(p with { FrameGen = FrameGeneration.FidelityFx }).Contains("\nnvidia_input_scale=50"));
        });
    }
}
