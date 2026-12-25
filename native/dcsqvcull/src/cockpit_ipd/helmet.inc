// The G-buffer observer's slots; helmet models anchored to one eye
// Part of cockpit_ipd.h, included there in its place (inside its namespace); not a header of its own.

// ---------------------------------------------------------------------------
// gbpass observer: the G-buffer executions (render thread)
// ---------------------------------------------------------------------------

// Trace (CockpitTrueIpdLog): the cockpit G-buffer execution's items (renderable r = vector entry, item [r+0x10],
// material [item+0x10], mesh [item+0xc0], page / element [item+0xd0 / 0xd4], the 4x4 at item+0x60 that 0x15e20
// copies to the material's +0xb0) of the first 8 traced cockpit executions; logged at the execution's end with the
// view's camera (DCS's, from its cPerView), nearest first: which objects sit at the eye (a helmet display unit).
struct ItemRow {
  const void *r, *item, *mat, *mesh;
  uint32_t page, elem;
  uint8_t ck, pass;
  float m[16];
  uint32_t pf[6];  // the page struct's dwords +0x00..+0x14 (+0x14 used bytes)
  float el[32];    // the element's first 32 floats (CPU data [page+0x18] + elem * stride)
  uint32_t stride;
};
constexpr size_t kItemSnapMax = 4096;
ItemRow g_itemRows[kItemSnapMax];
size_t g_itemN = 0;
int g_itemView = -1, g_itemDumps = 0, g_fwdItemDumps = 0;
uint8_t* g_itemBase = nullptr;  // [[ctx]+0x438] of the frame's cockpit G-buffer execution (the collections' vectors)
void* g_itemRg = nullptr;       // its render graph (the collection descriptors: how many vectors there are)
void ItemSnap(void** vec, int view) {
  g_itemN = 0;
  g_itemView = view;
  auto* b = static_cast<uint8_t**>(vec[0]);
  auto* e = static_cast<uint8_t**>(vec[1]);
  for (uint8_t** p = b; p && p < e && g_itemN < kItemSnapMax; ++p) {
    ItemRow& w = g_itemRows[g_itemN];
    w = ItemRow{};
    const uint8_t* r = *p;
    if (!r || *reinterpret_cast<void* const*>(r) == static_cast<void*>(g_helmetVtbl)) continue;  // (a switch entry)
    w.r = r;
    const uint8_t* item = *reinterpret_cast<uint8_t* const*>(r + 0x10);
    w.ck = r[0x64];
    w.pass = static_cast<uint8_t>(*reinterpret_cast<const uint32_t*>(r + 0x60));
    if (item) {
      w.item = item;
      w.mat = *reinterpret_cast<void* const*>(item + 0x10);
      w.mesh = *reinterpret_cast<void* const*>(item + 0xc0);
      w.page = *reinterpret_cast<const uint32_t*>(item + 0xd0);
      w.elem = *reinterpret_cast<const uint32_t*>(item + 0xd4);
      memcpy(w.m, item + 0x60, sizeof(w.m));
      const uint8_t* const* gl = gbrec::g_env.globals;
      const uint8_t* g = gl ? *gl : nullptr;
      const uint8_t* base = g ? *reinterpret_cast<const uint8_t* const*>(g + 0x80) : nullptr;
      if (base) {
        const uint8_t* ps = base + static_cast<size_t>(w.page) * 0x30;
        memcpy(w.pf, ps, sizeof(w.pf));
        const uint8_t* data = *reinterpret_cast<const uint8_t* const*>(ps + 0x18);
        const uint32_t stride = w.pf[1];
        w.stride = stride;
        if (data && stride >= 48 && stride <= 256 && (static_cast<uint64_t>(w.elem) + 1) * stride <= w.pf[5])
          memcpy(w.el, data + static_cast<size_t>(w.elem) * stride, std::min<size_t>(sizeof(w.el), stride));
      }
    }
    ++g_itemN;
  }
}
void ItemLog(const ViewFrame& vf) {
  if (g_itemView < 0) return;
  ++g_itemDumps;
  std::vector<std::pair<double, size_t>> d;
  for (size_t i = 0; i < g_itemN; ++i) {
    const float* m = g_itemRows[i].el + 9;  // the sbPositions element's position
    double s = 0;
    for (int k = 0; k < 3; ++k) s += (m[k] - vf.C[k]) * (m[k] - vf.C[k]);
    d.emplace_back(std::sqrt(s), i);
  }
  std::sort(d.begin(), d.end());
  Log("cockpit ipd item trace: frame %llu view %d: %zu items; camera %.4f %.4f %.4f right %.4f %.4f %.4f fwd %.4f "
      "%.4f %.4f; nearest (by the 4x4's row 3) first:",
      static_cast<unsigned long long>(g_frame), g_itemView, g_itemN, vf.C[0], vf.C[1], vf.C[2], vf.R[0][0], vf.R[0][1],
      vf.R[0][2], vf.R[2][0], vf.R[2][1], vf.R[2][2]);
  for (size_t k = 0; k < d.size() && k < 120; ++k) {
    const ItemRow& w = g_itemRows[d[k].second];
    double rel[3];
    for (int j = 0; j < 3; ++j) rel[j] = w.el[9 + j] - vf.C[j];
    const double x = rel[0] * vf.R[0][0] + rel[1] * vf.R[0][1] + rel[2] * vf.R[0][2];
    const double y = rel[0] * vf.R[1][0] + rel[1] * vf.R[1][1] + rel[2] * vf.R[1][2];
    const double z = rel[0] * vf.R[2][0] + rel[1] * vf.R[2][1] + rel[2] * vf.R[2][2];
    Log("  #%zu dist %.4f m (right %+.4f up %+.4f fwd %+.4f) r %p ck %u pass %u item %p mat %p mesh %p page %u elem %u "
        "pagef %u %u %u %u %u %u stride %u el %.4f %.4f %.4f %.4f | %.4f %.4f %.4f %.4f | %.4f %.4f %.4f %.4f | %.4f "
        "%.4f %.4f %.4f | %.4f %.4f %.4f %.4f | %.4f %.4f %.4f %.4f",
        d[k].second, d[k].first, x, y, z, w.r, w.ck, w.pass, w.item, w.mat, w.mesh, w.page, w.elem, w.pf[0], w.pf[1],
        w.pf[2], w.pf[3], w.pf[4], w.pf[5], w.stride, w.el[0], w.el[1], w.el[2], w.el[3], w.el[4], w.el[5], w.el[6],
        w.el[7], w.el[8], w.el[9], w.el[10], w.el[11], w.el[12], w.el[13], w.el[14], w.el[15], w.el[16], w.el[17],
        w.el[18], w.el[19], w.el[20], w.el[21], w.el[22], w.el[23]);
  }
  g_itemView = -1;
}

// ---------------------------------------------------------------------------
// Helmet models: head-attached geometry that DCS anchors to one eye
// ---------------------------------------------------------------------------
// Live 2026-10-14 (AH-64D): the pilot's helmet model (//models/pilot_ah64_helmet.edm, with the IHADSS monocle in
// front of the right eye) is placed by DCS from its own right eye: with DCS's IPD at 65.5 mm its origin sat 7.8 mm
// right of the eye midpoint, at 90 mm 20.0 mm (+12.2 mm for +12.25 mm of half IPD), 81 mm behind the eyes. DCS's
// eye is the boosted one, so drawn from the true eye (option 3) the monocle sat h beside the IHADSS symbology it
// frames (the symbology is collimated, at DCS's camera): 160 px in the context view at the 13.1 mm test shift.
// Rule (R32's: an object is drawn with the camera of what it is attached to): such a model is attached to DCS's
// eye A. In reality it sits at the true eye A, so it is drawn as if moved by Dw_A = (true eye A - DCS's eye A):
// in a view of eye A that is DCS's own camera; in a view of the other eye V the camera E_V(true) - Dw_A =
// DCS's camera moved by Dw_V - Dw_A = 2 Dw_V (Dw_A = -Dw_V: the same h, opposite sides). Everything else of the
// pass keeps the true eye.
// Which items: a ModelMaterialMT item of the pass whose model path (material +0x20 -> +8, the .edm path) contains
// "helmet" (DCS's pilot helmet models: AH-64D, A-10C II, F-16C, F/A-18C, MiG-29; Bazar helmet_hmcs / helmet_hmd)
// and whose origin (its sbPositions element: 3x3 rows, then the position, floats 9..11, in the page's CPU data
// [page+0x18], stride [page+4]) lies within 0.15 m of DCS's eye midpoint (on the head, not one lying in the
// cockpit). The anchor eye: the side of the eye midpoint the origin lies on, beyond 3 mm (a helmet DCS places
// head-centred has its origin on the midpoint: drawn at the true eye like the cockpit, as before).
// How (both passes read their item vector once before their loop [V GraphicsCore 0x896e1, 0xa961c]): the vector's
// {begin, end} handed to DCS's loop point at a list of ours, the items in DCS's order with a switch entry before
// each run of helmet items and one after (objects whose vt[1] runs our code, as gb_rec.h's exec entries); the
// vector is put back at the pass end. The switch in: VS b7 (and PS b7 when it is the same buffer) bound to a
// private buffer holding DCS's bytes of the pass's struct (patched by 2 Dw / 2 Dp in the other eye's views),
// with DCS's *SetConstantBuffers1 offsets; the switch out binds DCS's buffers back. DCS does not rebind b7 per
// draw (gb_rec.h's lists bind b6-b8 once per list). Lighting stays the true eye's for these pixels (positions
// reconstructed ~h from the helmet's surface: shading only). A switch that cannot be made in a moved view (no
// struct seen, another buffer bound) fails the view: the next frame goes unpatched, never a mixed state.
// [Perception] CockpitTrueIpdHelmet (default 1) = 0: no switch (helmet models at the true eye as before).
std::atomic<bool> g_cfgHelmet{true};
constexpr double kHelmetHeadDist = 0.15;  // m from the eye midpoint
constexpr double kHelmetSide = 0.003;     // m off the midpoint to count as anchored to that side's eye
// DCS's eye cameras (views 0 / 1, the latest frame's), for the head frame at a pass begin.
double g_dcsEye[2][3] = {};
double g_dcsUp[3] = {}, g_dcsFwd[3] = {};  // (trace) view 0's up / forward axes
int g_helmetTraceLines = 0;
uint64_t g_dcsEyeFrame[2] = {~0ull, ~0ull};
// Model-path verdicts per material (render thread): 1 helmet, 0 not, -1 unreadable. Open addressing on the
// material pointer. Each entry keeps the material's name pointer (+0x20), compared at every hit: a material freed
// and another allocated at its address is judged again. The table is cleared when 3/4 full, and at a mission
// event or a gap scene cut (HelmetOnMissionEvent / ocpu::SceneCuts, consumed at the next HelmetSwap), when DCS
// frees and reuses the cockpit's heap objects. Before, a linear 512-entry table, cleared only at Stop, kept stale
// verdicts across missions (a new helmet material on a freed "not helmet" address was drawn from the true eye),
// and once full re-parsed every unlisted material's path at each lookup (linear scan of 512 plus the parse).
enum HelmetMaterial : int8_t { kHelmetUnknown = -1, kNotHelmet, kHelmetGeneric, kHelmetApache };
struct HelmetMatEntry {
  const void* mat = nullptr;
  const void* name = nullptr;  // [mat+0x20] when judged
  HelmetMaterial verdict = kHelmetUnknown;
};
constexpr int kHelmetMats = 2048;  // power of two
HelmetMatEntry g_helmetMats[kHelmetMats];
int g_helmetMatN = 0;
std::atomic<int> g_helmetResetReq{0};  // a mission event (Lua thread)
uint64_t g_helmetCuts = 0;             // ocpu::SceneCuts() at the last reset check (render thread)
std::atomic<uint64_t> g_helmetMatResets{0};
std::atomic<uint64_t> g_helmetItems{0}, g_helmetSwitches{0}, g_helmetRefused{0}, g_helmetLists{0},
    g_helmetHeadCentred{0}, g_helmetFar{0};
std::atomic<int> g_helmetLastAnchor{-1};
struct LoopEntry {  // what DCS's item loop calls: (*p)->vt[1](p, data)
  void** vtbl;
  int anchor;  // 0 left eye, 1 right eye
  int in;      // 1 the switch in, 0 the switch out
  // Zeros where a SceneRenderable holds its item (+0x10), pass (+0x60) and flags (+0x64): a reader of the vector
  // that does not check the vtable first finds no item (every reader of ours checks it: gb_batch, gb_rec, the
  // trace; live 2026-10-14 the trace did not, read a switch entry as a renderable and faulted).
  uint8_t pad[0xf0] = {};
};
uint64_t __fastcall HelmetVt1(void* self, void* data);
uint64_t __fastcall HelmetNop(void*, void*) { return 0; }
LoopEntry g_helmetIn[2], g_helmetOut[2];
constexpr size_t kHelmetListMax = 8192;
void* g_helmetList[kHelmetListMax];
// The swapped vector of the open pass (render thread).
struct HelmetSwapState {
  void** vec = nullptr;
  void* b0 = nullptr;
  void* e0 = nullptr;
};
HelmetSwapState t_helmetSwap;
// The switch state inside the open pass: the pass's buffer holds the helmet's camera.
struct HelmetBind {
  bool active = false;
  ID3D11Resource* res = nullptr;  // identity
};
HelmetBind t_helmetBind;

void ClearHelmetMats() {
  for (HelmetMatEntry& e : g_helmetMats) e = HelmetMatEntry{};
  g_helmetMatN = 0;
}
void ReleaseHelmet() { ClearHelmetMats(); }
void InitHelmetVtbl() {
  for (auto*& p : g_helmetVtbl) p = reinterpret_cast<void*>(&HelmetNop);
  g_helmetVtbl[1] = reinterpret_cast<void*>(&HelmetVt1);
  for (int a = 0; a < 2; ++a) {
    g_helmetIn[a] = LoopEntry{g_helmetVtbl, a, 1};
    g_helmetOut[a] = LoopEntry{g_helmetVtbl, a, 0};
  }
}
// DCS's camera of view 0 / 1 (OnUploadImpl, at the view's first cockpit upload of a frame).
void NoteDcsEye(int t, const double C[3]) {
  if (t < 0 || t > 1) return;
  memcpy(g_dcsEye[t], C, sizeof(g_dcsEye[t]));
  g_dcsEyeFrame[t] = g_frame;
  if (t == 0) {
    const ViewFrame& vf = g_f.v[0];
    for (int k = 0; k < 3; ++k) g_dcsUp[k] = vf.R[1][k], g_dcsFwd[k] = vf.R[2][k];
  }
}
HelmetMaterial HelmetNameRaw(const uint8_t* mat) {
  const uint8_t* np = *reinterpret_cast<const uint8_t* const*>(mat + 0x20);
  if (!np) return kHelmetUnknown;
  char s[128];
  memcpy(s, np + 8, sizeof(s) - 1);
  s[sizeof(s) - 1] = 0;
  size_t n = 0;
  while (n < sizeof(s) - 1 && s[n] >= 0x20 && s[n] < 0x7f) ++n;
  if (n < 5) return kHelmetUnknown;  // not a path
  s[n] = 0;
  for (size_t i = 0; i < n; ++i) s[i] = static_cast<char>(tolower(static_cast<unsigned char>(s[i])));
  const char* file = s;
  for (const char* p = s; *p; ++p)
    if (*p == '/' || *p == '\\') file = p + 1;
  if (strcmp(file, "pilot_ah64_helmet.edm") == 0) return kHelmetApache;
  return strstr(s, "helmet") ? kHelmetGeneric : kNotHelmet;
}
inline size_t HelmetMatHash(const void* mat) {
  return static_cast<size_t>((reinterpret_cast<uintptr_t>(mat) >> 4) * 0x9E3779B97F4A7C15ull >> 40) &
         (kHelmetMats - 1);
}
HelmetMatEntry* HelmetEntry(const uint8_t* mat) {
  const void* name = nullptr;
  __try {
    name = *reinterpret_cast<const void* const*>(mat + 0x20);
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    name = nullptr;
  }
  if (g_helmetMatN >= kHelmetMats * 3 / 4) {
    ClearHelmetMats();
    g_helmetMatResets.fetch_add(1, std::memory_order_relaxed);
  }
  size_t i = HelmetMatHash(mat);
  while (g_helmetMats[i].mat && g_helmetMats[i].mat != mat) i = (i + 1) & (kHelmetMats - 1);
  HelmetMatEntry* e = &g_helmetMats[i];
  if (e->mat == mat && e->name == name) return e;
  HelmetMaterial v = kHelmetUnknown;
  __try {
    v = HelmetNameRaw(mat);
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    v = kHelmetUnknown;
  }
  if (!e->mat) ++g_helmetMatN;
  *e = HelmetMatEntry{mat, name, v};
  return e;
}
// The world origin of an item (its sbPositions element in the page's CPU data), false when not readable.
// The page table of NGModel's StructBufferManager ([globals]+0x80: 0x30-byte page records; as a std::vector its end is
// at +0x88): the number of pages, or 0 when that end does not look like one (then kPageCap bounds the index). Review
// M4: an item's page index was used unchecked. Logged once at the first lock (live check of the layout).
constexpr uint32_t kPageCap = 1u << 16;
inline uint32_t PageCountRaw(const uint8_t* g) {
  const uint8_t* first = *reinterpret_cast<const uint8_t* const*>(g + 0x80);
  const uint8_t* last = *reinterpret_cast<const uint8_t* const*>(g + 0x88);
  if (!first || last <= first || (last - first) % 0x30 != 0 || (last - first) / 0x30 > kPageCap) return 0;
  return static_cast<uint32_t>((last - first) / 0x30);
}
// The page count read once per frame (render thread; review 2026-11-29 nit: it was read again for every item). Keyed by
// the globals, the table's start (a reallocated table is read again at once) and g_frame.
struct PageCountCache {
  const uint8_t* g = nullptr;
  const uint8_t* first = nullptr;
  uint64_t frame = ~0ull;
  uint32_t n = 0;
};
PageCountCache g_pageCount;
uint64_t g_pageCountReads = 0;  // (tests)
inline uint32_t PageCountFrame(const uint8_t* g) {
  const uint8_t* first = *reinterpret_cast<const uint8_t* const*>(g + 0x80);
  PageCountCache& c = g_pageCount;
  if (c.g != g || c.first != first || c.frame != g_frame) {
    c.g = g;
    c.first = first;
    c.frame = g_frame;
    c.n = PageCountRaw(g);
    ++g_pageCountReads;
  }
  return c.n;
}
inline bool PageIndexOk(const uint8_t* g, uint32_t page) {
  const uint32_t n = PageCountFrame(g);
  return n ? page < n : page < kPageCap;
}
// An item's origin from its sbPositions element's 3x3 rows and position (the values as doubles): false unless each row
// is a rotation axis (any scale between 0.5 and 2: the layout the trace showed) and the position is finite. One
// function for both readers below, so ItemOriginRaw and the ownship scan's one-read path test the same arithmetic.
inline bool OriginFromRows(const double r9[9], const double p3[3], double o[3]) {
  for (int r = 0; r < 3; ++r) {
    const double n = std::sqrt(r9[r * 3] * r9[r * 3] + r9[r * 3 + 1] * r9[r * 3 + 1] + r9[r * 3 + 2] * r9[r * 3 + 2]);
    if (!(n > 0.5 && n < 2.0)) return false;
  }
  for (int k = 0; k < 3; ++k) {
    o[k] = p3[k];
    if (!std::isfinite(o[k])) return false;
  }
  return true;
}
bool ItemOriginRaw(const uint8_t* item, double o[3]) {
  const uint8_t* const* gl = gbrec::g_env.globals;
  const uint8_t* g = gl ? *gl : nullptr;
  const uint8_t* base = g ? *reinterpret_cast<const uint8_t* const*>(g + 0x80) : nullptr;
  if (!base) return false;
  const uint32_t page = *reinterpret_cast<const uint32_t*>(item + 0xd0);
  const uint32_t elem = *reinterpret_cast<const uint32_t*>(item + 0xd4);
  if (!PageIndexOk(g, page)) return false;
  const uint8_t* ps = base + static_cast<size_t>(page) * 0x30;
  const uint32_t stride = *reinterpret_cast<const uint32_t*>(ps + 4);
  const uint32_t used = *reinterpret_cast<const uint32_t*>(ps + 0x14);
  const uint8_t* data = *reinterpret_cast<const uint8_t* const*>(ps + 0x18);
  if (!data || stride < 48 || stride > 256 || (static_cast<uint64_t>(elem) + 1) * stride > used) return false;
  float f[12];
  memcpy(f, data + static_cast<size_t>(elem) * stride, sizeof(f));
  double r9[9], p3[3];  // float -> double is exact: the same values the old inline test promoted
  for (int i = 0; i < 9; ++i) r9[i] = f[i];
  for (int k = 0; k < 3; ++k) p3[k] = f[9 + k];
  return OriginFromRows(r9, p3, o);
}
// An item's world transform (its sbPositions element: 3x3 rows, then the position), false when not readable.
bool ItemXfRaw(const uint8_t* item, ownattach::RigidXf* xf) {
  const uint8_t* const* gl = gbrec::g_env.globals;
  const uint8_t* g = gl ? *gl : nullptr;
  const uint8_t* base = g ? *reinterpret_cast<const uint8_t* const*>(g + 0x80) : nullptr;
  if (!base) return false;
  const uint32_t page = *reinterpret_cast<const uint32_t*>(item + 0xd0);
  const uint32_t elem = *reinterpret_cast<const uint32_t*>(item + 0xd4);
  if (!PageIndexOk(g, page)) return false;
  const uint8_t* ps = base + static_cast<size_t>(page) * 0x30;
  const uint32_t stride = *reinterpret_cast<const uint32_t*>(ps + 4);
  const uint32_t used = *reinterpret_cast<const uint32_t*>(ps + 0x14);
  const uint8_t* data = *reinterpret_cast<const uint8_t* const*>(ps + 0x18);
  if (!data || stride < 48 || stride > 256 || (static_cast<uint64_t>(elem) + 1) * stride > used) return false;
  float f[12];
  memcpy(f, data + static_cast<size_t>(elem) * stride, sizeof(f));
  for (int i = 0; i < 12; ++i)
    if (!std::isfinite(f[i])) return false;
  for (int r = 0; r < 3; ++r)
    for (int c = 0; c < 3; ++c) xf->r[r][c] = f[r * 3 + c];
  for (int k = 0; k < 3; ++k) xf->p[k] = f[9 + k];
  return true;
}
// A helmet model instance (its items share the texture-entry vector [item+0x18], one per model instance, gb_batch.h):
// the anchor eye is the instance's, decided from its item nearest DCS's eye midpoint (on the head within 0.15 m:
// the AH-64D helmet's root 81 mm behind the eyes; its glass and mount items have their own node origins, up to
// 17 cm away, live 2026-10-14, and must follow the same camera). A pass can contain only a peripheral node.
// Such a pass can use the instance's anchor but cannot decide the anchor for a later pass that sees the root.
// Only a same-frame pair of DCS's eyes measures (FreshEyes): the eyes are noted at each view's first cockpit upload,
// inside the pass, after its begin, so view 0's passes see both eyes of the previous frame and view 1's G-buffer
// pass the previous right eye. The aircraft moves between frames (0.33 m at 30 m/s and 90 fps, 2.8 m at 250 m/s):
// measured from such a pair every helmet item lies beyond 0.15 m in flight, and since view 0's G-buffer pass decided
// for the whole frame, the monocle was drawn at the true eye in every view as soon as the aircraft flew faster than
// about 20 m/s (on the ground it was right). A pass without a same-frame pair uses the anchor the instance got from
// the last same-frame measurement (views 2 / 3, view 1's forward pass); an instance never measured on the head that
// way keeps the true eye. The anchor is kept until a same-frame measurement finds the instance off the head
// (beyond kHelmetPeripheralDist) or a mission event / gap cut clears the table (HelmetConsumeReset).
constexpr double kHelmetPeripheralDist = 0.20;
inline bool FreshEyes() { return g_dcsEyeFrame[0] == g_frame && g_dcsEyeFrame[1] == g_frame; }
// Fixation depth's cyclopean correction (render thread): DCS's eye pair, noted by the running dual camera in this
// frame or the two before (HelmetSwapRaw's rule). g_dcsEye keeps its last values after a stop: never read then.
inline bool DcsEyePairFresh() {
  if (!g_on.load(std::memory_order_relaxed)) return false;
  for (uint64_t f : g_dcsEyeFrame)
    if (f == ~0ull || f > g_frame || f + 2 < g_frame) return false;
  return true;
}
std::atomic<uint64_t> g_helmetStalePasses{0};  // passes with helmet items and no same-frame eye pair
// No same-frame eye pair for kHelmetPairWait frames (review L4: two views with CockpitTrueIpdForward=0 never have
// one, so no helmet was ever anchored, a regression from 0.7.2): an instance without an anchor is measured on the
// pass's pair as 0.7.2 did (on the head and the pair looking like two eyes). It never drops an anchor.
constexpr uint64_t kHelmetPairWait = 120;
uint64_t g_helmetPairSeen = ~0ull;   // the last frame with a same-frame pair in a helmet pass (first pass: its frame)
std::atomic<uint64_t> g_helmetFallbackAnchors{0};
struct HelmetInst {
  const void* key = nullptr;
  uint64_t anchorFrame = ~0ull;
  uint64_t seenFrame = ~0ull;
  int8_t side = -1;
};
constexpr int kHelmetInsts = 32;
HelmetInst g_helmetInst[kHelmetInsts];
int g_helmetInstNext = 0;
HelmetInst* HelmetInstOf(const void* key) {
  for (HelmetInst& h : g_helmetInst)
    if (h.key == key) return &h;
  HelmetInst& h = g_helmetInst[g_helmetInstNext];
  g_helmetInstNext = (g_helmetInstNext + 1) % kHelmetInsts;
  h = HelmetInst{key};
  return &h;
}
// An entry's helmet item: its instance key and origin; false when it is not a readable helmet-model item.
bool HelmetItemRaw(const uint8_t* r, const void** key, double o[3], bool* apache = nullptr) {
  if (!r || *reinterpret_cast<void* const*>(r) == static_cast<void*>(g_helmetVtbl)) return false;
  const uint8_t* item = *reinterpret_cast<const uint8_t* const*>(r + 0x10);
  if (!item) return false;
  const uint8_t* mat = *reinterpret_cast<const uint8_t* const*>(item + 0x10);
  HelmetMatEntry* me = mat ? HelmetEntry(mat) : nullptr;
  if (!me || me->verdict <= kNotHelmet) return false;
  if (apache) *apache = me->verdict == kHelmetApache;
  *key = *reinterpret_cast<void* const*>(item + 0x18);
  return *key && ItemOriginRaw(item, o);
}
// At a moved cockpit pass's begin: the vector handed to DCS's loop with the switch entries, when it holds helmet
// items. False: left as it is.
bool HelmetSwapRaw(void** vec) {
  auto** b = static_cast<uint8_t**>(vec[0]);
  auto** e = static_cast<uint8_t**>(vec[1]);
  if (!b || e <= b || static_cast<size_t>(e - b) * 3 > kHelmetListMax) return false;
  // DCS's eyes of this frame or the one before (a stale pair, e.g. across a load, is no head frame).
  for (uint64_t f : g_dcsEyeFrame)
    if (f == ~0ull || f + 2 < g_frame) return false;
  double mid[3], ax[3], ipd = 0;
  for (int k = 0; k < 3; ++k) {
    mid[k] = 0.5 * (g_dcsEye[0][k] + g_dcsEye[1][k]);
    ax[k] = g_dcsEye[1][k] - g_dcsEye[0][k];
    ipd += ax[k] * ax[k];
  }
  ipd = std::sqrt(ipd);
  // Only a same-frame pair measures, so only it must look like two eyes. A mixed pair (view 1's G-buffer pass: this
  // frame's left eye, the previous frame's right one) is 1.1 m apart at 50 m/s: refusing it here left the right
  // periphery view's helmet at the true eye (live 2026-11-28: the AH-64D's monocle ring 250 px beside its glass).
  // Such a pass only names the instances and uses their anchors; its distances are not used.
  const bool pairOk = ipd > 0.03 && ipd < 0.2;
  if (FreshEyes() && !pairOk) return false;
  if (FreshEyes() || g_helmetPairSeen == ~0ull) g_helmetPairSeen = g_frame;
  const bool fallback = !FreshEyes() && pairOk && g_frame > g_helmetPairSeen + kHelmetPairWait;
  if (ipd > 1e-6) {
    for (double& a : ax) a /= ipd;
  } else {
    ax[0] = 1, ax[1] = ax[2] = 0;
  }
  // Pass 1: each helmet instance's item nearest the eye midpoint.
  struct Near {
    const void* key;
    double dist, lat;
    bool apache;
  };
  Near nears[kHelmetInsts];
  int nn = 0;
  for (uint8_t** p = b; p < e; ++p) {
    const void* key = nullptr;
    double o[3];
    bool apache = false;
    if (!HelmetItemRaw(*p, &key, o, &apache)) continue;
    double d2 = 0, lat = 0;
    for (int k = 0; k < 3; ++k) {
      d2 += (o[k] - mid[k]) * (o[k] - mid[k]);
      lat += (o[k] - mid[k]) * ax[k];
    }
    const double d = std::sqrt(d2);
    int f = -1;
    for (int k = 0; k < nn; ++k)
      if (nears[k].key == key) f = k;
    if (f < 0 && nn < kHelmetInsts) nears[f = nn++] = Near{key, d, lat, apache};
    if (f >= 0 && d < nears[f].dist) nears[f] = Near{key, d, lat, apache};
    if (g_logLeft.load(std::memory_order_relaxed) > 0 && g_helmetTraceLines < 400) {
      ++g_helmetTraceLines;
      double up = 0, fwd = 0;
      for (int k = 0; k < 3; ++k) up += (o[k] - mid[k]) * g_dcsUp[k], fwd += (o[k] - mid[k]) * g_dcsFwd[k];
      TraceLine("helmet item: view %d %s, instance %p: origin %.4f m from the eye midpoint (right %+.4f up %+.4f "
                "fwd %+.4f)", g_s.hmdOrd, t_cls == kClsFwd ? "forward" : "G-buffer", key, d, lat, up, fwd);
    }
  }
  if (!nn) return false;
  // The first same-frame on-head sample of a frame decides the side (hysteresis against the instance's anchor). A
  // peripheral-only pass can precede it; a pass without a same-frame pair measures nothing.
  const bool fresh = FreshEyes();
  if (!fresh) g_helmetStalePasses++;
  int8_t sides[kHelmetInsts];
  for (int k = 0; k < nn; ++k) {
    HelmetInst* h = HelmetInstOf(nears[k].key);
    const bool anchored = h->anchorFrame != ~0ull;
    if ((fresh || (fallback && !anchored)) && h->anchorFrame != g_frame && nears[k].dist <= kHelmetHeadDist) {
      if (!fresh) g_helmetFallbackAnchors++;
      h->anchorFrame = g_frame;
      const double lat = nears[k].lat;
      const double threshold = anchored && h->side >= 0 && (lat > 0) == (h->side == 1)
                                   ? kHelmetSide - 0.001 : kHelmetSide;
      const int side = std::fabs(lat) >= threshold ? (lat > 0 ? 1 : 0) : -1;
      if (side < 0) g_helmetHeadCentred++;
      h->side = static_cast<int8_t>(side);
      if (g_logLeft.load(std::memory_order_relaxed) > 0)
        TraceLine("helmet instance %p: nearest item %.4f m from the eye midpoint, %+.4f m to the right: %s",
                  nears[k].key, nears[k].dist, lat, side == 1 ? "right eye" : side == 0 ? "left eye" :
                  "head-centred");
    } else if (fresh && anchored && h->anchorFrame != g_frame && nears[k].dist > kHelmetPeripheralDist) {
      h->anchorFrame = ~0ull;  // off the head in a same-frame measurement: no anchor any more
      h->side = -1;
    }
    const bool peripheral = nears[k].dist <= kHelmetPeripheralDist;
    const bool usable = h->anchorFrame != ~0ull;
    // The Apache's glass sits at the right eye even when only its peripheral node is in the pass.
    // Use the known model and side for that pass without locking out a later observation of the root.
    const bool apacheGlass = !usable && fresh && peripheral && nears[k].apache && nears[k].lat >= kHelmetSide;
    if (!usable && !apacheGlass && h->seenFrame != g_frame) g_helmetFar++;
    h->seenFrame = g_frame;
    sides[k] = usable ? h->side : apacheGlass ? 1 : -1;
  }
  // Pass 2: the list, a switch entry around each run of one anchor.
  size_t n = 0;
  int open = -1;  // the anchor of the open run
  uint64_t items = 0;
  for (uint8_t** p = b; p < e; ++p) {
    int a = -1;
    const void* key = nullptr;
    double o[3];
    if (HelmetItemRaw(*p, &key, o))
      for (int k = 0; k < nn; ++k)
        if (nears[k].key == key) a = sides[k];
    if (a != open) {
      if (open >= 0) g_helmetList[n++] = &g_helmetOut[open];
      if (a >= 0) g_helmetList[n++] = &g_helmetIn[a];
      open = a;
    }
    if (a >= 0) {
      ++items;
      g_helmetLastAnchor = a;
    }
    g_helmetList[n++] = *p;
  }
  if (open >= 0) g_helmetList[n++] = &g_helmetOut[open];
  if (!items) return false;
  g_helmetItems += items;
  g_helmetLists++;
  t_helmetSwap.vec = vec;
  t_helmetSwap.b0 = vec[0];
  t_helmetSwap.e0 = vec[1];
  vec[0] = g_helmetList;
  vec[1] = g_helmetList + n;
  return true;
}
// main.cpp's OnMissionEvent (Lua thread): the cockpit's materials and model instances are about to be freed.
inline void HelmetOnMissionEvent() { g_helmetResetReq.store(1, std::memory_order_release); }
// At a pass begin (render thread): a mission event or a gap scene cut since the last check clears the material
// verdicts and the instance sides (keyed by heap pointers DCS may now reuse).
void HelmetConsumeReset() {
  const uint64_t cuts = ocpu::SceneCuts();
  if (!g_helmetResetReq.load(std::memory_order_relaxed) && cuts == g_helmetCuts) return;
  g_helmetResetReq.store(0, std::memory_order_relaxed);
  g_helmetCuts = cuts;
  ClearHelmetMats();
  for (HelmetInst& h : g_helmetInst) h = HelmetInst{};
  g_helmetMatResets.fetch_add(1, std::memory_order_relaxed);
}
void HelmetSwap(void** vec) {
  if (!g_cfgHelmet.load(std::memory_order_relaxed) || !vec || t_helmetSwap.vec) return;
  HelmetConsumeReset();
  __try {
    HelmetSwapRaw(vec);
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    if (t_helmetSwap.vec) {  // (a fault after the write cannot happen: the write is the last step)
      t_helmetSwap.vec[0] = t_helmetSwap.b0;
      t_helmetSwap.vec[1] = t_helmetSwap.e0;
    }
    t_helmetSwap = HelmetSwapState{};
  }
}
// The switch out: the pass's buffer back to the bytes we sent (the true eye).
void HelmetUnbind() {
  HelmetBind& hb = t_helmetBind;
  if (!hb.active) return;
  hb.active = false;
  const HelmetSrc& hs = t_helmetSrc;
  if (hs.valid && hs.res == hb.res) RawUpload(hs.res, hs.hasBox ? &hs.box : nullptr, hs.sent, hs.us1);
}
// At the pass end: DCS's vector back, our bytes back (the switch out always runs; a backstop).
void HelmetPassEnd() {
  HelmetUnbind();
  if (t_helmetSwap.vec) {
    __try {
      t_helmetSwap.vec[0] = t_helmetSwap.b0;
      t_helmetSwap.vec[1] = t_helmetSwap.e0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
    t_helmetSwap = HelmetSwapState{};
  }
  t_helmetSrc.valid = false;
}
// The switch in: the pass's own cPerView buffer takes DCS's bytes (the helmet's eye is the view's) or DCS's
// camera moved by 2 Dw (the other eye's), uploaded the way the pass's upload was; DCS's draws read that buffer
// whatever it rebinds (a forward pass rebinds its constant buffers per draw: live 2026-10-14, a private b7 bound
// here was not used by the AH-64D's monocle glass). False when it cannot be made in a moved view.
bool HelmetSwitchIn(int anchor) {
  const int t = t_view;
  if ((t_cls != kClsGb && t_cls != kClsFwd) || t < 0 || t > 3 || t_capOnly) return true;
  Frame& f = g_f;
  ViewFrame& vf = f.v[t];
  if (f.off || f.observe || !vf.patched || vf.failed || !NonZero(vf.dw)) return true;  // the pass is DCS's
  const HelmetSrc& hs = t_helmetSrc;
  if (!hs.valid || hs.frame != g_frame || hs.view != t || hs.at + kCbBytes > hs.len) return false;
  HelmetUnbind();
  memcpy(g_scratch, hs.dcs, hs.len);
  if (anchor != (t & 1)) {  // the other eye's helmet model: DCS's camera moved by 2 Dw (2 Dp for the gPrev fields)
    const double dw2[3] = {2 * vf.dw[0], 2 * vf.dw[1], 2 * vf.dw[2]};
    const double dp2[3] = {2 * vf.dp[0], 2 * vf.dp[1], 2 * vf.dp[2]};
    PatchStruct(g_scratch + hs.at, dw2, dp2);
  }
  RawUpload(hs.res, hs.hasBox ? &hs.box : nullptr, g_scratch, hs.us1);
  t_helmetBind.active = true;
  t_helmetBind.res = hs.res;
  ++vf.helmetN;
  g_helmetSwitches++;
  return true;
}
uint64_t __fastcall HelmetVt1(void* self, void* data) {
  (void)data;
  const LoopEntry* le = static_cast<const LoopEntry*>(self);
  g_busy.fetch_add(1);
  __try {
    if (!le->in) {
      HelmetUnbind();
    } else if (!HelmetSwitchIn(le->anchor)) {
      g_helmetRefused++;
      const int t = t_view;
      if (t >= 0 && t <= 3) {  // the helmet would be drawn at the true eye: the view fails (next frame unpatched)
        ViewFrame& vf = g_f.v[t];
        ++vf.helmetRefused;
        vf.failed = true;
        g_f.anyFailed = true;
        if (g_f.anyPatched) g_offNext = true;
      }
    }
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    g_fault = true;
  }
  g_busy.fetch_sub(1);
  return 0;
}
