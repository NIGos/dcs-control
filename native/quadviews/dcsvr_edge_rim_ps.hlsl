// The soft edge of "Fast head-turn compensation" (docs/EDGE_LEAD.md): what stands left and right of a finished picture, where DCS drew nothing.
// A guess, not scenery: the light of the picture's nearest point, blurred more the farther out. The same picture as OFXR's
// edge_rim.hlsl paints: a change belongs into both. Drawn by dcsvr_edge_rim.h.
//
// First (paint 0) a small copy of the periphery image, so the blur needs few taps, then (paint 1) the two strips. Sums are in
// linear light; what is read and written is what ProjectionPS.hlsl reads and writes, so the strip begins with the very colour
// the picture ends with.

cbuffer EdgeRimConstants : register(b0) {
    float4 pictureTan; // the picture's tangents: left, right, up, down
    float4 outputTan;  // those of the picture with its strips
    float2 outputSize; // pixels of what is drawn to
    uint encoded;      // texels read and written are encoded, not light
    uint paint;
};

Texture2D peripheryImage : register(t0); // the whole view
Texture2D reducedImage : register(t1);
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
    const float3 c = peripheryImage.SampleLevel(linearClamp, uv, 0).rgb;
    return encoded != 0 ? ToLinear(c) : c;
}

float4 Reduce(float2 uv) {
    float3 sum = 0;
    [unroll] for (int y = 0; y < 4; ++y) {
        [unroll] for (int x = 0; x < 4; ++x) {
            sum += Periphery(uv + (float2(x, y) - 1.5) / 4 / outputSize);
        }
    }
    return float4(sum / 16, 1);
}

float2 PictureUv(float2 tangent) { return (tangent - pictureTan.xz) / (pictureTan.yw - pictureTan.xz); }

float4 Paint(float2 uv) {
    const float2 t = float2(lerp(outputTan.x, outputTan.y, uv.x), lerp(outputTan.z, outputTan.w, uv.y));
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
            sum += weight * reducedImage.SampleLevel(linearClamp, saturate(PictureUv(at)), 0).rgb;
            weights += weight;
        }
    }
    const float3 colour = lerp(Periphery(PictureUv(q)), sum / weights, smoothstep(0, kSharpUntil, beyond));
    return float4(encoded != 0 ? ToEncoded(colour) : colour, 1);
}

float4 main(in float4 position : SV_POSITION) : SV_TARGET {
    const float2 uv = position.xy / outputSize;
    [branch] if (paint == 0) {
        return Reduce(uv);
    }
    return Paint(uv);
}
