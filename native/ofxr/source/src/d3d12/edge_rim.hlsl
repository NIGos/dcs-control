// The soft edge of "Fast head-turn compensation" (docs/EDGE_LEAD.md): what stands left and right of a finished picture, where DCS drew nothing.
// A guess, not scenery: the light of the picture's nearest point, blurred more the farther out.
//
// EdgeRimReducePS makes a small copy of the periphery image, so the blur needs few taps. EdgeRimPaintPS draws the two strips.
// Sums are in linear light; what is read and written is what foveated_compose.hlsl reads and writes there, so the strip begins
// with the very colour the picture ends with.

cbuffer EdgeRimConstants : register(b0) {
    float4 peripheryRect;  // picture uv -> periphery texture uv: xy scale, zw offset
    float4 peripheryClamp; // texture uv limits: xy min, zw max
    float4 pictureTan;     // the picture's tangents: left, right, up, down
    float4 outputTan;      // those of the picture with its strips
    uint4 modes;           // x the texels read are encoded, y the output is
};

Texture2DArray peripheryImage : register(t0);
Texture2DArray reducedImage : register(t1);
SamplerState linearClamp : register(s0);

static const float kDegrees = 57.29577951;
static const float kBlur = 0.3;       // degrees at the picture's border
static const float kBlurGrowth = 0.6; // more of it for each degree outward
static const float kInward = 0.15;    // how far into the picture the taps go, in blurs
static const float kSharpUntil = 0.5; // degrees over which the picture's own border goes over into the blurred one

float3 ToLinear(float3 c) {
    c = saturate(c);
    const float3 low = c / 12.92, high = pow((c + 0.055) / 1.055, 2.4);
    return float3(c.r <= 0.04045 ? low.r : high.r, c.g <= 0.04045 ? low.g : high.g, c.b <= 0.04045 ? low.b : high.b);
}
float3 ToEncoded(float3 c) {
    c = saturate(c);
    const float3 low = c * 12.92, high = 1.055 * pow(c, 1.0 / 2.4) - 0.055;
    return float3(c.r <= 0.0031308 ? low.r : high.r, c.g <= 0.0031308 ? low.g : high.g, c.b <= 0.0031308 ? low.b : high.b);
}
float3 Periphery(float2 uv) {
    const float2 at = clamp(uv * peripheryRect.xy + peripheryRect.zw, peripheryClamp.xy, peripheryClamp.zw);
    const float3 c = peripheryImage.SampleLevel(linearClamp, float3(at, 0), 0).rgb;
    return modes.x != 0 ? ToLinear(c) : c;
}

struct FullscreenVertex {
    float4 position : SV_Position;
    float2 uv : TEXCOORD0;
};

float4 EdgeRimReducePS(FullscreenVertex input) : SV_Target {
    const float2 texel = float2(ddx(input.uv.x), ddy(input.uv.y));
    float3 sum = 0;
    [unroll] for (int y = 0; y < 4; ++y) {
        [unroll] for (int x = 0; x < 4; ++x) {
            sum += Periphery(input.uv + (float2(x, y) - 1.5) / 4 * texel);
        }
    }
    return float4(sum / 16, 1);
}

float2 PictureUv(float2 tangent) { return (tangent - pictureTan.xz) / (pictureTan.yw - pictureTan.xz); }

float4 EdgeRimPaintPS(FullscreenVertex input) : SV_Target {
    const float2 t = float2(lerp(outputTan.x, outputTan.y, input.uv.x), lerp(outputTan.z, outputTan.w, input.uv.y));
    // The point of the picture's side border that is nearest by angle, not in the same row: a horizon does not bend there.
    const float border = clamp(t.x, pictureTan.x, pictureTan.y);
    const float2 q = float2(border, clamp(t.y * (1 + border * border) / (1 + t.x * border), pictureTan.w, pictureTan.z));
    const float length2 = 1 + dot(q, q);
    const float beyond = kDegrees * acos(min(1, (dot(t, q) + 1) / sqrt((dot(t, t) + 1) * length2)));
    const float2 blur = (kBlur + kBlurGrowth * beyond) / kDegrees * sqrt(length2) * sqrt(1 + q * q); // as tangents at q
    const float2 outward = (t - q) / (length(t - q) + 1e-9);
    static const float kInwardWeights[3] = {0.5, 0.3, 0.2};
    float3 sum = 0;
    float weights = 0;
    [unroll] for (int i = -3; i <= 3; ++i) {
        [unroll] for (int j = 0; j < 3; ++j) {
            const float along = i * 0.5, weight = exp(-0.5 * along * along / 0.5625) * kInwardWeights[j];
            const float2 at = q + (float2(-outward.y, outward.x) * along - outward * j * kInward) * blur;
            sum += weight * reducedImage.SampleLevel(linearClamp, float3(saturate(PictureUv(at)), 0), 0).rgb;
            weights += weight;
        }
    }
    const float3 colour = lerp(Periphery(PictureUv(q)), sum / weights, smoothstep(0, kSharpUntil, beyond));
    return float4(modes.y != 0 ? ToEncoded(colour) : colour, 1);
}
