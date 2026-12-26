// A stand-in for the headset's OpenXR runtime and its compositor, for the probe's edge mode (EDGE.md, test-edge-probe.ps1).
// Built as LibPVRClient64.dll into bin\fake, beside a copy of probe_run.exe, which loads it from its own folder in place of
// Pimax's: so the probe runs the code it runs on the headset, mirrors included. It turns every layer by its own pose, bends
// the picture with a lens like the one read from the stored captures of 2026-11-15, each colour a little differently, and
// fades it at the panel's border. EDGE_FAKE holds words separated by commas: what it does wrong.
//   clip       cuts a picture at the display's field of view before it turns it
//   short      turns by nine tenths of what the pose asks
//   line       reads red only up to today's edge: a coloured line there
//   untracked  the head is not tracked and the mirrors stay dark
//   asleep     the session never comes to the front
//   refuse     refuses the session
//   nomirror   has no mirrors
//   hardware   runs on the first graphics card, not on WARP
//   paced      keeps to 90 frames a second, like a headset, for a look at how steady the times are
#define XR_USE_PLATFORM_WIN32
#define XR_USE_GRAPHICS_API_D3D11
#define NOMINMAX
#include <windows.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <dxgi1_4.h>
#include <openxr/openxr.h>
#include <openxr/openxr_platform.h>
#include <openxr/openxr_loader_negotiation.h>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <string>
#include <vector>
#pragma comment(lib, "d3dcompiler.lib")
#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dxgi.lib")

static bool Wrong(const char* word) {
  const char* v = getenv("EDGE_FAKE"); return v && (std::string(",") + v + ",").find(std::string(",") + word + ",") != std::string::npos;
}

static const int kEye = 1440;                                                       // mirror pixels of one eye, both ways
static const float kFov[2][4] = {{-1.52926588f, 1.03239238f, 1.26479411f, -1.26479411f}, // tangents: left, right, up, down
                                 {-1.03239238f, 1.52926588f, 1.26479411f, -1.26479411f}};
static XrQuaternionf Mul(XrQuaternionf a, XrQuaternionf b) {
  return {a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y, a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
          a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w, a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z};
}
static const XrQuaternionf kHead = Mul({0, 0.17364818f, 0, 0.98480775f}, {-0.08715574f, 0, 0, 0.99619470f}); // 20 left, 10 down

// ---- the lens: panel pixel -> tangent in the panel's own axes, which are canted by 2 degrees ----
static const float kCant = 0.03472f; // radians, outward
static std::vector<float> LensMap(int eye) {
  const double k[5] = {0.61931, -0.32276, 0.24257, -0.088, 0.01135}, scale = 989.284, aspect = 1.08077;
  auto bend = [&](double r) { double f = 1, p = 1; for (double c : k) { p *= r * r; f += c * p; } return r / f; };
  // Past 1.6 the polynomial is no lens any more: straight on from there, into the corners.
  double last = bend(1.6), slope = (last - bend(1.59)) / 0.01;
  std::vector<double> table(6001); for (int i = 0; i <= 6000; ++i) { double r = i * 0.0005; table[size_t(i)] = r < 1.6 ? bend(r) : last + (r - 1.6) * slope; }
  std::vector<float> map(size_t(kEye) * kEye * 2);
  double cx = eye ? 695.562 : 743.435, cy = 700.257;
  for (int y = 0; y < kEye; ++y) for (int x = 0; x < kEye; ++x) {
    double u = (x + 0.5 - cx) / scale, v = -(y + 0.5 - cy) / (scale * aspect), bent = sqrt(u * u + v * v), r = 3; size_t lo = 0, hi = 6000;
    if (bent < table[hi]) { while (hi - lo > 1) { size_t mid = (lo + hi) / 2; (table[mid] <= bent ? lo : hi) = mid; } r = 0.0005 * (double(lo) + (bent - table[lo]) / (table[hi] - table[lo])); }
    double grow = bent > 1e-9 ? r / bent : 1; float* o = &map[(size_t(y) * kEye + x) * 2]; o[0] = float(u * grow); o[1] = float(v * grow);
  }
  return map;
}
static const char kShader[] = R"(
cbuffer Layer : register(b0) { float4 turn[3]; float4 fov; float4 display; float2 cant; float clipIt; float lineIt; float4 panel; }
Texture2D picture : register(t0); Texture2D<float2> lens : register(t1); SamplerState blend : register(s0);
void vs(uint id : SV_VertexID, out float4 pos : SV_Position) { pos = float4(id == 2 ? 3 : -1, id == 1 ? 3 : -1, 0, 1); }
float2 Toward(float2 bent, float grow) { // a point of the panel -> where in the picture that colour is read
  float3 p = float3(bent * grow, -1), v = float3(p.x * cant.x - p.z * cant.y, p.y, p.x * cant.y + p.z * cant.x);
  float3 d = float3(dot(turn[0].xyz, v), dot(turn[1].xyz, v), dot(turn[2].xyz, v)); return d.z < -0.05 ? -d.xy / d.z : float2(99, 99);
}
float2 Uv(float2 t) { return float2((t.x - fov.x) / (fov.y - fov.x), (fov.z - t.y) / (fov.z - fov.w)); }
float4 ps(float4 pos : SV_Position) : SV_Target {
  int2 at = int2(pos.x - panel.x, pos.y); float2 bent = lens[at], g = Toward(bent, 1), r = Toward(bent, 1.005), b = Toward(bent, 0.9965), u = Uv(g);
  if (any(u < 0) || any(u > 1)) discard;
  if (clipIt > 0 && (g.x < display.x || g.x > display.y)) discard;
  float3 c = float3(picture.SampleLevel(blend, Uv(r), 0).r, picture.SampleLevel(blend, u, 0).g, picture.SampleLevel(blend, Uv(b), 0).b);
  if (lineIt > 0 && ((r.x > display.y && g.x <= display.y) || (r.x < display.x && g.x >= display.x))) c.r = 0;
  float2 q = abs(float2(at) + 0.5 - 720) / float2(722, 775); float rim = saturate((1 - pow(pow(q.x, 5) + pow(q.y, 5), 0.2)) * 50);
  return float4(c * rim, 1);
}
float4 dark(float4 pos : SV_Position) : SV_Target { return float4(3, 4, 6, 255) / 255; }
float4 notice(float4 pos : SV_Position) : SV_Target { return float4(0.8, 0.8, 0.85, 1); }
)";
struct LayerConstants { float turn[3][4], fov[4], display[4], cant[2], clip, line, panel[4]; };

// ---- state: one instance, one session, like the probe ----
struct FakeChain { std::vector<ID3D11Texture2D*> images; std::vector<ID3D11ShaderResourceView*> views; uint32_t next = 0, last = 0; };
static ID3D11Device* g_dev = nullptr; static ID3D11DeviceContext* g_ctx = nullptr;
static ID3D11Texture2D* g_mirror = nullptr; static ID3D11RenderTargetView* g_target = nullptr; static ID3D11ShaderResourceView* g_lens[2];
static ID3D11VertexShader* g_vs = nullptr; static ID3D11PixelShader *g_ps = nullptr, *g_dark = nullptr, *g_notice = nullptr; static ID3D11Buffer* g_constants = nullptr; static ID3D11SamplerState* g_smooth = nullptr;
static std::deque<XrSessionState> g_events; static int g_mirrorOn[2]; static long long g_frame = 0; static XrTime g_time = 0; static HANDLE g_shared = nullptr;

static void Compose(const XrCompositionLayerProjection* const* layers, uint32_t count) {
  float black[4] = {0, 0, 0, 1}; g_ctx->ClearRenderTargetView(g_target, black); g_ctx->OMSetRenderTargets(1, &g_target, nullptr);
  g_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST); g_ctx->VSSetShader(g_vs, nullptr, 0); g_ctx->PSSetSamplers(0, 1, &g_smooth); g_ctx->PSSetConstantBuffers(0, 1, &g_constants);
  for (UINT eye = 0; eye < 2; ++eye) {
    D3D11_VIEWPORT vp{float(eye) * kEye, 0, float(kEye), float(kEye), 0, 1}; g_ctx->RSSetViewports(1, &vp);
    g_ctx->PSSetShader(Wrong("untracked") ? g_dark : g_ps, nullptr, 0);
    for (uint32_t i = 0; i < count; ++i) {
      const XrCompositionLayerProjectionView& v = layers[i]->views[eye]; auto* chain = reinterpret_cast<FakeChain*>(v.subImage.swapchain);
      // Head in the axes of the picture: the inverse of the picture's pose times the head's.
      XrQuaternionf p = v.pose.orientation, q = Mul({-p.x, -p.y, -p.z, p.w}, kHead);
      if (Wrong("short")) { float a = 0.9f * 2 * acosf(fminf(1, fabsf(q.w))), n = sqrtf(q.x * q.x + q.y * q.y + q.z * q.z), s = n > 1e-6f ? sinf(a / 2) / n * (q.w < 0 ? -1 : 1) : 0; q = {q.x * s, q.y * s, q.z * s, cosf(a / 2)}; }
      LayerConstants c{}; const float m[3][3] = {{1 - 2 * (q.y * q.y + q.z * q.z), 2 * (q.x * q.y - q.z * q.w), 2 * (q.x * q.z + q.y * q.w)},
        {2 * (q.x * q.y + q.z * q.w), 1 - 2 * (q.x * q.x + q.z * q.z), 2 * (q.y * q.z - q.x * q.w)}, {2 * (q.x * q.z - q.y * q.w), 2 * (q.y * q.z + q.x * q.w), 1 - 2 * (q.x * q.x + q.y * q.y)}};
      for (int r = 0; r < 3; ++r) for (int k = 0; k < 3; ++k) c.turn[r][k] = m[r][k];
      c.fov[0] = tanf(v.fov.angleLeft); c.fov[1] = tanf(v.fov.angleRight); c.fov[2] = tanf(v.fov.angleUp); c.fov[3] = tanf(v.fov.angleDown);
      memcpy(c.display, kFov[eye], sizeof(c.display)); float cant = eye ? kCant : -kCant; c.cant[0] = cosf(cant); c.cant[1] = sinf(cant);
      c.clip = Wrong("clip") ? 1.f : 0.f; c.line = Wrong("line") ? 1.f : 0.f; c.panel[0] = float(eye) * kEye;
      g_ctx->UpdateSubresource(g_constants, 0, nullptr, &c, 0, 0);
      ID3D11ShaderResourceView* in[2] = {chain->views[chain->last], g_lens[eye]}; g_ctx->PSSetShaderResources(0, 2, in); g_ctx->Draw(3, 0);
    }
    if (g_frame < 120) { // the runtime's own notice, as after every start of a session
      D3D11_VIEWPORT box{float(eye) * kEye + 420, 420, 600, 500, 0, 1}; g_ctx->RSSetViewports(1, &box); g_ctx->PSSetShader(g_notice, nullptr, 0); g_ctx->Draw(3, 0);
    }
  }
  ID3D11ShaderResourceView* none[2] = {}; g_ctx->PSSetShaderResources(0, 2, none); ID3D11RenderTargetView* off = nullptr; g_ctx->OMSetRenderTargets(1, &off, nullptr); g_ctx->Flush();
}
static bool StartCompositor(ID3D11Device* device) {
  g_dev = device; g_dev->GetImmediateContext(&g_ctx);
  D3D11_TEXTURE2D_DESC td{UINT(kEye) * 2, UINT(kEye), 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE, 0, D3D11_RESOURCE_MISC_SHARED};
  IDXGIResource* res = nullptr; if (FAILED(g_dev->CreateTexture2D(&td, nullptr, &g_mirror)) || FAILED(g_dev->CreateRenderTargetView(g_mirror, nullptr, &g_target)) || FAILED(g_mirror->QueryInterface(&res)) || FAILED(res->GetSharedHandle(&g_shared))) return false;
  res->Release();
  for (int e = 0; e < 2; ++e) { std::vector<float> map = LensMap(e); D3D11_TEXTURE2D_DESC ld{UINT(kEye), UINT(kEye), 1, 1, DXGI_FORMAT_R32G32_FLOAT, {1, 0}, D3D11_USAGE_IMMUTABLE, D3D11_BIND_SHADER_RESOURCE, 0, 0};
    D3D11_SUBRESOURCE_DATA sd{map.data(), UINT(kEye) * 8, 0}; ID3D11Texture2D* t = nullptr; if (FAILED(g_dev->CreateTexture2D(&ld, &sd, &t)) || FAILED(g_dev->CreateShaderResourceView(t, nullptr, &g_lens[e]))) return false; t->Release(); }
  struct { const char *entry, *model; } parts[4] = {{"vs", "vs_5_0"}, {"ps", "ps_5_0"}, {"dark", "ps_5_0"}, {"notice", "ps_5_0"}};
  for (int i = 0; i < 4; ++i) { ID3DBlob *code = nullptr, *errors = nullptr;
    if (FAILED(D3DCompile(kShader, sizeof(kShader) - 1, nullptr, nullptr, nullptr, parts[i].entry, parts[i].model, 0, 0, &code, &errors))) { fprintf(stderr, "%s\n", errors ? (char*)errors->GetBufferPointer() : "shader"); return false; }
    HRESULT hr = i ? g_dev->CreatePixelShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr, i == 1 ? &g_ps : (i == 2 ? &g_dark : &g_notice)) : g_dev->CreateVertexShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr, &g_vs);
    code->Release(); if (FAILED(hr)) return false; }
  D3D11_BUFFER_DESC bd{sizeof(LayerConstants), D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0}; D3D11_SAMPLER_DESC sd{}; sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR; sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP; sd.MaxLOD = D3D11_FLOAT32_MAX;
  return SUCCEEDED(g_dev->CreateBuffer(&bd, nullptr, &g_constants)) && SUCCEEDED(g_dev->CreateSamplerState(&sd, &g_smooth));
}

// ---- Pimax's own interface, as far as the probe uses it ----
struct PvrTable { void* slot[80]; };
static int EndFrame(void*, long long, const void* const* layers, unsigned count) {
  if ((g_mirrorOn[0] || g_mirrorOn[1]) && g_frame % 2 == 0) Compose(reinterpret_cast<const XrCompositionLayerProjection* const*>(layers), count);
  ++g_frame; return 0;
}
static int GetInt(void*, const char* key, int def) { return !strcmp(key, "enable_screen_mirror") ? g_mirrorOn[1] : (!strcmp(key, "enable_undistorted_mirror") ? g_mirrorOn[0] : def); }
static int SetInt(void*, const char* key, int v) { (strcmp(key, "enable_screen_mirror") ? g_mirrorOn[0] : g_mirrorOn[1]) = v; return 0; }
static long long GetInt64(void*, const char*, long long def) { return Wrong("nomirror") ? def : (long long)g_shared; } // both mirrors: the panel's
extern "C" __declspec(dllexport) PvrTable* getPvrInterface(uint32_t major, uint32_t minor) {
  static PvrTable t; if (major != 1 || minor != 32) return nullptr;
  if (!t.slot[31]) { t.slot[18] = (void*)GetInt; t.slot[19] = (void*)SetInt; t.slot[31] = (void*)EndFrame; t.slot[34] = (void*)EndFrame; t.slot[60] = (void*)GetInt64; }
  return &t;
}

// ---- OpenXR ----
static IDXGIAdapter1* Adapter() { IDXGIFactory4* f = nullptr; IDXGIAdapter1* a = nullptr; CreateDXGIFactory1(IID_PPV_ARGS(&f)); if (Wrong("hardware")) f->EnumAdapters1(0, &a); else f->EnumWarpAdapter(IID_PPV_ARGS(&a)); f->Release(); return a; }
static XrResult XRAPI_CALL Extensions(const char*, uint32_t capacity, uint32_t* count, XrExtensionProperties* p) {
  const char* names[] = {"XR_KHR_D3D11_enable", "XR_KHR_visibility_mask"}; *count = 2; if (capacity >= 2) for (int i = 0; i < 2; ++i) strcpy(p[i].extensionName, names[i]); return XR_SUCCESS;
}
static XrResult XRAPI_CALL CreateInstance(const XrInstanceCreateInfo*, XrInstance* i) { *i = reinterpret_cast<XrInstance>(uintptr_t(1)); return XR_SUCCESS; }
static XrResult XRAPI_CALL DestroyInstance(XrInstance) { return XR_SUCCESS; }
static XrResult XRAPI_CALL GetSystem(XrInstance, const XrSystemGetInfo*, XrSystemId* s) { *s = 1; return XR_SUCCESS; }
static XrResult XRAPI_CALL SystemProperties(XrInstance, XrSystemId, XrSystemProperties* p) { p->graphicsProperties = {16384, 16384, 16}; return XR_SUCCESS; }
static XrResult XRAPI_CALL ConfigProperties(XrInstance, XrSystemId, XrViewConfigurationType t, XrViewConfigurationProperties* p) { p->viewConfigurationType = t; p->fovMutable = XR_TRUE; return XR_SUCCESS; }
static XrResult XRAPI_CALL ConfigViews(XrInstance, XrSystemId, XrViewConfigurationType, uint32_t capacity, uint32_t* count, XrViewConfigurationView* v) {
  const char* w = getenv("EDGE_FAKE_WIDTH"); uint32_t width = w ? uint32_t(atoi(w)) : 1356; *count = 2;
  for (uint32_t i = 0; i < 2 && i < capacity; ++i) { v[i].recommendedImageRectWidth = width; v[i].recommendedImageRectHeight = width * 5356 / 5424; v[i].maxImageRectWidth = v[i].maxImageRectHeight = 16384; v[i].recommendedSwapchainSampleCount = v[i].maxSwapchainSampleCount = 1; }
  return XR_SUCCESS;
}
static XrResult XRAPI_CALL Requirements(XrInstance, XrSystemId, XrGraphicsRequirementsD3D11KHR* r) { IDXGIAdapter1* a = Adapter(); DXGI_ADAPTER_DESC1 d; a->GetDesc1(&d); r->adapterLuid = d.AdapterLuid; r->minFeatureLevel = D3D_FEATURE_LEVEL_11_0; a->Release(); return XR_SUCCESS; }
static XrResult XRAPI_CALL CreateSession(XrInstance, const XrSessionCreateInfo* i, XrSession* s) {
  if (Wrong("refuse")) return XR_ERROR_FORM_FACTOR_UNAVAILABLE;
  if (!StartCompositor(static_cast<const XrGraphicsBindingD3D11KHR*>(i->next)->device)) return XR_ERROR_RUNTIME_FAILURE;
  *s = reinterpret_cast<XrSession>(uintptr_t(2)); g_events = {XR_SESSION_STATE_IDLE, XR_SESSION_STATE_READY}; return XR_SUCCESS;
}
static XrResult XRAPI_CALL DestroySession(XrSession) { return XR_SUCCESS; }
static XrResult XRAPI_CALL CreateSpace(XrSession, const XrReferenceSpaceCreateInfo*, XrSpace* s) { *s = reinterpret_cast<XrSpace>(uintptr_t(3)); return XR_SUCCESS; }
static XrResult XRAPI_CALL Mask(XrSession, XrViewConfigurationType, uint32_t, XrVisibilityMaskTypeKHR, XrVisibilityMaskKHR*) { return XR_ERROR_RUNTIME_FAILURE; } // as the Pimax answers
static XrResult XRAPI_CALL PollEvent(XrInstance, XrEventDataBuffer* b) {
  if (g_events.empty()) return XR_EVENT_UNAVAILABLE;
  auto* e = reinterpret_cast<XrEventDataSessionStateChanged*>(b); e->type = XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED; e->next = nullptr; e->state = g_events.front(); g_events.pop_front(); return XR_SUCCESS;
}
static XrResult XRAPI_CALL BeginSession(XrSession, const XrSessionBeginInfo*) { g_events.push_back(XR_SESSION_STATE_SYNCHRONIZED); g_events.push_back(XR_SESSION_STATE_VISIBLE); if (!Wrong("asleep")) g_events.push_back(XR_SESSION_STATE_FOCUSED); return XR_SUCCESS; }
static XrResult XRAPI_CALL RequestExit(XrSession) { g_events.push_back(XR_SESSION_STATE_STOPPING); return XR_SUCCESS; }
static XrResult XRAPI_CALL EndSession(XrSession) { g_events.push_back(XR_SESSION_STATE_EXITING); return XR_SUCCESS; }
static XrResult XRAPI_CALL WaitFrame(XrSession, const XrFrameWaitInfo*, XrFrameState* s) {
  static LARGE_INTEGER hz, next; LARGE_INTEGER now; if (!hz.QuadPart) QueryPerformanceFrequency(&hz);
  if (Wrong("paced")) { next.QuadPart += hz.QuadPart / 90; QueryPerformanceCounter(&now); if (next.QuadPart < now.QuadPart) next = now; while (now.QuadPart < next.QuadPart) { Sleep(next.QuadPart - now.QuadPart > hz.QuadPart / 400 ? 1 : 0); QueryPerformanceCounter(&now); } }
  else Sleep(2);
  g_time += 11111111; s->predictedDisplayTime = g_time; s->predictedDisplayPeriod = 11111111; s->shouldRender = XR_TRUE; return XR_SUCCESS; }
static XrResult XRAPI_CALL BeginFrame(XrSession, const XrFrameBeginInfo*) { return XR_SUCCESS; }
static XrResult XRAPI_CALL EndFrameXr(XrSession, const XrFrameEndInfo* i) {
  for (uint32_t k = 0; k < i->layerCount; ++k) if (i->layers[k]->type != XR_TYPE_COMPOSITION_LAYER_PROJECTION) return XR_ERROR_LAYER_INVALID;
  auto end = reinterpret_cast<decltype(&EndFrame)>(getPvrInterface(1, 32)->slot[31]); // through the table, where the probe listens
  end(&g_frame, g_frame, reinterpret_cast<const void* const*>(i->layers), i->layerCount); return XR_SUCCESS;
}
static XrResult XRAPI_CALL LocateViews(XrSession, const XrViewLocateInfo*, XrViewState* s, uint32_t, uint32_t* count, XrView* v) {
  s->viewStateFlags = Wrong("untracked") ? 3 : 15; *count = 2;
  for (int e = 0; e < 2; ++e) { v[e].pose = {kHead, {e ? 0.032f : -0.032f, 1.2f, 0}}; v[e].fov = {atanf(kFov[e][0]), atanf(kFov[e][1]), atanf(kFov[e][2]), atanf(kFov[e][3])}; }
  return XR_SUCCESS;
}
static XrResult XRAPI_CALL CreateSwapchain(XrSession, const XrSwapchainCreateInfo* i, XrSwapchain* out) {
  auto* c = new FakeChain; D3D11_TEXTURE2D_DESC td{i->width, i->height, 1, 1, DXGI_FORMAT_R8G8B8A8_TYPELESS, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE, 0, 0};
  D3D11_SHADER_RESOURCE_VIEW_DESC vd{DXGI_FORMAT_R8G8B8A8_UNORM, D3D11_SRV_DIMENSION_TEXTURE2D}; vd.Texture2D.MipLevels = 1;
  for (int k = 0; k < 3; ++k) { ID3D11Texture2D* t = nullptr; ID3D11ShaderResourceView* v = nullptr; if (FAILED(g_dev->CreateTexture2D(&td, nullptr, &t)) || FAILED(g_dev->CreateShaderResourceView(t, &vd, &v))) return XR_ERROR_RUNTIME_FAILURE; c->images.push_back(t); c->views.push_back(v); }
  *out = reinterpret_cast<XrSwapchain>(c); return XR_SUCCESS;
}
static XrResult XRAPI_CALL DestroySwapchain(XrSwapchain s) { auto* c = reinterpret_cast<FakeChain*>(s); for (auto* v : c->views) v->Release(); for (auto* t : c->images) t->Release(); delete c; return XR_SUCCESS; }
static XrResult XRAPI_CALL Images(XrSwapchain s, uint32_t capacity, uint32_t* count, XrSwapchainImageBaseHeader* p) { auto* c = reinterpret_cast<FakeChain*>(s); *count = 3; if (capacity >= 3) for (int i = 0; i < 3; ++i) reinterpret_cast<XrSwapchainImageD3D11KHR*>(p)[i].texture = c->images[size_t(i)]; return XR_SUCCESS; }
static XrResult XRAPI_CALL Acquire(XrSwapchain s, const XrSwapchainImageAcquireInfo*, uint32_t* i) { *i = reinterpret_cast<FakeChain*>(s)->next; return XR_SUCCESS; }
static XrResult XRAPI_CALL WaitImage(XrSwapchain, const XrSwapchainImageWaitInfo*) { return XR_SUCCESS; }
static XrResult XRAPI_CALL Release(XrSwapchain s, const XrSwapchainImageReleaseInfo*) { auto* c = reinterpret_cast<FakeChain*>(s); c->last = c->next; c->next = (c->next + 1) % 3; return XR_SUCCESS; }
static XrResult XRAPI_CALL GetProc(XrInstance, const char* name, PFN_xrVoidFunction* f) {
  static const struct { const char* name; void* f; } table[] = {{"xrEnumerateInstanceExtensionProperties", (void*)Extensions}, {"xrCreateInstance", (void*)CreateInstance}, {"xrDestroyInstance", (void*)DestroyInstance}, {"xrGetSystem", (void*)GetSystem},
    {"xrGetSystemProperties", (void*)SystemProperties}, {"xrGetViewConfigurationProperties", (void*)ConfigProperties}, {"xrEnumerateViewConfigurationViews", (void*)ConfigViews}, {"xrGetD3D11GraphicsRequirementsKHR", (void*)Requirements},
    {"xrCreateSession", (void*)CreateSession}, {"xrDestroySession", (void*)DestroySession}, {"xrCreateReferenceSpace", (void*)CreateSpace}, {"xrGetVisibilityMaskKHR", (void*)Mask}, {"xrPollEvent", (void*)PollEvent}, {"xrBeginSession", (void*)BeginSession},
    {"xrRequestExitSession", (void*)RequestExit}, {"xrEndSession", (void*)EndSession}, {"xrWaitFrame", (void*)WaitFrame}, {"xrBeginFrame", (void*)BeginFrame}, {"xrEndFrame", (void*)EndFrameXr}, {"xrLocateViews", (void*)LocateViews},
    {"xrCreateSwapchain", (void*)CreateSwapchain}, {"xrDestroySwapchain", (void*)DestroySwapchain}, {"xrEnumerateSwapchainImages", (void*)Images}, {"xrAcquireSwapchainImage", (void*)Acquire}, {"xrWaitSwapchainImage", (void*)WaitImage}, {"xrReleaseSwapchainImage", (void*)Release}};
  for (auto& t : table) if (!strcmp(t.name, name)) { *f = reinterpret_cast<PFN_xrVoidFunction>(t.f); return XR_SUCCESS; }
  *f = nullptr; return XR_ERROR_FUNCTION_UNSUPPORTED;
}
extern "C" __declspec(dllexport) XrResult XRAPI_CALL xrNegotiateLoaderRuntimeInterface(const XrNegotiateLoaderInfo*, XrNegotiateRuntimeRequest* r) {
  r->runtimeInterfaceVersion = 1; r->runtimeApiVersion = XR_MAKE_VERSION(1, 0, 0); r->getInstanceProcAddr = GetProc; return XR_SUCCESS;
}
