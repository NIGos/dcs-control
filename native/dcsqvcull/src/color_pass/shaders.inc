// The tone map, adaptation and glare shaders
// Part of color_pass.h, included there in its place (inside its namespace); not a header of its own.

inline const char kPsHlsl[] = R"(
#define QV_GLARE_ALLOC 640.0
struct VSO {
  noperspective float4 pos : SV_POSITION0;
  noperspective float4 projPos : TEXCOORD0;
  noperspective float3 worldPos : TEXCOORD1;
};
Texture2D<float4> ComposedMap : register(t0);
StructuredBuffer<float2> avgLuminance : register(t1);
Texture2D<float4> bloomTexture : register(t2);
ByteAddressBuffer qvState : register(t16);
cbuffer cbTonemapParams : register(b0) {
  float dcExposureKey, dcSigmaKey, dcTau, dcExposureCorrection;
  float bloomThreshold, bloomLerpFactor, whiteBalanceFactor, vignetteFactor;
  float4 dcViewport;
  uint2 dcDims; float tmExp; float tmPower;
  float sceneLuminanceMin, sceneLuminanceMax, focusWidth, focusSigma;
  float inputLuminanceMin, inputLuminanceMax, inputLuminanceRange, hwFactor;
  float percentMin, percentMax, operatorGamma, cubeAverageLumAmount;
  float slope, toe, shoulder, blackClip;
  float whiteClip, LUTLogLuminanceMin, LUTLogLuminanceMax, cockpitExposureClamp;
  float2 inputLuminanceScaleOffset; float outputGammaInv; float tpDummy01;
};
cbuffer cAmbientMap : register(b8) { float4 AmbientMap[9]; };
cbuffer cbQvColor : register(b13) {
  float qSrgb, qOwnCurve, qHueKeep, qChromaNorm;
  float qSlope, qToe, qShoulder, qWhiteClip;
  float qWhiteStart, qKeepSat, qSaturation, qDesatAmt;
  float3 qWarm; float qFloorLum;
  float qEvOffset, qDither, qFrame, qUseState;
  float qDt, qTauBright, qTauDark, qMeterFocus;
  float qEqualizeEc, qReset, qHueShadow, qPad1;
  float qNvW, qNvTintR, qNvTintG, qNvTintB;
  float qNvBlur, qNvConeLo, qNvConeHi, qGlareOn;
  float qGlareStrength, qGlareT, qGlareCap, qGlareStreak;
  float qSig0, qSig1, qSig2, qStreakLen;
  float qW0, qW1, qW2, qQuad;
  float qDebug, qAuxOn, qPad2, qPanelGamut;  // R111 qPanelGamut: sRGB -> P3 strength
};
#if QV_STOCK
// R57 psFxStock: vrfx::StockCb's values (the fields it leaves 0 and its 1s) as constants. qFrame stays the buffer's
// (only the aux / dither >= 1 paths read it, both off here); qWhiteStart / qKeepSat are only read by the hue-keep
// path, off here.
#define qSrgb 0.0
#define qOwnCurve 0.0
#define qHueKeep 0.0
#define qHueShadow 0.0
#define qSaturation 1.0
#define qDesatAmt 1.0
#define qWarm float3(1.0, 1.0, 1.0)
#define qFloorLum 0.0
#define qEvOffset 0.0
#define qDither 0.0
#define qUseState 0.0
#define qEqualizeEc 0.0
#define qNvW 0.0
#define qGlareOn 0.0
#define qDebug 0.0
#define qAuxOn 0.0
#define qPanelGamut 0.0
#endif
// R50: this draw's HMD view (0..3; 4 = unknown: no glare / low-pass) and the eye's 1/4-resolution levels.
cbuffer cbQvView : register(b12) { uint qView; uint3 qViewPad; };
Texture2D<float4> qvGlare0 : register(t17);
Texture2D<float4> qvGlare1 : register(t18);
Texture2D<float4> qvGlare2 : register(t19);
Texture2D<float4> qvStreak : register(t20);
Texture2D<float4> qvLow : register(t21);
SamplerState qvLinear : register(s15);
static const float3 LUMW = float3(0.2125, 0.7154, 0.0721);
static const float3 REC = float3(0.2126, 0.7152, 0.0722);
// R111 (color_grade.h kSrgbToP3, ApplyPanelGamut): linear sRGB -> linear DCI-P3 (D65); rows >= 0, summing to 1.
static const float3x3 SRGB_TO_P3 = {0.8224621, 0.1775380, 0.0, 0.0331942, 0.9668058, 0.0, 0.0170826, 0.0723974, 0.9105199};
float PRaw(uint v, uint i) { return asfloat(qvState.Load(256 + v * 64 + i * 4)); }
// DCS's gProj (cPerView +256) as copied at the view's tone-map draw; default column-major packing: P[r][c] at raw
// [c * 4 + r]. q = (P00, P11, ox, oy). A perspective projection without shear, or false.
bool ProjOk(uint v, out float4 q) {
  float p00 = PRaw(v, 0), p11 = PRaw(v, 5), p23 = PRaw(v, 14), p33 = PRaw(v, 15);
  float p03 = PRaw(v, 12), p13 = PRaw(v, 13), p10 = PRaw(v, 1), p01 = PRaw(v, 4);
  q = float4(p00, p11, PRaw(v, 2) / p23, PRaw(v, 6) / p23);
  return abs(p23) > 1e-6 && abs(p33) <= 1e-4 * abs(p23) && p00 > 0.1 && p00 < 50 && abs(p11) > 0.1 && abs(p11) < 50 &&
         abs(p03) <= 1e-4 && abs(p13) <= 1e-4 && abs(p10) <= 0.02 * p00 && abs(p01) <= 0.02 * abs(p11) &&
         abs(q.z) < 4 && abs(q.w) < 4;
}
float SmoothStepQ(float a, float b, float x) {
  float t = saturate((x - a) / (b - a));
  return t * t * (3 - 2 * t);
}
float ScotopicOf(float3 c) {
  float X = dot(c, float3(0.4124, 0.3576, 0.1805)), Y = dot(c, float3(0.2126, 0.7152, 0.0722));
  float Z = dot(c, float3(0.0193, 0.1192, 0.9505));
  if (!(X > 1e-30) || !(Y > 0)) return 0;
  return max(0, Y * (1.33 * (1 + (Y + Z) / X) - 1.68)) * (1.0 / 2.5730);
}
static const uint ditherArray[8][8] = {
  { 0, 32, 8, 40, 2, 34, 10, 42}, {48, 16, 56, 24, 50, 18, 58, 26}, {12, 44, 4, 36, 14, 46, 6, 38},
  {60, 28, 52, 20, 62, 30, 54, 22}, { 3, 35, 11, 43, 1, 33, 9, 41}, {51, 19, 59, 27, 49, 17, 57, 25},
  {15, 47, 7, 39, 13, 45, 5, 37}, {63, 31, 55, 23, 61, 29, 53, 21}};
float Seg(float c0, float c1, float ca, float s, float x) {
  float t = 1 + c1 - c0;
  return 2 * t / (1 + exp((2 * s / t) * (x - ca))) - c1;
}
float Filmic(float x, float sl, float to, float sh, float bc, float wc) {
  float ta = (1 - to - 0.18) / sl - 0.733;
  float sa = (sh - 0.18) / sl - 0.733;
  if (x < ta) return Seg(to, bc, ta, -sl, x);
  if (x < sa) return sl * (x + 0.733) + 0.18;
  return 1 - Seg(sh, wc, sa, sl, x);
}
float SrgbOetf(float l) {
  l = saturate(l);
  return l <= 0.0031308 ? 12.92 * l : 1.055 * pow(l, 1.0 / 2.4) - 0.055;
}
float Max3(float3 v) { return max(v.x, max(v.y, v.z)); }
float Min3(float3 v) { return min(v.x, min(v.y, v.z)); }
// @VRFX_BLOCK@
// R95: the tone map of one HDR colour at pixel px (tw x th: the view's size). main evaluates it once; the symbology
// variant (QV_SYM) a second time on the HDR without the symbology draws, with every other input the same.
float3 QvTone(uint2 px, float3 scene, float3 bloom, uint tw, uint th) {
#if VRFX
  scene = FxDof(px, scene);
#endif
  float adapted = avgLuminance[1].x;
  if (qUseState > 0 && qvState.Load(4) == 1) adapted = asfloat(qvState.Load(0));
  float ec = dcExposureCorrection;
  if (qEqualizeEc > 0 && asfloat(qvState.Load(32)) > 0) ec = asfloat(qvState.Load(44));
  float floorL = qFloorLum > 0 ? qFloorLum : sceneLuminanceMin;
  float lum = clamp(adapted, floorL, sceneLuminanceMax);
  float exposure = exp2(log2(0.18 / lum) + ec + qEvOffset);
  float3 lin = lerp(scene, bloom, bloomLerpFactor) * exposure;
  if (whiteBalanceFactor > 0) lin /= lerp(1, AmbientMap[8].rgb, whiteBalanceFactor);
  lin *= qWarm;
  // R50: the eye's glare and low-pass (computed at its periphery view, this frame), sampled at this pixel's
  // direction: a focus view maps its pixel through its own and the periphery's projection, so both views read the
  // same angular field (no seam); a periphery view only uses it while its eye's focus projection is valid too.
  float3 glare = 0, low = lin;
  if (qAuxOn > 0 && qView < 4) {
    uint e = qView & 1;
    if (asfloat(qvState.Load(64 + e * 4)) == qFrame) {
      float2 uv = (float2(px) + 0.5) / float2(max(tw, 1), max(th, 1));
      float4 qs, qp;
      bool ok = true;
      if (qView >= 2) {
        ok = ProjOk(qView, qs) && ProjOk(e, qp);
        float tx = (uv.x * 2 - 1 - qs.z) / qs.x, ty = (1 - uv.y * 2 - qs.w) / qs.y;
        uv = float2((tx * qp.x + qp.z) * 0.5 + 0.5, 0.5 - (ty * qp.y + qp.w) * 0.5);
      } else if (qQuad > 0) {
        ok = ProjOk(e + 2, qs);
      }
      if (ok) {
        float2 sc = float2(asfloat(qvState.Load(72 + e * 8)), asfloat(qvState.Load(76 + e * 8))) / (4.0 * QV_GLARE_ALLOC);
        float2 auv = clamp(uv * sc, 0.5 / QV_GLARE_ALLOC, sc - 0.5 / (QV_GLARE_ALLOC / 4.0));
        if (qGlareOn > 0) {
          float3 h = qW0 * qvGlare0.SampleLevel(qvLinear, auv, 0).rgb + qW1 * qvGlare1.SampleLevel(qvLinear, auv, 0).rgb +
                     qW2 * qvGlare2.SampleLevel(qvLinear, auv, 0).rgb;
          glare = qGlareStrength * (h + (qvStreak.SampleLevel(qvLinear, auv, 0).rgb - h) * qGlareStreak);
        }
        if (qNvBlur > 0) low = qvLow.SampleLevel(qvLinear, auv, 0).rgb * qWarm;
      }
    }
  }
  float3 pre = lin;  // R50: the light reaching the eye (the rods' input)
  float l = dot(lin, LUMW);
  float wd = sqrt(min(1, l / sceneLuminanceMin * 0.4));
  if (qDesatAmt != 1) wd = 1 + (wd - 1) * qDesatAmt;
  lin = l + (lin - l) * wd;
  if (qSaturation != 1) {
    float l2 = dot(lin, REC);
    float mn = Min3(lin);
    float s = qSaturation;
    if (s > 1 && l2 > mn && l2 > 0) s = min(s, l2 / (l2 - mn));
    lin = max(0, l2 + (lin - l2) * s);
  }
  if (qNvW > 0) {  // R50 night vision: the rod image over the cone image (DCS's dark desaturation kept)
    float Yn = dot(pre, REC);
    float evn = log2(max(Yn, 1e-30) / 0.18);
    float g = 1 - SmoothStepQ(qNvConeLo, qNvConeHi, evn);
    float mxn = Max3(pre), mnn = Min3(pre);
    float sn = mxn > 1e-30 ? (mxn - mnn) / mxn : 0;
    float wn = qNvW * g * (1 - 0.75 * SmoothStepQ(0.6, 0.95, sn) * SmoothStepQ(-3.5, -1.5, evn));
    float vs = ScotopicOf(pre);
    if (qNvBlur > 0) vs += (ScotopicOf(low) - vs) * qNvBlur;
    lin += (vs * float3(qNvTintR, qNvTintG, qNvTintB) - lin) * wn;
  }
  if (qGlareOn > 0) lin += glare * qWarm;
  if (qDebug > 0) lin = glare;
#if VRFX
  lin = FxGVision(px, lin);
#endif
  bool own = qOwnCurve > 0;
  float sl = own ? qSlope : slope, to = own ? qToe : toe, sh = own ? qShoulder : shoulder, wc = own ? qWhiteClip : whiteClip;
  float3 tm;
  tm.r = Filmic(log10(max(lin.r, 1e-30)), sl, to, sh, blackClip, wc);
  tm.g = Filmic(log10(max(lin.g, 1e-30)), sl, to, sh, blackClip, wc);
  tm.b = Filmic(log10(max(lin.b, 1e-30)), sl, to, sh, blackClip, wc);
  if (qHueKeep > 0 || qHueShadow > 0) {
    float l3 = dot(lin, REC);
    float n = l3 + (Max3(lin) - l3) * qChromaNorm;
    float tn = Filmic(log10(max(n, 1e-30)), sl, to, sh, blackClip, wc);
    float3 hp = n > 1e-30 ? lin * (tn / n) : float3(0, 0, 0);
    float tt = saturate((tn - qWhiteStart) / max(1 - qWhiteStart, 1e-4));
    float w = tt * tt * (3 - 2 * tt);
    float mx = Max3(hp), mn = Min3(hp);
    float sIn = mx > 1e-12 ? (mx - mn) / mx : 0;
    w *= 1 - sIn * sIn;
    float hl = dot(hp, REC);
    hp += (hl - hp) * w;
    hl = min(dot(hp, REC), 1);
    mx = Max3(hp);
    if (mx > 0.9) {
      float target = 0.9 + 0.1 * tanh(min((mx - 0.9) / 0.1, 10));
      float k = mx - hl > 1e-6 ? saturate((target - hl) / (mx - hl)) : 1;
      float3 a = hl + (hp - hl) * k;
      float3 b = hp * (target / mx);
      hp = a + (b - a) * qKeepSat;
    }
    float t2 = saturate((tn - 0.05) / 0.30);
    float hk = qHueShadow + (qHueKeep - qHueShadow) * (t2 * t2 * (3 - 2 * t2));
    tm += (hp - tm) * hk;
  }
  if (qPanelGamut > 0) tm += (mul(SRGB_TO_P3, tm) - tm) * qPanelGamut;  // R111 [Color] PanelGamut
  float3 g = pow(abs(clamp(tm, 0, 2)), outputGammaInv);
  uint dm = (uint)(qDither + 0.5);
  if (dm != 1) {
    float lm = dot(g, 0.333333);
    float k = saturate(lm * (1 / 0.285));
    float f = lerp(0.9 + 0.2 * ((ditherArray[px.x % 8][px.y % 8] + 0.5) / 64.0), 1, k);
    g *= f;
  }
  float3 v = g;
  if (qSrgb > 0) {
    float3 ld = pow(max(g, 0), 1 / outputGammaInv);
    v = float3(SrgbOetf(ld.r), SrgbOetf(ld.g), SrgbOetf(ld.b));
  }
  if (dm >= 1) {
    float o = 5.588238 * fmod(qFrame, 64);
    float f = 0.06711056 * (px.x + o) + 0.00583715 * (px.y + o);
    float a = 52.9829189 * frac(f);
    float d = (frac(a) - 0.5) * (0.98 / 255);
    if (v.r > 0 && v.r < 1) v.r += d;
    if (v.g > 0 && v.g < 1) v.g += d;
    if (v.b > 0 && v.b < 1) v.b += d;
  }
  return v;
}
#if QV_SYM
// R95 (symbology.h): the view's window (DCS's target pixels x, y, w, h), its origin in the emission atlas, the alpha
// switch; the accumulated HDR change of the COLLIMATOR / HELMET draws (window texels, fp32); the emission atlas (u1).
// Where the symbology changed the HDR the shader leaves dec(C) (the second evaluation as the target would store it)
// and the coverage alpha there; symbology.h's finalize dispatch right after the draw makes it E = dec(F) - dec(C) from
// the bytes DCS's target holds. Elsewhere in the window it writes E = 0.
cbuffer cbQvSym : register(b10) { int4 qsWin; int4 qsAtl; };
Texture2D<float4> qsAcc : register(t25);
RWTexture2D<float4> qsOut : register(u1);
#if QV_SYM_TEST
RWTexture2D<float4> qsTestC : register(u2);  // tests: C's bytes / 255 (the second evaluation, as the target stores it)
#endif
float QsDec(float c) { return c <= 0.04045 ? c * (1.0 / 12.92) : pow((c + 0.055) * (1.0 / 1.055), 2.4); }
// The bytes the R8G8B8A8_UNORM target stores for v, decoded as Quad Views decodes the swapchain (sRGB).
float3 QsLin8(float3 v) {
  float3 q = floor(saturate(v) * 255.0 + 0.5) * (1.0 / 255.0);
  return float3(QsDec(q.r), QsDec(q.g), QsDec(q.b));
}
void QvSymOut(uint2 px, float3 scene, float3 bloom, uint tw, uint th, float3 v) {
  int2 w = int2(px) - qsWin.xy;
  [branch] if (any(w < 0) || any(w >= qsWin.zw)) return;
  float4 d = qsAcc.Load(int3(w, 0));
  float4 e = float4(0, 0, 0, 0);
  [branch] if (any(d != 0)) {
    float3 vp = QvTone(px, scene - d.rgb, bloom, tw, th);
    e.rgb = QsLin8(vp);  // dec(C); E = dec(F) - dec(C) after the draw (symbology.h FinalizeE: F as stored)
    if (qsAtl.z != 0) {  // the coverage: the target's alpha before the symbology ~0, the added alpha in [0, 1] (R94)
      float pa = ComposedMap.Load(int3(px, 0)).a - d.a;
      e.a = (abs(pa) <= 1.0 / 512.0 && d.a >= -1.0 / 512.0 && d.a <= 1.0 + 1.0 / 512.0) ? saturate(d.a) : 0;
    }
#if QV_SYM_TEST
    qsTestC[qsAtl.xy + w] = float4(floor(saturate(vp) * 255.0 + 0.5) * (1.0 / 255.0), 1);
  } else {
    qsTestC[qsAtl.xy + w] = float4(floor(saturate(v) * 255.0 + 0.5) * (1.0 / 255.0), 0);
#endif
  }
  qsOut[qsAtl.xy + w] = e;
}
#endif
float4 main(VSO i) : SV_Target0 {
  uint2 px = uint2(i.pos.xy);
  float3 scene = ComposedMap.Load(int3(px, 0)).rgb;
  uint tw, th, bw, bh;
  ComposedMap.GetDimensions(tw, th);
  bloomTexture.GetDimensions(bw, bh);
  float3 bloom = 0;
  if (bw > 0 && bh > 0)
    bloom = bloomTexture.Load(int3(min(px * uint2(bw, bh) / max(uint2(tw, th), uint2(1, 1)), uint2(bw - 1, bh - 1)), 0)).rgb;
  float3 v = QvTone(px, scene, bloom, tw, th);
#if QV_SYM
  QvSymOut(px, scene, bloom, tw, th, v);
#endif
  return float4(v, 1);
}
)";

// Log-average luminance of an HDR view on a 32 x 32 grid (CENTER: Gaussian centre weight, the focus views follow the
// gaze); one group of 16 x 16 threads, the result stored at byte SLOT of the state.
inline const char kMeterHlsl[] = R"(
Texture2D<float4> hdr : register(t0);
RWByteAddressBuffer st : register(u0);
groupshared float2 acc[256];
[numthreads(16, 16, 1)]
void main(uint3 gt : SV_GroupThreadID, uint gi : SV_GroupIndex) {
  uint w, h;
  hdr.GetDimensions(w, h);
  float2 a = 0;
  [unroll] for (uint j = 0; j < 2; ++j)
  [unroll] for (uint k = 0; k < 2; ++k) {
    float2 uv = (float2(gt.xy * 2 + uint2(k, j)) + 0.5) / 32.0;
    uint2 p = min(uint2(uv * float2(w, h)), uint2(max(w, 1) - 1, max(h, 1) - 1));
    float l = dot(hdr.Load(int3(p, 0)).rgb, float3(0.2126, 0.7152, 0.0722));
    l = (l > 1e-5 && l < 1e30) ? l : 1e-5;
    float wt = 1;
#if CENTER
    float2 r = uv * 2 - 1;
    wt = exp(-dot(r, r) * (1.0 / (2 * 0.35 * 0.35)));
#endif
    a += float2(log(l) * wt, wt);
  }
  acc[gi] = a;
  GroupMemoryBarrierWithGroupSync();
  [unroll] for (uint s = 128; s > 0; s >>= 1) {
    if (gi < s) acc[gi] += acc[gi + s];
    GroupMemoryBarrierWithGroupSync();
  }
  if (gi == 0) st.Store(SLOT, asuint(exp(acc[0].x / max(acc[0].y, 1e-6))));
}
)";

// The adaptation step (once per frame, view 0): eye-like time constants on top of DCS's adapted luminance.
// At a new scene it first waits for DCS's value (valid is not 1: the pixel shader uses DCS's own). DCS starts a mission
// with a luminance that is still far off: too low for a moment, or a huge one (its first frames; over 1e6 at times)
// that then falls by about 4 per second. Taken as our value it faded away with our own time constants, seconds after
// DCS's picture was right (about 1 restart in 30: too dark).
inline const char kAdaptHlsl[] = R"(
#define QV_CALM_RATE 0.3     // settled: DCS's value changes by less than this per second (ln; 0.3: 8 % from its goal) ...
#define QV_CALM_FRAMES 3     // ... over so many frames in a row
#define QV_FAR_LOW 0.7       // not taken below this x the periphery's log average (settled: 0.9 and up, to 150 at night;
                             // the F10 map stands still at 0.13 .. 0.52 for seconds before a huge value comes)
#define QV_FAR_HIGH 16.0     // nor above this x it, for a value over QV_FAR_LUM (settled values hardly ever are)
#define QV_FAR_LUM 1.0
#define QV_WAIT_MAX 15.0     // s of values between those two after which it is taken as it is
#define QV_SNAP_MAX 0.25     // s: a longer wait goes on from the picture as shown (DCS's value), no step
#define QV_SAME_SCENE 0.2    // after a gap the scene goes on when DCS's value is this near (ln) the one before
#define QV_NO_WAIT 0x80000000u  // the calm word: nothing to wait for
StructuredBuffer<float2> avgLuminance : register(t1);
RWByteAddressBuffer st : register(u0);
cbuffer cbQvColor : register(b0) {
  float qSrgb, qOwnCurve, qHueKeep, qChromaNorm;
  float qSlope, qToe, qShoulder, qWhiteClip;
  float qWhiteStart, qKeepSat, qSaturation, qDesatAmt;
  float3 qWarm; float qFloorLum;
  float qEvOffset, qDither, qFrame, qUseState;
  float qDt, qTauBright, qTauDark, qMeterFocus;
  float qEqualizeEc, qReset, qHueShadow, qPad1;
  float qNvW, qNvTintR, qNvTintG, qNvTintB;
  float qNvBlur, qNvConeLo, qNvConeHi, qGlareOn;
  float qGlareStrength, qGlareT, qGlareCap, qGlareStreak;
  float qSig0, qSig1, qSig2, qStreakLen;
  float qW0, qW1, qW2, qQuad;
};
[numthreads(1, 1, 1)]
void main() {
  // R81: a reset frame. The state is invalid (no blend from it), and so is the focus meter: view 2 writes it after
  // this dispatch, so what it holds now is from a frame before the reset (before Mode 0, a gap, a mission event).
  // R77 snapped onto a target built with it (x (old focus / new periphery)^MeterFocus: 0.42 ln off at a x4 pitch
  // change) and blended from there with the eye-like time constants: the R80 live ramps of 2-3.5 s.
  // The wait for DCS's value starts anew too (DCS's previous value, the seconds waited, the calm frames), unless the
  // scene goes on: then there is nothing to wait for, or the wait that is still on goes on. qReset 1: a new scene; 2: the
  // same one (a mode switch, changed parameters); 3: a gap, the same one if DCS's value is as before (a stall in flight).
  float dcs = avgLuminance[1].x;
  bool usable = dcs > 1e-6 && dcs < 1e6;
  float peri = asfloat(st.Load(16));  // metered right before this dispatch
  bool farOff = dcs < QV_FAR_LOW * peri || dcs > max(QV_FAR_HIGH * peri, QV_FAR_LUM);
  if (qReset != 0) {
    float before = asfloat(st.Load(8));
    bool asBefore = usable && !farOff && before > 0 && abs(log(dcs / before)) < QV_SAME_SCENE;
    if (qReset == 1 || (qReset == 3 && !asBefore)) {
      st.Store(8, 0u);
      st.Store2(24, uint2(0, 0));
      st.Store(52, 0u);
    } else if (st.Load(4) == 1) {
      st.Store2(24, uint2(0, QV_NO_WAIT));
    }
    st.Store(4, 0u);
    st.Store(20, 0u);
  }
  // R77: no usable DCS luminance: nothing (a reset stays pending in the state: valid 0).
  if (!usable) return;
  float target = dcs;
  float foc = asfloat(st.Load(20));
  if (qMeterFocus > 0 && peri > 0 && foc > 0) target *= clamp(pow(foc / peri, qMeterFocus), 0.25, 4.0);
  float prev = asfloat(st.Load(0));
  uint valid = st.Load(4);
  float o = target;
  if (valid == 1 && prev > 0) {
    float tau = target > prev ? qTauBright : qTauDark;
    if (tau > 0) o = exp(lerp(log(prev), log(target), 1 - exp(-qDt / tau)));
  }
  // R81: with focus views and MeterFocus on, the state becomes valid only with a focus meter of this period: until
  // then the pixel shader uses DCS's adapted luminance and each frame starts at its target (no blend), so the frame
  // after the reset (view 2's meter has run) snaps onto the full target. The valid word counts the frames waited
  // (2..8; the pixel shader uses the state only at 1): without a focus meter for 8 frames (no view 2 tone map) the
  // adaptation goes on with the periphery-only target.
  // R86: only while not valid yet (after a reset): once valid it stays valid without a focus meter. Before, valid 1
  // with no meter went back to 2, so without view 2 the state was used 1 frame in 8 (the PS alternated with DCS's).
  uint nextValid = 1u;
  if (valid != 1 && qMeterFocus > 0 && qQuad > 0 && !(foc > 0)) {
    uint waited = valid >= 2 ? valid - 1 : 0;
    nextValid = waited + 1 >= 8 ? 1u : waited + 2;
  }
  // And only once DCS's value has settled; the word stays at 8 (the focus meter is here, or no longer waited for). A
  // value far off the meter is never taken: neither its frames nor its seconds count.
  if (valid != 1) {
    float last = asfloat(st.Load(8)), dt = qReset != 0 ? 0 : qDt;
    float waitedSec = asfloat(st.Load(24)) + dt, nearSec = asfloat(st.Load(52)) + (farOff ? 0 : dt);
    uint calm = st.Load(28);
    if (calm != QV_NO_WAIT) calm = !farOff && last > 0 && abs(log(dcs / last)) < QV_CALM_RATE * qDt ? calm + 1 : 0;
    bool settled = calm >= QV_CALM_FRAMES || nearSec >= QV_WAIT_MAX;  // (QV_NO_WAIT is many frames)
    if (nextValid == 1 && !settled) nextValid = 8;
    if (nextValid == 1 && waitedSec > QV_SNAP_MAX) o = dcs;
    st.Store2(24, uint2(asuint(waitedSec), calm));
    st.Store(52, asuint(nearSec));
  }
  st.Store(0, asuint(o));
  st.Store(4, nextValid);
  st.Store(8, asuint(dcs));
  st.Store(12, asuint(target));
}
)";

// R50: the glare / low-pass chain, run per eye at its periphery view (one source, KERNEL 0..3):
//  0 down:   1/4 resolution, 4 x 4 boxes of the exposed HDR: u1 = the above-threshold (glare) light, u2 = all of it
//            (the night-vision low-pass); thread 0 writes the eye's stamp (this frame, or -1 when the periphery
//            projection is not usable) and the periphery size into the state;
//  1 half:   [1 3 3 1] / 8 tent downsample into the next level (1/8, 1/16): a source's energy is split between
//            the coarse texels by its position (centroid kept), so a coarse level does not move it;
//  2 blur:   separable Gaussian, sigma in tangent units (qSig0..2) times the level's pixels per tangent (from the
//            periphery's own projection), so the halo has the same angular size in every view and in both eyes;
//  3 streak: 6 spikes (3 lines at 15 / 75 / 135 deg) from the blurred 1/8 level (so a spike's width is angular,
//            sigma 0.35 x radius, not a texel), exponential fall-off over qStreakLen (tangent units),
//            energy-normalised.
// Allocation: level 0 is 640 x 640 (a periphery up to 2560 px; a wider one: GlareWide), level 1 320, level 2 160; level l texel i covers
// periphery pixels [i, i + 1) x 4 x 2^l, so a periphery uv maps to uv x W / 2560 in every level (QV_GLARE_ALLOC = the
// level 0 allocation).
inline const char kGlareHlsl[] = R"(
#define QV_GLARE_ALLOC 640.0
cbuffer cbQvColor : register(b0) {
  float qSrgb, qOwnCurve, qHueKeep, qChromaNorm;
  float qSlope, qToe, qShoulder, qWhiteClip;
  float qWhiteStart, qKeepSat, qSaturation, qDesatAmt;
  float3 qWarm; float qFloorLum;
  float qEvOffset, qDither, qFrame, qUseState;
  float qDt, qTauBright, qTauDark, qMeterFocus;
  float qEqualizeEc, qReset, qHueShadow, qPad1;
  float qNvW, qNvTintR, qNvTintG, qNvTintB;
  float qNvBlur, qNvConeLo, qNvConeHi, qGlareOn;
  float qGlareStrength, qGlareT, qGlareCap, qGlareStreak;
  float qSig0, qSig1, qSig2, qStreakLen;
  float qW0, qW1, qW2, qQuad;
  float qDebug, qAuxOn, qPad2, qPad3;
};
cbuffer cbTonemapParams : register(b1) {
  float dcExposureKey, dcSigmaKey, dcTau, dcExposureCorrection;
  float bloomThreshold, bloomLerpFactor, whiteBalanceFactor, vignetteFactor;
  float4 dcViewport;
  uint2 dcDims; float tmExp; float tmPower;
  float sceneLuminanceMin, sceneLuminanceMax, focusWidth, focusSigma;
};
cbuffer cbQvDispatch : register(b2) { uint qEye, qLevel, qDir, qDispPad; };
Texture2D<float4> src : register(t0);
StructuredBuffer<float2> avgLuminance : register(t1);
RWByteAddressBuffer st : register(u0);
RWTexture2D<float4> dst : register(u1);
RWTexture2D<float4> dstLow : register(u2);
SamplerState lin : register(s0);
static const float3 REC = float3(0.2126, 0.7152, 0.0722);
float PRaw(uint v, uint i) { return asfloat(st.Load(256 + v * 64 + i * 4)); }
bool ProjOk(uint v, out float4 q) {
  float p00 = PRaw(v, 0), p11 = PRaw(v, 5), p23 = PRaw(v, 14), p33 = PRaw(v, 15);
  float p03 = PRaw(v, 12), p13 = PRaw(v, 13), p10 = PRaw(v, 1), p01 = PRaw(v, 4);
  q = float4(p00, p11, PRaw(v, 2) / p23, PRaw(v, 6) / p23);
  return abs(p23) > 1e-6 && abs(p33) <= 1e-4 * abs(p23) && p00 > 0.1 && p00 < 50 && abs(p11) > 0.1 && abs(p11) < 50 &&
         abs(p03) <= 1e-4 && abs(p13) <= 1e-4 && abs(p10) <= 0.02 * p00 && abs(p01) <= 0.02 * abs(p11) &&
         abs(q.z) < 4 && abs(q.w) < 4;
}
uint2 PeriSize() { return uint2(asfloat(st.Load(72 + qEye * 8)), asfloat(st.Load(76 + qEye * 8))); }
uint2 LevelSize(uint l) {
  uint2 s = (PeriSize() + 3) / 4;
  [unroll] for (uint k = 0; k < 2; ++k) if (k < l) s = (s + 1) / 2;
  return max(s, uint2(1, 1));
}
// Pixels per tangent unit of level l (x, y) from the periphery projection.
float2 PxPerTan(uint l) {
  float4 q;
  ProjOk(qEye, q);
  return float2(q.x, abs(q.y)) * float2(PeriSize()) * 0.5 / float(4u << l);
}
#ifndef QV_WIDE
#define QV_WIDE 1
#endif
#if KERNEL == 0
float3 Bright(float3 c) {
  float e = dot(c, REC);
  if (!(e > 0)) return 0;
  float k = 0.5 * qGlareT;
  float s = clamp(e - qGlareT + k, 0, 2 * k);
  float f = max(s * s / (4 * k), e - qGlareT) / e;
  if (e > qGlareCap) f *= qGlareCap / e;
  return c * f;
}
[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
  uint w, h;
  src.GetDimensions(w, h);
  float adapted = avgLuminance[1].x;
  if (qUseState > 0 && st.Load(4) == 1) adapted = asfloat(st.Load(0));
  float ec = dcExposureCorrection;
  if (qEqualizeEc > 0 && asfloat(st.Load(32)) > 0) ec = asfloat(st.Load(44));
  float floorL = qFloorLum > 0 ? qFloorLum : sceneLuminanceMin;
  float ex = exp2(log2(0.18 / clamp(adapted, floorL, sceneLuminanceMax)) + ec + qEvOffset);
  if (id.x == 0 && id.y == 0) {
    float4 q;
    st.Store(64 + qEye * 4, asuint(ProjOk(qEye, q) ? qFrame : -1.0));
#if QV_WIDE > 1
    st.Store(72 + qEye * 8, asuint(float((w + QV_WIDE - 1) / QV_WIDE)));
    st.Store(76 + qEye * 8, asuint(float((h + QV_WIDE - 1) / QV_WIDE)));
#else
    st.Store(72 + qEye * 8, asuint(float(w)));
    st.Store(76 + qEye * 8, asuint(float(h)));
#endif
  }
  float3 b = 0, n = 0;
#if QV_WIDE > 1  // a texel takes 8 x 8 or 16 x 16 px
  const uint f = 4 * QV_WIDE;
  uint2 o = uint2((w + f - 1) / f, (h + f - 1) / f);
  if (id.x >= o.x || id.y >= o.y) return;
  [loop] for (uint m = 0; m < f * f; ++m) {
    float3 c = src.Load(int3(min(id.xy * f + uint2(m % f, m / f), uint2(w - 1, h - 1)), 0)).rgb * ex;
    c = (c.r >= 0 && c.g >= 0 && c.b >= 0 && c.r < 1e30 && c.g < 1e30 && c.b < 1e30) ? c : 0;
    n += c;
    b += Bright(c);
  }
  dst[id.xy] = float4(b / (f * f), 1);
  dstLow[id.xy] = float4(n / (f * f), 1);
#else
  uint2 o = uint2((w + 3) / 4, (h + 3) / 4);
  if (id.x >= o.x || id.y >= o.y) return;
  [unroll] for (uint j = 0; j < 4; ++j)
  [unroll] for (uint i = 0; i < 4; ++i) {
    float3 c = src.Load(int3(min(id.xy * 4 + uint2(i, j), uint2(w - 1, h - 1)), 0)).rgb * ex;
    c = (c.r >= 0 && c.g >= 0 && c.b >= 0 && c.r < 1e30 && c.g < 1e30 && c.b < 1e30) ? c : 0;
    n += c;
    b += Bright(c);
  }
  dst[id.xy] = float4(b * (1.0 / 16), 1);
  dstLow[id.xy] = float4(n * (1.0 / 16), 1);
#endif
}
#elif KERNEL == 1
[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
  uint2 o = LevelSize(qLevel), s = LevelSize(qLevel - 1);
  if (id.x >= o.x || id.y >= o.y) return;
  const float wt[4] = {0.125, 0.375, 0.375, 0.125};
  float3 a = 0;
  [unroll] for (int j = 0; j < 4; ++j)
  [unroll] for (int i = 0; i < 4; ++i)
    a += src.Load(int3(clamp(int2(id.xy) * 2 + int2(i, j) - 1, int2(0, 0), int2(s) - 1), 0)).rgb * (wt[i] * wt[j]);
  dst[id.xy] = float4(a, 1);
}
#elif KERNEL == 2
[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
  uint2 o = LevelSize(qLevel);
  if (id.x >= o.x || id.y >= o.y) return;
  float sig = (qLevel == 0 ? qSig0 : qLevel == 1 ? qSig1 : qSig2) * PxPerTan(qLevel)[qDir];
  // The pyramid (4 x 4 box, tent downsamples) and the bilinear read-back already blur by about half a texel
  // (variance 0.25 / 0.37 / 0.41 texel^2 at levels 0 / 1 / 2): only the rest is added, so the PSF has the same
  // angular size at any resolution.
  sig = sqrt(max(sig * sig - (qLevel == 0 ? 0.25 : qLevel == 1 ? 0.37 : 0.41), 0));
  if (!(sig >= 0.3)) {
    dst[id.xy] = src.Load(int3(id.xy, 0));
    return;
  }
  int r = min((int)ceil(4 * sig), 32);
  int2 d = qDir == 0 ? int2(1, 0) : int2(0, 1);
  float3 a = 0;
  float ws = 0, k2 = -0.5 / (sig * sig);
  for (int k = -r; k <= r; ++k) {
    float wk = exp(k * k * k2);
    int2 p = clamp(int2(id.xy) + d * k, int2(0, 0), int2(o) - 1);
    a += src.Load(int3(p, 0)).rgb * wk;
    ws += wk;
  }
  dst[id.xy] = float4(a / ws, 1);
}
#elif KERNEL == 4
// The night low-pass as an angle: the 4 px box at 1074 px (P00 0.781) is right as it is; more pixels per angle add the
// missing variance (texel^2; a box and the bilinear read are 0.25). Under half a texel^2 three taps hold it exactly.
[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
  uint2 o = LevelSize(0);
  if (id.x >= o.x || id.y >= o.y) return;
  float sig = QV_LOW_SIGMA * PxPerTan(0)[qDir];
  float v = sig * sig - 0.25;
  if (!(v >= 0.02)) {
    dst[id.xy] = src.Load(int3(id.xy, 0));
    return;
  }
  int2 d = qDir == 0 ? int2(1, 0) : int2(0, 1);
  int r = v < 0.5 ? 1 : min((int)ceil(4 * sqrt(v)), 32);
  float3 a = 0;
  float ws = 0;
  for (int k = -r; k <= r; ++k) {
    float wk = v < 0.5 ? (k == 0 ? 1 - v : 0.5 * v) : exp(k * k * (-0.5 / v));
    a += src.Load(int3(clamp(int2(id.xy) + d * k, int2(0, 0), int2(o) - 1), 0)).rgb * wk;
    ws += wk;
  }
  dst[id.xy] = float4(a / ws, 1);
}
#else
[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
  uint2 o = LevelSize(1);
  if (id.x >= o.x || id.y >= o.y) return;
  float2 ppt = PxPerTan(1);
  float2 hi = (float2(o) - 0.5) / (QV_GLARE_ALLOC / 2.0), lo = 0.5 / (QV_GLARE_ALLOC / 2.0);
  float2 c = (float2(id.xy) + 0.5) / (QV_GLARE_ALLOC / 2.0);
  float3 a = 0;
  float ws = 0;
  [unroll] for (uint dd = 0; dd < 3; ++dd) {
    float an = radians(15.0 + 60.0 * dd);
    float2 step = float2(cos(an), -sin(an)) * qStreakLen * ppt / (12.0 * (QV_GLARE_ALLOC / 2.0));
    [unroll] for (uint k = 1; k <= 12; ++k) {
      float wk = exp(-4.0 * k / 12.0);
      a += (src.SampleLevel(lin, clamp(c + step * k, lo, hi), 0).rgb +
            src.SampleLevel(lin, clamp(c - step * k, lo, hi), 0).rgb) * wk;
      ws += 2 * wk;
    }
  }
  dst[id.xy] = float4(a / ws, 1);
}
#endif
)";
