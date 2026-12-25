# Neural tuning and RenoDX settings

The **DLSS** page sets DLSS 5 through Cheeky's DLSS-NR evaluator. The runtime file is `nvngx_dlssnr.dll` version 310.8 or 310.9 (310.9 is faster; both keep the same exports and feature contract). The settings are saved in the profile and written to Cheeky's private INI. While DCS runs, Live mode writes a changed setting within a second and Cheeky reloads its INI, so most controls can be tuned in flight. Every key and its default is in [LEVERS.md](LEVERS.md#cheeky-dlss-5-and-foveated-sr).

RenoDX's DLSS 5 addon uses the `[RenoDX.DLSS5]` names below. The app does not import that file: the same values are set on the DLSS page, in **DLSS 5 image** (Working scale, Intensity, Model style) and under **Advanced image controls** (folded by default; **Structure & appearance**, **Color & transfer**, and **Depth & motion guides**, which is shown only with Developer options). **Reset to defaults** restores the Advanced image controls' defaults below without changing Intensity, Working scale, processing order or the rest of the profile.

| RenoDX key | Tool control / renderer key | Range | Default |
| --- | --- | --- | --- |
| NRIntensity | Intensity / NrIntensity | 0–1 | 1 |
| (model style) | Model style / NrStyle | Standard/Natural/Cinematic | Standard |
| (model preset) | Model / NrPreset | Faster (no key) / Original (1) | Faster |
| NRLocalTone | Local tone / NrLocalToneStrength | 0–200% | 100% |
| NRLocalStructure | Local structure / NrLocalStructureStrength | 0–200% | 100% |
| NRSkinStructure | Skin structure / NrSkinStructureStrength | 0–200% | 100% |
| NRAutoMask | Automatic mask / NrAutomaticMask | Off/on | Off |
| NRUICorrection | UI correction / NrUiCorrection | Off/on | Off |
| NRColorStrength | Color strength / NrColorStrength | 0–200% | 100% |
| NRTransferStrength | Transfer strength / NrHdrTransferStrength | 0–200% | 100% |
| NRPaperWhiteScale | Paper white scale / NrPaperWhiteScale | 0.01–8× | 1× |
| NRDepthMode | Depth convention / NrDepthConvention | Game/normal/reversed | Game |
| NRMVecScaleX | Motion scale X / NrMotionScaleXMultiplier | −4–4× | 1× |
| NRMVecScaleY | Motion scale Y / NrMotionScaleYMultiplier | −4–4× | 1× |

Colour and transfer strength tune Cheeky's colour reconstruction, rather than claiming byte-identical RenoDX implementation. DLSS 5 sees the scene up to paper white; what it changes is carried over to the scene's own colour per channel, so lights and sky above paper white keep their hue. With Quad Views the scene is first brought to DCS's own exposure, so DLSS 5 works on the picture as the display shows it, by day and at night; Paper white scale multiplies that. `NrGameExposure=0` in Cheeky's INI feeds the raw scene light, as 0.8.1 did. Mask and UI settings request model behavior; acceptance/readback does not prove improved HUD quality. Skin structure requires the model's automatic mask path. Leave depth and motion scales at their defaults until captured guides justify changing them.

**Model.** Version 310.9 holds two models. Faster is the one it starts with; Original is the model of version 310.8, picture for picture. For both eyes at 1952×1928 each on an RTX 5090, Original takes 6.3 ms at working scale 0.75 and 8.7 ms at 1, Faster 3.6 ms and 5.1 ms. Version 310.8 has only Original and ignores the key, so the page offers **Model** with a 310.9 file only. Changed in flight, DLSS 5 starts its history again.

The pinned integration has no verified equivalent for global tone, diffuse-white nits, NR-native upscaling, multipass, screenshot keys or ReShade/Streamline hook toggles. These keys are reported as unmapped. The tool uses working-scale reconstruction to reduce neural cost; this is separate from enabling NR-native upscaling. The source comparison is with the user's actual add-on, whose identity strings identify the DLSS-NR 310.8 contract, and the pinned [Cheeky implementation](https://github.com/ClarkCheekyKent/CheekyFoveatedDLSS/tree/d6c18b23d31f7339735114c621bc3f9066e1a32d).

## Hardware evidence

Recorded in October 2026 with the 310.8 runtime.

`scripts/test-combined-gpu.ps1 -NeuralRuntime <nvngx_dlssnr.dll>` validates signed NVIDIA runtime/core binaries and builds an offscreen fixture. Build OFXR's full source libraries first. No game or headset runtime starts.

On the local RTX 5090, the NVIDIA-signed 310.8.0.0 runtime completed 12 neural evaluations across two histories. The test reads actual pixels, executes the exact Quad Views projection shaders with 256-pixel peripheral and 512-pixel focus textures, and passes the composed 512-pixel stereo image to source-built OFXR's NVIDIA synthesizer. It checks peripheral retention, focus presence, an unchanged real frame, two-eye optical-flow timing and synthetic output distinct from passthrough. Non-default tone/structure/skin/mask/UI parameters are applied through the real NGX API. The fixture exercises both NR processing-order settings.

This verifies the GPU stages together. It does not exercise DCS's DLSS inputs or DX11 transport, the focus adapter's real game mapping, the full Quad Views OpenXR layer, Pimax/Sboys presentation, eye tracking, moving cockpit geometry or performance at headset resolution. Runtime signature/version alone is not a functioning DCS-session certificate.
