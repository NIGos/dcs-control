// DCS Control (0099): foveated single layer (`[ofxr] foveated_single_layer`).
//
// With foveated frame generation the application (Quad Views, dcsvr_two_layers) submits two projection layers per
// eye, the periphery and the focus, and the layer synthesizes each on its own (the GPU saving). Handed to the runtime
// as two layers, the runtime composes them itself, with per-layer distortion: its chromatic aberration correction
// samples red and blue across the focus layer's border (a coloured line there), and wherever the focus alpha is below
// 1 it shows its own periphery under the focus, which on some frames is not the one the focus was composed against
// (a flickering rectangle). This pass does the runtime's composition before the runtime sees anything: one image per
// eye at the periphery's field of view, at the runtime's recommended size, written with alpha 1, submitted as ONE
// opaque projection layer. No layer border is left for the distortion to sample across, and nothing for the runtime
// to blend.
//
// The blend is the one the runtime does with the two layers (measured on Pimax, tools/runtime-probe): on the stored
// (encoded) values, the focus layer's colour over the periphery by the focus layer's alpha. Quad Views' opaque focus
// (dcsvr_two_layers_alpha 3) chooses its focus colour so that exactly this blend gives its own single-layer
// composition (ProjectionPS.hlsl's fade, sharpening, edge match, Far depth: all already in the focus layer), so the
// result is Quad Views' composed image. Real and generated frames go through the same pass.
//
//   alpha mode 0  the focus layer is opaque (no SOURCE_ALPHA): its colour inside its field of view.
//              1  SOURCE_ALPHA | UNPREMULTIPLIED: focus * a + periphery * (1 - a).
//              2  SOURCE_ALPHA, premultiplied (the OpenXR default): focus + periphery * (1 - a).
//
// Each source and the target is read and written through a view chosen by the CPU (a typeless runtime texture gets
// UNORM views: the stored bytes as they are). encode = 1: the view returns linear values (a typed sRGB resource) and
// the pass encodes them first, so the blend is still on the encoded values; decode = 1: the target view is sRGB and
// encodes on write, so the pass hands it the linear value of the encoded result.
//
// Geometry: the output covers the periphery view's field of view (its pose); a pixel's direction is rotated into the
// focus view's frame (the identity when the two share a pose, as Quad Views' do) and projected with the focus view's
// tangents. Both sources are sampled bilinear within their sub-images (clamped half a texel inside, so nothing outside
// a sub-image is ever read).

cbuffer ComposeConstants : register(b0) {
    float4 peripheryRect;  // output uv -> periphery texture uv: xy scale, zw offset
    float4 peripheryClamp; // texture uv limits: xy min, zw max
    float4 focusRect;      // focus view uv -> focus texture uv: xy scale, zw offset
    float4 focusClamp;     // texture uv limits: xy min, zw max
    float4 outputTan;      // the output view's tangents: left, right, up, down
    float4 focusTan;       // the focus view's tangents: left, right, up, down
    float4 rotation0;      // rows of the rotation output view -> focus view (xyz)
    float4 rotation1;
    float4 rotation2;
    uint4 modes;           // x alpha mode, y periphery encode, z focus encode, w output decode
};

Texture2DArray peripheryImage : register(t0);
Texture2DArray focusImage : register(t1);
SamplerState linearClamp : register(s0);

float3 ComposeLinearToSrgb(float3 c) {
    c = saturate(c);
    float3 low = c * 12.92;
    float3 high = 1.055 * pow(c, 1.0 / 2.4) - 0.055;
    return float3(c.r <= 0.0031308 ? low.r : high.r, c.g <= 0.0031308 ? low.g : high.g,
        c.b <= 0.0031308 ? low.b : high.b);
}

float3 ComposeSrgbToLinear(float3 c) {
    c = saturate(c);
    float3 low = c / 12.92;
    float3 high = pow((c + 0.055) / 1.055, 2.4);
    return float3(c.r <= 0.04045 ? low.r : high.r, c.g <= 0.04045 ? low.g : high.g,
        c.b <= 0.04045 ? low.b : high.b);
}

struct ComposeVertex {
    float4 position : SV_Position;
    float2 uv : TEXCOORD0;
};

ComposeVertex FoveatedComposeVS(uint id : SV_VertexID) {
    ComposeVertex output;
    output.uv = float2((id << 1) & 2, id & 2);
    output.position = float4(output.uv * float2(2, -2) + float2(-1, 1), 0, 1);
    return output;
}

float3 FoveatedComposeColour(float2 uv) {
    const float2 peripheryUv = clamp(uv * peripheryRect.xy + peripheryRect.zw, peripheryClamp.xy, peripheryClamp.zw);
    float3 periphery = peripheryImage.SampleLevel(linearClamp, float3(peripheryUv, 0), 0).rgb;
    if (modes.y != 0) {
        periphery = ComposeLinearToSrgb(periphery);
    }
    float3 colour = periphery;
    const float3 direction = float3(lerp(outputTan.x, outputTan.y, uv.x), lerp(outputTan.z, outputTan.w, uv.y), -1);
    const float3 inFocus = float3(dot(rotation0.xyz, direction), dot(rotation1.xyz, direction), dot(rotation2.xyz, direction));
    [branch] if (inFocus.z < 0) {
        const float2 tangent = inFocus.xy / -inFocus.z;
        const float2 focusUv = (tangent - focusTan.xz) / (focusTan.yw - focusTan.xz);
        [branch] if (all(focusUv >= 0) && all(focusUv <= 1)) {
            const float2 textureUv = clamp(focusUv * focusRect.xy + focusRect.zw, focusClamp.xy, focusClamp.zw);
            float4 focus = focusImage.SampleLevel(linearClamp, float3(textureUv, 0), 0);
            if (modes.z != 0) {
                focus.rgb = ComposeLinearToSrgb(focus.rgb);
            }
            if (modes.x == 0) {
                colour = focus.rgb;
            } else if (modes.x == 1) {
                colour = focus.rgb * focus.a + periphery * (1 - focus.a);
            } else {
                colour = focus.rgb + periphery * (1 - focus.a);
            }
        }
    }
    colour = saturate(colour);
    return modes.w != 0 ? ComposeSrgbToLinear(colour) : colour;
}

float4 FoveatedComposePS(ComposeVertex input) : SV_Target {
    return float4(FoveatedComposeColour(input.uv), 1);
}
