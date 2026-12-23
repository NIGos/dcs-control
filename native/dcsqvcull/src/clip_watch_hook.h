// clip_watch.h's two hooks: ID3D11Device::CreateTexture2D (d3d11's shared device table, as vb_pin.h's CreateBuffer) and the write watch
// of the empty skip as its second client. Included once from main/features.inc after vb_pin.h.
#pragma once

namespace clipwatch {

constexpr int kSlotCreateTexture2D = 5;
using CreateTex2Fn = HRESULT(STDMETHODCALLTYPE*)(ID3D11Device*, const D3D11_TEXTURE2D_DESC*, const D3D11_SUBRESOURCE_DATA*, ID3D11Texture2D**);
void* volatile g_orig = nullptr;
void** g_slot = nullptr;  // worker
bool g_everIn = false;    // left under another hook once: not put in again (its original may be ours: a cycle)
std::atomic<bool> g_in{false}, g_on{false};

HRESULT STDMETHODCALLTYPE H_CreateTexture2D(ID3D11Device* d, const D3D11_TEXTURE2D_DESC* desc, const D3D11_SUBRESOURCE_DATA* init, ID3D11Texture2D** out) {
  const HRESULT hr = reinterpret_cast<CreateTex2Fn>(g_orig)(d, desc, init, out);
  if (SUCCEEDED(hr) && desc && out && *out && g_on.load(std::memory_order_relaxed) && Wanted(*desc)) Created(*out, *desc, init != nullptr, eswatch::g_live.load());
  return hr;
}
// The write watch's call: its frame count goes along, so tiles and calls are counted per frame.
inline void FromWatch(const void* res, UINT sub, UINT x, UINT y, UINT w, UINT h, int kind, const void* caller) {
  if (Find(res) < 0) return;
  g_frameNo.store(eswatch::g_frames.load(std::memory_order_relaxed), std::memory_order_relaxed);
  OnWrite(res, sub, x, y, w, h, kind == eswatch::kCopy, caller, kind == eswatch::kDiscard);
}
inline bool InstallOn(ID3D11Device* dev) {
  void** const slot = &(*reinterpret_cast<void***>(dev))[kSlotCreateTexture2D];
  if (*slot == reinterpret_cast<void*>(&H_CreateTexture2D)) return g_slot = slot, g_in = true, true;
  if (g_everIn || d3ds::InPayload(*slot)) return false;
  g_orig = *slot, g_slot = slot, g_everIn = true;
  d3ds::WriteTablePointer(slot, reinterpret_cast<void*>(&H_CreateTexture2D));
  return g_in = true, true;
}
inline void Uninstall() {
  g_on = false;
  // the watch itself goes when the empty skip next takes it out; without that it forwards and calls nobody
  if (eswatch::g_onTexture.exchange(nullptr)) eswatch::g_onGap2 = nullptr, eskiplive::g_v2UninstallReq = true;
  if (!g_in.exchange(false)) return;
  if (*g_slot == reinterpret_cast<void*>(&H_CreateTexture2D)) d3ds::WriteTablePointer(g_slot, g_orig), g_everIn = false;
}
// Worker: at payload start and every second.
inline void Tick(bool on, bool submitThread, bool mayCreate) {
  static bool told = false;
  static ULONGLONG next = 0;
  if (!on) {
    if (g_on.load() || g_in.load()) Uninstall(), Log("terrain tiles watch: out");
    told = false;
    return;
  }
  if (submitThread) {  // another thread replays DCS's calls through a table of its own: the writes are not seen here
    if (!told) told = true, Log("terrain tiles watch: not with [D3D] SubmitThread");
    return;
  }
  if (!g_in.load()) {
    ID3D11Device* dev = vbpin::TableDevice(mayCreate);
    if (!dev) return;
    const bool ok = InstallOn(dev);
    dev->Release();
    if (!ok) {
      if (!told) told = true, Log("terrain tiles watch: CreateTexture2D is held by another hook; tried again every second");
      return;
    }
    eswatch::g_onGap2 = &OnGap, eswatch::g_onTexture = &FromWatch;
    g_on = true, told = true, next = GetTickCount64() + 10000;
    Log("terrain tiles watch: CreateTexture2D hook in; the write watch follows with DCS's next pass (counts only)");
  }
  if (GetTickCount64() < next || !g_n.load()) return;
  next = GetTickCount64() + 30000;
  char w[200];
  snprintf(w, sizeof(w), "write watch %s, %llu gaps in all, the last: %s", eswatch::g_live.load() ? "in" : "NOT in", static_cast<unsigned long long>(eswatch::c_gaps.load()), eswatch::g_lastGap ? eswatch::g_lastGap : "none");
  Report([](const char* s) { Log("%s", s); }, g_in.load(), w);
}

}  // namespace clipwatch
