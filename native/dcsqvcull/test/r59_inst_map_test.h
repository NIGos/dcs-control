// R59 inst-map-never-reclaimed: shadow_inst's instancing map (g_map) and
// texture-read map (g_texMap) reuse the slots of destroyed DX11Shaders
// (ForgetShader), so repeated mission loads do not fill them for good.
#pragma once

namespace r59map {
using namespace shadowinst;
const char* const kTechs[2] = {"lockon_shadows", "lockon_shadows_transparent"};

// Review 2026-12-22, engine-recorders-batching #1: a compile worker (the real one, its result from the shader cache)
// creates the VS objects without the lock; DCS destroys the shader right then. Only the three calls the worker makes
// exist on this device.
struct FakeUnknown {
  void** vt;
  static ULONG STDMETHODCALLTYPE Count(void*) { return 1; }
};
void* g_fakeVsVt[8] = {};
FakeUnknown g_fakeVs{g_fakeVsVt};
void* g_destroyed = nullptr;  // the DX11Shader DCS destroys during the call; null: none
HRESULT STDMETHODCALLTYPE FakeCreateVs(void*, const void*, SIZE_T, void*, void** out) {
  if (g_destroyed) ForgetShader(g_destroyed);
  *out = &g_fakeVs;
  return S_OK;
}
// True when the worker ended the key; *published: the shader has entries then. Takes s.
bool WorkerOnce(Snapshot* s, bool destroy, bool* published) {
  void* vt[64] = {};
  vt[1] = vt[2] = g_fakeVsVt[1] = g_fakeVsVt[2] = reinterpret_cast<void*>(&FakeUnknown::Count);
  vt[12] = reinterpret_cast<void*>(&FakeCreateVs);  // ID3D11Device::CreateVertexShader
  FakeUnknown dev{vt};
  uint8_t* const sh = static_cast<uint8_t*>(s->shader);
  const std::string rk = ResultKey(*s);
  const bool prewarm0 = g_prewarmOn.exchange(false), stop0 = shadowinst::g_stop.exchange(false),
             single0 = g_deviceSingleThreaded.exchange(false);
  g_destroyed = destroy ? sh : nullptr;
  g_device = reinterpret_cast<ID3D11Device*>(&dev);
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_queue.push_back(s);
  }
  HANDLE th = CreateThread(nullptr, 0, Worker, nullptr, 0, nullptr);
  KeyResult* r = nullptr;
  for (int i = 0; i < 3000 && !r; ++i) {
    Sleep(5);
    std::lock_guard<std::mutex> lock(g_mutex);
    const auto it = g_results.find(rk);
    if (it != g_results.end() && it->second->done) r = it->second;
  }
  shadowinst::g_stop = true;
  g_cv.notify_all();
  const bool joined = th && WaitForSingleObject(th, 60000) == WAIT_OBJECT_0;
  if (th) CloseHandle(th);
  *published = FindEntry(sh, 1, 0) || FindEntry(sh, 2, 0) || FindTex(sh, 1) || FindTex(sh, 2);
  const bool ok = joined && r && r->ok && r->cached;
  ForgetShader(sh);
  g_results.erase(rk);
  delete r;
  g_device = nullptr;
  g_destroyed = nullptr;
  shadowinst::g_stop = stop0;
  g_prewarmOn = prewarm0;
  g_deviceSingleThreaded = single0;
  return ok;
}

// `proto`: a snapshot with both techniques, `r`: its result.
void DestroyedMeanwhile(const Snapshot& proto, KeyResult r) {
  Compiler cc;
  cc.dll = LoadLibraryW(L"d3dcompiler_47.dll");
  ID3DBlob* code = nullptr;
  const char* src = "float4 main(float4 p : POSITION) : SV_Position { return p; }";
  if (!cc.dll || !chainfast::LoadCompiler() ||
      FAILED(chainfast::g_compile(src, strlen(src), "r59", nullptr, nullptr, "main", "vs_5_0", 0, 0, &code, nullptr))) {
    QvSkip("shadow inst: a shader destroyed during the VS creation: no shader compiler\n");
    return;
  }
  const uint8_t* p = static_cast<const uint8_t*>(code->GetBufferPointer());
  r.vs[0].bytecode.assign(p, p + code->GetBufferSize());
  code->Release();
  wchar_t cwd[MAX_PATH] = {};
  GetCurrentDirectoryW(MAX_PATH, cwd);
  const std::wstring dir = std::wstring(cwd) + L"\\r59_cache\\", root0 = g_root;
  const bool init = !CacheInit(dir, cc);
  g_root = dir;
  FILE* f = nullptr;
  if (!_wfopen_s(&f, (dir + L"a.fx").c_str(), L"wb") && f) fputs(src, f), fclose(f);
  SourceLog log;
  log.AddFile("a.fx", src);
  log.compiles = 1;
  uint8_t shader[0x100] = {};
  *reinterpret_cast<void**>(shader + 0x50) = proto.effect;
  *reinterpret_cast<void**>(shader + 0xb0) = proto.techBegin;
  bool ok[2] = {}, published[2] = {};
  for (int destroy = 0; destroy < 2; ++destroy) {
    auto* s = new Snapshot(proto);
    s->shader = shader;
    s->dead = false;
    strcpy_s(s->path, "a.fx");
    snprintf(s->key, sizeof(s->key), "r59 key %d", destroy);
    r.key = s->key, r.path = s->path;
    CacheSave(*s, r, log);
    ok[destroy] = WorkerOnce(s, destroy != 0, &published[destroy]);
  }
  CacheInit(L"", cc);
  g_root = root0;
  Check(init && ok[0] && published[0], "shadow inst: a compile worker publishes a living shader's entries");
  Check(ok[1] && !published[1], "shadow inst: a shader destroyed while its VS objects are created is not published");
}

void Run() {
  const int savedState = g_state.load();
  MapEntry* const savedMap = g_map;
  TexEntry* const savedTex = g_texMap;
  const uint32_t savedUsed = g_mapUsed.load(), savedOcc = g_mapOccupied.load(), savedTexUsed = g_texMapUsed.load();
  uint32_t savedKind[kKinds];
  for (int k = 0; k < kKinds; ++k) savedKind[k] = g_mapUsedKind[k].load();
  ID3D11Device* const savedDev = g_device;
  g_state = 1;
  g_device = nullptr;  // no VS objects: the entries are what is checked
  g_map = new MapEntry[kMapSize];
  g_texMap = new TexEntry[kTexMapSize];
  g_mapUsed = 0;
  g_mapOccupied = 0;
  g_texMapUsed = 0;
  for (auto& u : g_mapUsedKind) u = 0;

  KeyResult r;
  r.ok = r.done = true;
  r.kind = kKindShadow;
  r.vs.resize(1);
  for (int t = 0; t < 2; ++t) {
    TechVs tv;
    tv.name = kTechs[t];
    tv.passVs = {0};
    r.techs.push_back(tv);
  }
  auto* s = new Snapshot;
  memset(s, 0, sizeof(*s));
  s->kind = kKindShadow;
  for (int t = 0; t < 2; ++t) {
    strcpy_s(s->techName[t], kTechs[t]);
    s->tech[t] = static_cast<uint64_t>(t + 1);
    s->passes[t] = 1;
  }
  // 40 "mission loads" of 200 shaders each, every load at new addresses
  // (16000 map and 16000 texture entries over the session, against caps of
  // 6144 and 3072), plus 300 shaders alive the whole session (their entries
  // sit inside clusters, between forgotten ones): every shader must be
  // published.
  constexpr int kLoads = 40, kPer = 200, kKeep = 300;
  constexpr size_t kStride = 0x100;
  std::vector<uint8_t> mem(static_cast<size_t>(kLoads) * kPer * kStride);
  std::vector<uint8_t> keep(static_cast<size_t>(kKeep) * kStride);
  int effectA = 0, effectB = 0, techArr = 0;
  bool allFound = true;
  int firstMiss = -1;
  auto publish = [&](uint8_t* sh) {
    *reinterpret_cast<void**>(sh + 0x50) = &effectA;
    *reinterpret_cast<void**>(sh + 0xb0) = &techArr;
    s->shader = sh;
    s->effect = &effectA;
    s->techBegin = &techArr;
    std::lock_guard<std::mutex> lock(g_mutex);
    PublishLocked(*s, r);
    PublishTexLocked(*s, r);
  };
  auto found = [](uint8_t* sh) { return FindEntry(sh, 1, 0) && FindEntry(sh, 2, 0) && FindTex(sh, 1) && FindTex(sh, 2); };
  for (int i = 0; i < kKeep; ++i) publish(keep.data() + i * kStride);
  for (int load = 0; load < kLoads; ++load) {
    std::vector<uint8_t*> shaders;
    for (int i = 0; i < kPer; ++i) {
      uint8_t* sh = mem.data() + (static_cast<size_t>(load) * kPer + i) * kStride;
      publish(sh);
      shaders.push_back(sh);
    }
    for (uint8_t* sh : shaders) {
      const bool f = found(sh);
      if (!f && firstMiss < 0) firstMiss = load;
      allFound &= f;
    }
    for (uint8_t* sh : shaders) ForgetShader(sh);  // the mission's shaders destroyed
  }
  for (int i = 0; i < kKeep; ++i) allFound &= found(keep.data() + i * kStride);
  for (int i = 0; i < kKeep; ++i) ForgetShader(keep.data() + i * kStride);
  // Everything forgotten: every slot empty again (no tombstone left).
  const bool counts = g_mapUsedKind[kKindShadow].load() == 0 && g_mapOccupied.load() == 0 && g_texMapUsed.load() == 0;
  if (firstMiss >= 0) printf("     first load with an unpublished shader: %d\n", firstMiss);
  Check(allFound && counts,
        "R59 inst map: shaders of 40 mission loads (32000 entries) and 300 long-lived ones are all published; "
        "destroyed shaders' slots reused or emptied");

  // A new shader at a reused address (new effect) is found after the old one was forgotten;
  // a snapshot of a shader destroyed meanwhile publishes nothing.
  uint8_t* sh = mem.data();
  const uint32_t used0 = g_mapUsed.load();
  *reinterpret_cast<void**>(sh + 0x50) = &effectB;
  s->shader = sh;
  s->effect = &effectB;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    PublishLocked(*s, r);
  }
  const bool reused = FindEntry(sh, 1, 0) && g_mapUsedKind[kKindShadow].load() == 2 && g_mapUsed.load() != used0;
  ForgetShader(sh);
  const uint32_t used1 = g_mapUsed.load();
  s->dead = true;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    PublishLocked(*s, r);
  }
  Check(reused && !FindEntry(sh, 1, 0) && g_mapUsedKind[kKindShadow].load() == 0 && used1 > used0,
        "R59 inst map: a reused address republishes; forgetting bumps the change counter; a dead snapshot publishes "
        "nothing");
  s->techBegin = &techArr;
  DestroyedMeanwhile(*s, r);
  delete s;
  delete[] g_map;
  delete[] g_texMap;
  g_map = savedMap;
  g_texMap = savedTex;
  g_mapUsed = savedUsed;
  g_mapOccupied = savedOcc;
  g_texMapUsed = savedTexUsed;
  for (int k = 0; k < kKinds; ++k) g_mapUsedKind[k] = savedKind[k];
  g_device = savedDev;
  g_state = savedState;
}

}  // namespace r59map
