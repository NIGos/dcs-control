// [OwnCensus] On (terrain_own.h): the census of what our own terrain renderer would need, on hand-built objects, driven through the
// shared hook as DCS's loop drives it. Every planted change must be told apart: explained by its own event, or not explained.
// QV_TOWN_ONLY=1: only these.
#pragma once

namespace towntest {

using namespace town;

template <typename T>
void Wr(void* p, size_t off, T v) {
  memcpy(static_cast<uint8_t*>(p) + off, &v, sizeof(v));
}

const void* g_tex = nullptr;
uint32_t g_texW = 0;
const void* FakeDepth(uint32_t* w) { return *w = g_texW, g_tex; }
int g_drawn = 0, g_passed = 0;
void (*g_drawHook)() = nullptr;
void (*g_during)() = nullptr;

struct Rig {
  std::vector<std::unique_ptr<uint8_t[]>> mem;
  uint8_t* New(size_t n) {
    mem.push_back(std::make_unique<uint8_t[]>(n));
    return mem.back().get();
  }
  // As in DCS: the render call gets one object, its items another, and only the second holds the table of hidden groups. The first has a
  // number in that place: to read it there is a fault, as on 2026-12-15 in flight.
  uint8_t *vt, *self, *ctx, *callCtx;  // vt: addresses that stand for vtables
  struct Shader {
    uint8_t *impl, *values, *types, *geoSub, *table;
  };
  struct Geo {
    uint8_t *obj, *node, *buf, *ib;
  };
  struct It {
    uint8_t *item, *mat, *subs, *vals, *gsub, *tex;
    int cls;
  };
  std::vector<It> list;
  std::vector<uint8_t*> recs, groups, layer;

  Rig() {
    vt = New(0x200), self = New(0x1000), ctx = New(0x600), callCtx = New(0x600);
    Wr(callCtx, tahead::kCtxSkip, uint64_t{0x10}), g_turnStep = 0;
    g_env = Env{};
    void** e[] = {&g_env.item[0], &g_env.item[1], &g_env.mat[0], &g_env.mat[1], &g_env.geo, &g_env.subGeo, &g_env.matBind, &g_env.statBind, &g_env.mpa, &g_env.tex};
    for (size_t i = 0; i < std::size(e); ++i) *e[i] = vt + i * 0x10;
    cur = this;
    ResetAll();
    town::g_log.in.reserve(4096), g_take.reserve(4096);
    g_depthNow = &FakeDepth, g_exit = false, g_on = true;
    ptiming::g_topTid = GetCurrentThreadId(), dpass::g_rt = GetCurrentThreadId(), dpass::g_cur = dpass::kGBuffer;
    tslots::g_want = false, tslots::g_terrOrig = &Loop, tslots::g_matOrig[0] = &Draw, tslots::g_matOrig[1] = &Draw, tslots::g_obs = &kObserver;
    g_dtor[0] = g_dtor[1] = [](void* p, uint32_t) -> void* { return ++g_passed, p; };
    g_load[0] = g_load[1] = g_unload[0] = g_unload[1] = [](void* p) -> uint64_t {
      if (g_during) g_during();
      auto* b = static_cast<uint8_t*>(p);
      return ++g_passed, b[0xc] = !b[0xc], 7;
    };
    g_shLoad = g_shDown = [](void*, void* a, void* b, void* c) -> uint64_t {
      if (g_during) g_during();
      return ++g_passed, reinterpret_cast<uintptr_t>(a) + reinterpret_cast<uintptr_t>(b) + reinterpret_cast<uintptr_t>(c);
    };
    for (int i = 0; i < 2; ++i) Frame(kIdle);  // the view map is learnt from the first
  }
  ~Rig() {
    g_on = false, tslots::g_obs = nullptr, g_depthNow = &DepthNow, dpass::g_cur = 0, g_during = nullptr;
    ResetAll();
    g_env = Env{}, cur = nullptr, g_turnStep = 1;
  }
  static Rig* cur;

  // An MSVC map node; `binder` a class of Env, `ss` its shader sub item.
  uint8_t* Node(uint8_t* head, uint8_t* parent, void* binder, uint8_t* ss) {
    uint8_t *n = New(0x50), *b = New(0x10);
    Wr(n, 0, head), Wr(n, 8, parent), Wr(n, 0x10, head), Wr(b, 0, binder), Wr(n, 0x40, b), Wr(n, 0x48, ss);
    return n;
  }
  // A geometry binder, then a material binder with a value (type 7) and a texture (type 9); `third`: another binder class.
  Shader MakeShader(int type = 7, void* third = nullptr) {
    Shader s;
    s.impl = New(0x400), s.table = New(0x50 * 4);
    uint8_t *sh = New(0x100), *head = New(0x50);
    Wr(s.impl, 0x48, sh), Wr(sh, 0xc8, s.table), Wr(s.impl, 0x3c8, head), head[0x19] = 1;
    s.geoSub = New(0x80);
    uint8_t* r = New(0x98);
    Wr(s.geoSub, 0x50, r), Wr(s.geoSub, 0x58, r + 0x98);
    s.values = New(0x20);
    uint8_t *lh = New(0x110), *p0 = New(0x110), *p1 = New(0x110);
    Wr(s.values, 0x10, lh), Wr(lh, 0, p0), Wr(p0, 0, p1), Wr(p1, 0, lh);
    Wr(p0, 0xc0, type), Wr<int64_t>(p0, 0xb8, 2), Wr(p1, 0xc0, 9), Wr<int64_t>(p1, 0xb8, 1);
    s.types = p0;
    uint8_t* n1 = Node(head, head, g_env.geo, s.geoSub);
    uint8_t* n2 = Node(head, n1, g_env.matBind, s.values);
    Wr(n1, 0x10, n2), Wr(head, 0, n1), Wr(head, 8, n1);
    if (third) Wr(n2, 0x10, Node(head, n2, third, New(0x100)));
    return s;
  }
  Geo MakeGeo() {  // the structured class: a list at +0x90, its node's buffer at +0x18
    Geo g;
    g.obj = New(kGeoLen[1]), g.node = New(0x20), g.buf = New(0x160), g.ib = New(0x40);
    uint8_t* head = New(0x20);
    Wr(g.obj, 0x90, head), Wr(head, 0, g.node), Wr(g.node, 0, head), Wr(g.node, 0x18, g.buf), Wr(g.obj, 0x78, g.ib), Wr(g.obj, 0xd0, g.buf);
    Wr<uint64_t>(g.buf, 0x130, 0xb0f), Wr<uint64_t>(g.ib, 0x28, 0x1b), g.obj[0xc] = 1;
    return g;
  }
  Geo MakePlain() {  // the plain class: its streams in an array of their own, each stream's buffer at +0x20 of its element
    Geo g;
    g.obj = New(kGeoLen[0]), g.node = New(0x80), g.buf = New(0x160), g.ib = New(0x40);
    Wr(g.obj, 0x68, g.node), Wr(g.obj, 0x70, g.node + 0x80), Wr(g.node, 0x60, g.buf), Wr(g.obj, 0xc8, g.ib);
    Wr<uint64_t>(g.buf, 0x130, 0xb0f), Wr<uint64_t>(g.ib, 0x28, 0x1b), g.obj[0xc] = 1;
    return g;
  }
  // The context binder asking for one value: `type` 4 and the getter's code for the matrix.
  uint8_t* Asks(int type, uint8_t code) {
    uint8_t *ss = New(0x20), *head = New(0x70), *n = New(0x70), *fn = New(8);
    const uint8_t get[8] = {0x48, 0x8D, 0x81, code, 0, 0, 0, 0xC3};
    memcpy(fn, get, 8), head[0x19] = 1;
    Wr(ss, 8, head), Wr(head, 0, n), Wr(head, 8, n), Wr(n, 0, head), Wr(n, 8, head), Wr(n, 0x10, head), Wr(n, 0x48, type), Wr(n, 0x50, fn);
    return ss;
  }
  void Also(uint8_t* ss, int type, uint8_t code) {  // asks for one value more
    uint8_t *head = Rd<uint8_t*>(ss, 8), *first = Rd<uint8_t*>(head, 0), *more = Rd<uint8_t*>(Rd<uint8_t*>(Asks(type, code), 8), 0);
    Wr(first, 0x10, more), Wr(more, 0, head), Wr(more, 8, first), Wr(more, 0x10, head);
  }
  void Third(const Shader& s, const char* name, uint8_t* ss) {  // names the shader's third binder and gives it what it asks for
    auto* n = Rd<uint8_t*>(Rd<uint8_t*>(Rd<uint8_t*>(Rd<uint8_t*>(s.impl, 0x3c8), 0), 0x10), 0x10);
    strcpy_s(reinterpret_cast<char*>(n + 0x20), 16, name), Wr(n, 0x30, strlen(name)), Wr<uint64_t>(n, 0x38, 15), Wr(n, 0x48, ss);
  }
  It Add(int cls, const Shader& s, const Geo& g, bool sampled = true) {
    It t;
    t.cls = cls;
    do t.item = New(0x1a0);
    while (Sampled(t.item) != sampled);
    t.mat = New(0x240), t.subs = New(0x30), t.vals = New(0x1a0), t.gsub = New(0x60), t.tex = New(0x700);
    Wr(t.item, 0, g_env.item[cls]), Wr(t.item, 8, t.mat), t.item[0xa0] = 1, Wr(t.item, 0xa8, g.obj + 0x78), Wr(t.item, 0xc0, t.subs);
    Wr(t.mat, 0, g_env.mat[cls]), Wr<int64_t>(t.mat, 0x170, -1), Wr(t.mat, 0x188, s.impl);
    Wr(t.subs, 0, t.gsub), Wr(t.subs, 0x10, t.vals), Wr(t.subs, 0x20, New(0x1a0));
    uint8_t *vb = New(0x10), *arr = New(0x10), *num = New(0x40), *tx = New(0x30);
    Wr(vb, 0, g.node + 0x10), Wr(t.gsub, 8, vb), Wr(t.gsub, 0x10, vb + 0x10), Wr(arr, 0, g.obj + 0xd0), Wr(t.gsub, 0x20, arr);
    Wr(t.vals, 0x98, num), Wr(t.vals, 8, num), Wr(t.vals, 0xc8, tx), Wr(tx, 8, t.tex), Wr(t.tex, 0, g_env.tex);
    values[t.item] = num;
    list.push_back(t);
    return t;
  }
  std::unordered_map<uint8_t*, uint8_t*> values;

  void Seal() {  // DCS's list: one group of records; `layer` items in the other list
    auto recsOf = [&](const std::vector<uint8_t*>& v) {
      uint8_t* r = New(v.size() * tahead::kRecSize + 1);
      for (size_t i = 0; i < v.size(); ++i) Wr(r, i * tahead::kRecSize + tahead::kRecItem, v[i]);
      return r;
    };
    std::vector<uint8_t*> v;
    for (const It& t : list) v.push_back(t.item);
    uint8_t *g = New(tahead::kGroupSize), *r = recsOf(v), *l = recsOf(layer);
    Wr(g, tahead::kGroupItems, r), Wr(g, tahead::kGroupItems + 8, r + v.size() * tahead::kRecSize);
    Wr(self, 0x10, g), Wr(self, 0x18, g + tahead::kGroupSize), Wr(self, 0x48, l), Wr(self, 0x50, l + layer.size() * tahead::kRecSize);
  }
  static void __fastcall Loop(void* self, int, void*, uint32_t) {
    for (const It& t : cur->list)
      if (t.item) (t.cls ? tslots::ItemHook<1> : tslots::ItemHook<0>)(t.mat, t.item, cur->ctx, self);
  }
  static void __fastcall Draw(void*, void*, void*, void*) {
    if (g_drawHook) g_drawHook();
    ++g_drawn;
  }
  void View(int v) {
    g_tex = vt + 0x100 + v, g_texW = v < 2 ? 1000 : 2000;
    tslots::TerrHook(self, 0, callCtx, 0);
  }
  void Frame(int kind, int views = 4) {
    Seal();
    OnFrame(0);
    g_kind = kind;
    for (int v = 0; v < views; ++v) View(v);
  }
  void Cascades(int n) {
    dpass::g_cur = dpass::kCascade;
    for (int i = 0; i < n; ++i) tslots::TerrHook(self, 20, callCtx, 0);
    dpass::g_cur = dpass::kGBuffer;
  }
  void Settle() { Frame(kRead), Frame(kRead), g_win = Window{}; }  // first sight, first look
};
Rig* Rig::cur = nullptr;

uint64_t Sum(const uint64_t* v, int n) {
  uint64_t s = 0;
  for (int i = 0; i < n; ++i) s += v[i];
  return s;
}
// After one more read frame: the only changed part is `part`, with an event (by) or without one.
bool Only(Rig& r, int part, bool known) {
  r.Frame(kRead);
  const uint64_t* yes = known ? g_win.by : g_win.none;
  const uint64_t* no = known ? g_win.none : g_win.by;
  const bool ok = yes[part] == 1 && Sum(yes, kParts + 1) == 1 && !Sum(no, kParts + 1) && g_win.looks == 1 && g_win.same == (part == kBuffers) && g_win.nNotes == (known ? 0 : 1);
  if (!ok)
    printf("    part %d: by %llu none %llu looks %llu same %llu\n", part, (unsigned long long)Sum(g_win.by, kParts), (unsigned long long)Sum(g_win.none, kParts),
           (unsigned long long)g_win.looks, (unsigned long long)g_win.same);
  return ok;
}

void Changes() {
  struct Plant {
    const char* name;
    int part;
    void (*make)(Rig&, Rig::Shader&, Rig::Geo&, Rig::It&);
    int cls = 0;
  };
  using R = Rig;
  static const Plant plants[] = {
      {"index count", kNumbers, [](R&, R::Shader&, R::Geo&, R::It& t) { t.item[0xb0] ^= 1; }},
      {"instance base", kNumbers, [](R&, R::Shader&, R::Geo&, R::It& t) { t.item[0xb8] ^= 1; }},
      {"+0xd8", kNumbers, [](R&, R::Shader&, R::Geo&, R::It& t) { t.item[0xd8] ^= 1; }},
      {"a view switch", kNumbers, [](R&, R::Shader&, R::Geo&, R::It& t) { t.item[0x101] ^= 1; }},
      {"an instancer's slot", kNumbers, [](R&, R::Shader&, R::Geo&, R::It& t) { t.item[0x10c] ^= 1; }, 1},
      {"the values' array", kNumbers, [](R& r, R::Shader&, R::Geo&, R::It& t) { uint8_t* n = r.New(0x30); memcpy(n, t.subs, 0x30), Wr(t.item, 0xc0, n); }},
      {"a technique", kMaterial, [](R&, R::Shader&, R::Geo&, R::It& t) { t.mat[0x10] ^= 1; }},
      {"the fade handle", kMaterial, [](R&, R::Shader&, R::Geo&, R::It& t) { t.mat[0x170] ^= 1; }},
      {"a parameter's index", kShader, [](R&, R::Shader& s, R::Geo&, R::It&) { s.types[0xb8] ^= 1; }},
      {"a variable's texture type", kShader, [](R&, R::Shader& s, R::Geo&, R::It&) { s.table[0x50 + 0xc] ^= 1; }},
      {"the index buffer object", kBuffers, [](R& r, R::Shader&, R::Geo& g, R::It&) { uint8_t* n = r.New(0x40); memcpy(n, g.ib, 0x40), Wr(g.obj, 0x78, n); }},
      {"the index buffer inside its object", kBuffers, [](R&, R::Shader&, R::Geo& g, R::It&) { g.ib[0x28] ^= 1; }},
      {"the vertex buffer inside its object", kBuffers, [](R&, R::Shader&, R::Geo& g, R::It&) { g.buf[0x130] ^= 1; }},
      {"the stride", kBuffers, [](R&, R::Shader&, R::Geo& g, R::It&) { g.buf[0x150] ^= 1; }},
      {"the node's buffer", kBuffers, [](R& r, R::Shader&, R::Geo& g, R::It&) { uint8_t* n = r.New(0x160); memcpy(n, g.buf, 0x160), Wr(g.node, 0x18, n); }},
      {"the structured buffer", kBuffers, [](R& r, R::Shader&, R::Geo& g, R::It&) { Wr(g.obj, 0xd0, r.New(8)); }},
      {"another geometry's place, the same buffer in it", kGeometry, [](R& r, R::Shader&, R::Geo& g, R::It& t) { auto o = r.MakeGeo(); Wr(o.obj, 0x78, g.ib), Wr(t.item, 0xa8, o.obj + 0x78); }},
      {"the stream count", kGeometry, [](R&, R::Shader&, R::Geo&, R::It& t) { t.gsub[0x50] ^= 1; }},
      {"a value", kValues, [](R& r, R::Shader&, R::Geo&, R::It& t) { r.values[t.item][8] ^= 1; }},
      {"a texture", kTextures, [](R& r, R::Shader&, R::Geo&, R::It& t) { uint8_t* n = r.New(0x700); Wr(n, 0, g_env.tex), Wr(Rd<uint8_t*>(t.vals, 0xc8), 8, n); }},
      {"a texture's layer", kTextures, [](R&, R::Shader&, R::Geo&, R::It& t) { Rd<uint8_t*>(t.vals, 0xc8)[0] ^= 1; }},
  };
  for (const Plant& p : plants) {
    Rig r;
    auto s = r.MakeShader();
    auto g = r.MakeGeo();
    auto t = r.Add(p.cls, s, g);
    r.Settle();
    r.Frame(kRead);
    const bool still = g_win.looks == 1 && g_win.same == 1 && !Sum(g_win.none, kParts);
    g_win = Window{};
    g_ms += 60000;  // out of sight for a minute: the copy is not forgotten
    g_recs[t.item].lastMs -= 60000;
    p.make(r, s, g, t);
    const bool caught = Only(r, p.part, false) && g_win.away == 1;
    Check(still && caught, (std::string("own census: changed without an event is caught: ") + p.name).c_str());
  }
  {  // live fields are counted, never a fault
    Rig r;
    auto s = r.MakeShader();
    auto g = r.MakeGeo();
    auto t = r.Add(0, s, g);
    r.Settle();
    uint8_t* set = r.New(0x50);
    t.item[0x24] ^= 1, t.item[0x48] ^= 1, t.item[0x50] = 0, t.item[0x58] ^= 1, t.item[0xa0] ^= 1, r.ctx[0x98] ^= 1, Wr(t.tex, 0x1a0, set);
    Wr(set, 0x40, 5), Wr(set, 0x20, set);
    r.Frame(kRead);
    const bool six = g_win.liveDiff[kFlags] == 1 && g_win.liveDiff[kViewPtr] == 1 && !g_win.liveDiff[kFade] && g_win.liveDiff[kLod] == 1 &&
                     g_win.liveDiff[kLoaded] == 1 && g_win.liveDiff[kPlace] == 1 && g_win.liveDiff[kMips] == 1;
    Check(six && g_win.same == 1 && Sum(g_win.liveN, kLives) == kLives && g_win.due == 1 && g_win.texs == 1 && !Sum(g_win.none, kParts),
          "own census: the fields read live are counted one by one, and a mip swap that is due; none of them is a fault");
  }
}

// What the flight of 2026-12-15 found: the lists hang on the items' context; streams kept in an array of their own; every patch takes its
// matrix from the context binder; copies of one item in 8 only; and frees that come after the mission event.
void Flown() {
  {
    Rig r;
    auto s = r.MakeShader();
    auto g = r.MakeGeo();
    r.Add(0, s, g);
    auto hidden = r.Add(0, s, g);
    r.Settle();
    r.Frame(kRead);
    const bool read = !g_win.badLists && !g_win.lost && !g_win.bare && g_win.r[0][0].listed == 2 && g_win.same == 2;
    g_win = Window{};
    const uint8_t hide[0x32] = {1};
    Wr(r.ctx, tahead::kCtxSkip, hide);
    r.Frame(kRead);
    const bool skipped = !g_win.badLists && !g_win.r[0][0].listed;
    g_win = Window{};
    Wr(r.ctx, tahead::kCtxSkip, uint64_t{0x10});
    r.Frame(kRead), r.Frame(kItem);
    const bool bad = g_win.badLists == 4 && !g_win.lost && g_recs.size() == 2 && g_win.same == 2;  // an item frame reads the first list only
    Wr(r.ctx, tahead::kCtxSkip, uint64_t{0});
    g_win = Window{}, r.list.clear();
    r.Frame(kRead);
    Check(read && skipped && bad && g_win.bare == 4 && !g_win.badLists,
          "own census: DCS's lists are read by the context its items get, not the call's; a list that cannot be read is counted and drops no copy; a call with no item is counted");
  }
  for (const bool event : {true, false}) {
    Rig r;
    auto s = r.MakeShader();
    auto g = r.MakePlain();
    auto t = r.Add(1, s, g);
    Wr(t.item, 0xa8, g.obj + 0xc8), Wr(Rd<uint8_t*>(t.gsub, 8), 0, g.node + 0x58), Wr(Rd<uint8_t*>(t.gsub, 0x20), 0, g.node + 0x60);
    r.Settle();
    if (event) UnloadHook<0>(g.obj), LoadHook<0>(g.obj);
    Wr(g.node, 0x60, r.New(0x160));
    const bool ok = Only(r, kBuffers, event);
    Check(ok && (event || strstr(g_win.note[0], " h1=- h2=-")),
          event ? "own census: streams in an array of their own are covered by their geometry's load" : "own census: without it they are not, and the line says where they hang");
  }
  {
    Rig r;
    auto g = r.MakeGeo();
    struct {
      const char* name;
      int type;
      uint8_t code;
      Left want;
    } const asks[] = {{"context", 4, 0x98, kOurs}, {"context", 4, 0xd8, kContext}, {"context", 6, 0x98, kContext}, {"terrainNoise", 4, 0x98, kContext}};
    for (const auto& a : asks) {
      auto s = r.MakeShader(7, r.vt + 0x1f0);
      r.Third(s, a.name, r.Asks(a.type, a.code)), r.Add(0, s, g);
    }
    auto two = r.MakeShader(7, r.vt + 0x1f0);
    auto* ss = r.Asks(4, 0x98);
    r.Also(ss, 4, 0xd8), r.Third(two, "context", ss), r.Add(0, two, g);
    r.Settle(), r.Frame(kRead);
    const bool one = g_win.r[0][0].c[0].left[kOurs] == 1 && g_win.r[0][0].c[0].left[kContext] == 4 && g_win.same == 1 && !g_win.liveDiff[kPlace];
    r.ctx[0x98] ^= 1;
    g_win = Window{}, r.Frame(kRead);
    Check(one && g_win.liveDiff[kPlace] == 1 && g_win.same == 1 && g_refused.n == 1 && !strcmp(g_refused.name[0], "context"),
          "own census: a patch that takes only its matrix from the context is ours, the matrix read live; another value, alone or beside it, another type or binder is not, and is named");
  }
  {
    Rig r;
    auto s = r.MakeShader();
    auto g = r.MakeGeo();
    for (int i = 0; i < 40; ++i) r.Add(i & 1, s, g, i & 1);
    r.Frame(kRead, 1), r.Frame(kRead, 1);
    g_turnStep = 1;
    g_win = Window{};
    // Every frame is made a read frame, so the turn moves in every one too (OnFrame moves it only in those its random plan drew).
    for (int i = 0; i < 60; ++i) OnFrame(0), g_turn += g_kind != kRead, g_kind = kRead, r.View(0);
    size_t with = 0;
    for (const auto& q : g_recs) with += q.second.looked;
    Check(with == 40 && g_win.looks >= 40 * 5 && g_win.same == g_win.looks, "own census: every item has its turn to be looked at, one read frame in 8");
    // And it is OnFrame that moves the turn, once in each read frame of its plan: the loop above would pass without that.
    const uint64_t turn = g_turn;
    uint64_t reads = 0;
    for (int i = 0; i < 64; ++i) OnFrame(0), reads += g_kind == kRead;
    Check(reads >= 12 && g_turn - turn == reads, "own census: the turn moves in every read frame, and in no other");
  }
  {
    Rig r;
    auto s = r.MakeShader();
    auto g = r.MakeGeo();
    auto a = r.Add(0, s, g), b = r.Add(0, s, g);
    r.Settle();
    NoteMission(), OnFrame(0);
    DtorHook<0>(a.item, 1);
    r.list.erase(r.list.begin());
    r.Frame(kRead, 1);  // b is drawn again: its address has a new life
    DtorHook<0>(b.item, 1), DtorHook<0>(a.item, 1);
    r.list.clear(), r.Frame(kRead);
    DtorHook<0>(b.item, 1), r.Frame(kRead);  // and a third life there that was never drawn
    Check(g_win.frees == 4 && g_win.freesKept == 1 && g_win.late == 1, "own census: an item freed after the mission event counts as one that had a copy, once, and not if it was drawn again before");
  }
}

void Reviewed() {  // the second review of 2026-12-15
  {
    Rig r;
    auto s = r.MakeShader();
    auto g = r.MakeGeo();
    auto a = r.Add(0, s, g), b = r.Add(0, s, g);
    r.Settle();
    Wr(a.tex, 0, r.vt);  // another kind of texture
    Wr(b.mat, 0x188, static_cast<uint8_t*>(nullptr));  // no shader any more
    r.Frame(kRead), r.Frame(kRead);
    Check(g_win.turned[kTexClass] == 1 && g_win.turned[kShape] == 1 && Sum(g_win.turned, kLefts) == 2, "own census: an item that was ours and is refused now is counted once, by its reason");
  }
  {
    Rig r;
    auto s = r.MakeShader();
    auto g = r.MakeGeo();
    r.Add(0, s, g);
    r.Settle();
    static uint8_t* obj;
    obj = g.obj;
    g_during = nullptr;
    UnloadHook<1>(obj), LoadHook<1>(obj);
    const bool calm = !g_unOther.load() && !g_unInLoop.load();
    obj[0xc] = 1;
    g_inLoop = true, UnloadHook<1>(obj), g_inLoop = false;
    obj[0xc] = 1;
    std::thread([] { UnloadHook<1>(obj); }).join();
    obj[0xc] = 1;
    static bool inside;
    inside = false;
    g_drawHook = [] { inside = g_inLoop.load(); };
    r.Frame(kRead, 1);
    g_drawHook = nullptr;
    static int item;
    Drain(g_win);
    g_win = Window{};
    DtorHook<1>(&item, 0), Drain(g_win);
    const bool quiet = g_win.frees == 1 && !g_win.freeOther && !g_win.freeInLoop;
    std::thread([] { DtorHook<1>(&item, 0); }).join();
    g_inLoop = true, DtorHook<1>(&item, 0), g_inLoop = false;
    Drain(g_win);
    Check(quiet && g_win.frees == 3 && g_win.freeOther == 1 && g_win.freeInLoop == 1, "own census: items freed on another thread and those freed inside DCS's loop are counted");
    Check(calm && g_unInLoop.exchange(0) == 1 && g_unOther.exchange(0) == 1 && inside && !g_inLoop.load(), "own census: unloads on another thread and those inside DCS's loop are counted");
  }
}

void SelfChecks() {
  auto good = [](Window& w) {
    w = Window{}, w.kind[kRead] = 40;
    Row& r = w.r[0][1];
    r.calls[kRead] = 40, r.listed = 4000;
    for (Cell& c : r.c) c.n[kRead] = 2000, c.left[kOurs] = 1990, c.left[kContext] = 10;
  };
  Window& w = g_win;
  bool full = false;
  good(w);
  const bool pass = SelfCheck(w, &full).empty() && full;
  auto fails = [&](auto change, const char* word) {
    good(w), change(w);
    return SelfCheck(w, &full).find(word) != std::string::npos;
  };
  const bool lists = fails([](Window& x) { x.badLists = 40, x.r[0][1].listed = 0; }, "40 of 40 calls");
  const bool lost = fails([](Window& x) { x.lost = 3; }, "3 events");
  const bool list0 = fails([](Window& x) { x.r[0][1].listed = 1500; }, "holds 1500");
  const bool patch = fails([](Window& x) { x.r[0][1].c[0].left[kContext] = 2000, x.r[0][1].c[0].left[kOurs] = 0; }, "every patch item is refused, most for reason 4");
  const bool fault = fails([](Window& x) { x.r[0][1].c[1].left[kFault] = 60, x.r[0][1].c[1].left[kOurs] = 1930; }, "60 of 4000");
  good(w), w.kind[kRead] = 2, w.r[0][1].listed = 0;
  bool menu = SelfCheck(w, &full).empty() && !full;
  good(w), w.r[0][1].c[0].n[kRead] = 999;
  menu = menu && SelfCheck(w, &full).empty() && !full;
  good(w), w.r[0][1].c[1].left[kOurs] = 0, w.r[0][1].c[1].left[kLayer] = 1990;
  menu = menu && SelfCheck(w, &full).empty() && !full;
  Check(pass && lists && lost && list0 && patch && fault && menu,
        "own census: the self check says what spoils a window, and waits for one with enough of both kinds of item");
  g_t = TickState{}, g_stopped = false;
  good(g_out), Print();
  const bool once = g_t.good && !g_stopped;
  g_out.badLists = 1, Print();
  g_t.in = false;
  Keys k;
  k.on = true;
  Tick(k, true, 3e9);
  const bool stays = g_stopped && !g_t.in;
  k.on = false;
  Tick(k, true, 3e9);
  Check(once && stays && !g_stopped, "own census: a failed self check stops it until the key has been 0");
  g_t = TickState{}, ResetAll();
}

void Events() {
  auto scene = [](Rig& r, Rig::Shader& s, Rig::Geo& g, Rig::It& t) { s = r.MakeShader(), g = r.MakeGeo(), t = r.Add(0, s, g), r.Settle(); };
  Rig::Shader s;
  Rig::Geo g;
  Rig::It t;
  {  // unload, load: the node and the object get new buffers
    Rig r;
    scene(r, s, g, t);
    g_passed = 0;
    const uint64_t a = UnloadHook<1>(g.obj), b = LoadHook<1>(g.obj);
    Wr(g.node, 0x18, r.New(0x160));
    const bool ok = Only(r, kBuffers, true);
    Check(ok && a == 7 && b == 7 && g_passed == 2 && g_win.unloads == 1 && g_win.loads == 1 && g_win.reloads == 1 && g_win.redrawn == 1,
          "own census: new buffers after an unload and a load are explained, through the node of the list; DCS's results come back");
    r.Frame(kRead);
    Check(g_win.same == 2 && g_win.redrawn == 1 && g_win.by[kBuffers] == 1, "own census: and then the new copy holds");
  }
  {  // a look in the middle of a load: the event after DCS's call covers what the look missed
    Rig r;
    scene(r, s, g, t);
    static Rig* rp;
    static uint8_t* obj;
    rp = &r, obj = g.obj, g.obj[0xc] = 0;
    g_during = [] {
      Wr(obj, 0xd0, rp->New(8));
      rp->Frame(kRead);
      Wr(obj, 0xd0, rp->New(8));
    };
    LoadHook<1>(g.obj);
    g_during = nullptr;
    r.Frame(kRead);
    Check(g_win.by[kBuffers] == 2 && !Sum(g_win.none, kParts + 1), "own census: a copy made in the middle of a load is explained by the event at its end");
  }
  {  // another geometry's event excuses nothing
    Rig r;
    scene(r, s, g, t);
    auto other = r.MakeGeo();
    UnloadHook<1>(other.obj), LoadHook<1>(other.obj);
    Wr(g.node, 0x18, r.New(0x160));
    Check(Only(r, kBuffers, false), "own census: an event on another geometry excuses nothing");
  }
  {  // one of two buffers had no event of its own: the node changed, only another geometry's object had one. And a call that does nothing
    Rig r;
    scene(r, s, g, t);
    auto other = r.MakeGeo();
    Wr(Rd<uint8_t*>(t.gsub, 8), 0, other.node + 0x10);  // its vertices come from another geometry than its indices
    r.Frame(kRead), r.Frame(kRead);
    g_win = Window{};
    UnloadHook<1>(g.obj), LoadHook<1>(g.obj);
    Wr(g.obj, 0xd0, r.New(8)), Wr(other.node, 0x18, r.New(0x160));
    const bool half = Only(r, kBuffers, false);
    g_win = Window{};
    LoadHook<1>(g.obj);  // loaded already
    g.obj[0xc] = 0;
    UnloadHook<1>(g.obj);  // nothing to drop
    g.obj[0xc] = 1;
    Wr(g.obj, 0xd0, r.New(8));
    Check(half && Only(r, kBuffers, false), "own census: each changed buffer needs its own event; a load or unload that does nothing excuses nothing");
  }
  {  // next to a shader reload that changed nothing in its description: not explained, not a kill, said apart
    Rig r;
    scene(r, s, g, t);
    ShLoadHook(s.impl, nullptr, nullptr, nullptr);
    r.values[t.item][0] ^= 1;
    r.Frame(kRead);
    const bool apart = g_win.beside[kValues] == 1 && !Sum(g_win.none, kParts) && !Sum(g_win.by, kParts) && g_win.nNotes == 1;
    g_win = Window{};
    ShLoadHook(s.impl, nullptr, nullptr, nullptr);
    s.types[0xb8] ^= 1, r.values[t.item][0] ^= 1;
    r.Frame(kRead);
    Check(apart && g_win.by[kShader] == 1 && g_win.beside[kValues] == 1 && !Sum(g_win.none, kParts), "own census: a value that changes next to a reload is said apart, also when the description is new: only that is explained");
  }
  {  // a reload that changed another binder's description, and the index or vertex buffer with no event: the reload does not say why
    bool said = true;
    for (const bool index : {true, false}) {
      Rig r;
      scene(r, s, g, t);
      g_win = Window{};
      ShLoadHook(s.impl, nullptr, nullptr, nullptr);
      s.types[0xb8] ^= 1;
      index ? Wr(g.obj, 0x78, r.New(0x40)) : Wr(g.node, 0x18, r.New(0x160));
      r.Frame(kRead);
      said = said && g_win.none[kBuffers] == 1 && !g_win.by[kBuffers] && g_win.by[kShader] == 1 && !Sum(g_win.beside, kParts);
    }
    Rig r;  // the geometry binder itself reads another number of buffers: nothing to compare with, so said apart too
    scene(r, s, g, t);
    g_win = Window{};
    auto more = [&] { Wr(s.geoSub, 0x58, Rd<uint8_t*>(s.geoSub, 0x50)); };
    ShLoadHook(s.impl, nullptr, nullptr, nullptr), more();
    r.Frame(kRead);
    const bool vertices = g_win.beside[kGeometry] == 1 && !g_win.by[kGeometry];
    Rig q;
    scene(q, s, g, t);
    g_win = Window{};
    ShLoadHook(s.impl, nullptr, nullptr, nullptr), more();
    Wr(g.obj, 0x78, q.New(0x40));
    q.Frame(kRead);
    const bool index = g_win.beside[kGeometry] == 1;
    Rig p;  // the item now points at another geometry object, with the same index buffer in it
    scene(p, s, g, t);
    g_win = Window{};
    ShLoadHook(s.impl, nullptr, nullptr, nullptr), more();
    auto other = p.MakeGeo();
    Wr(other.obj, 0x78, g.ib), Wr(t.item, 0xa8, other.obj + 0x78);
    p.Frame(kRead);
    Check(said && vertices && index && g_win.beside[kGeometry] == 1, "own census: a shader reload never explains a changed buffer, nor other places of them, which are said apart");
  }
  {  // an event before the last look excuses nothing
    Rig r;
    scene(r, s, g, t);
    UnloadHook<1>(g.obj), LoadHook<1>(g.obj);
    r.Frame(kRead);
    g_win = Window{};
    Wr(g.node, 0x18, r.New(0x160));
    Check(Only(r, kBuffers, false), "own census: an event older than the last look excuses nothing");
  }
  {  // a geometry event does not excuse a value; a shader event does not excuse the item's numbers
    Rig r;
    scene(r, s, g, t);
    UnloadHook<1>(g.obj), LoadHook<1>(g.obj);
    r.values[t.item][0] ^= 1;
    const bool a = Only(r, kValues, false);
    g_win = Window{};
    ShLoadHook(s.impl, nullptr, nullptr, nullptr);
    t.item[0xb0] ^= 1;
    Check(a && Only(r, kNumbers, false), "own census: an event excuses only what hangs on it");
  }
  {  // shader reload
    Rig r;
    scene(r, s, g, t);
    g_passed = 0;
    const uint64_t x = ShDownHook(s.impl, reinterpret_cast<void*>(1), reinterpret_cast<void*>(2), reinterpret_cast<void*>(4));
    const uint64_t y = ShLoadHook(s.impl, reinterpret_cast<void*>(1), reinterpret_cast<void*>(2), reinterpret_cast<void*>(4));
    s.types[0xb8] ^= 1;
    Check(Only(r, kShader, true) && x == 7 && y == 7 && g_passed == 2 && g_win.shaders == 2 && g_win.shadersSeen == 1,
          "own census: a reloaded shader explains its new description; the reload of a shader in use is counted once");
    static Rig* rp;
    rp = &r;
    g_win = Window{};
    g_during = [] { rp->Frame(kRead, 1); };
    ShLoadHook(s.impl, nullptr, nullptr, nullptr);
    g_during = nullptr;
    const bool shut = g_win.r[0][0].c[0].left[kReload] == 1;
    r.Frame(kRead, 1);
    Check(shut && g_win.r[0][0].c[0].left[kOurs] == 1, "own census: while a shader is being loaded its items stay with DCS, afterwards not");
  }
  {  // freed, and the address used again: seen on any thread, no fault; without the destructor's hook it would be one
    Rig r;
    scene(r, s, g, t);
    std::thread([&] { DtorHook<0>(t.item, 1); }).join();
    t.item[0xb0] ^= 1;
    r.Frame(kRead, 1);
    const bool fresh = g_win.frees == 1 && g_win.freesKept == 1 && !g_win.looks && g_win.r[0][0].c[0].left[kFresh] == 1 && !Sum(g_win.none, kParts);
    Check(fresh, "own census: a freed item's copy goes with it (the free on another thread); the next one at that address is new");
    r.Frame(kRead);
    g_win = Window{};
    g_during = nullptr;
    t.item[0xb0] ^= 1;
    Check(Only(r, kNumbers, false), "own census: the same without the free is caught");
  }
  {  // the free comes after the frame's events were taken in, before the item is seen
    Rig r;
    scene(r, s, g, t);
    r.Seal(), OnFrame(0), g_kind = kRead;
    CallNow c;
    c.kind = kRead, c.self = r.self;
    t_call = &c;
    DtorHook<0>(t.item, 1);
    t.item[0xb0] ^= 1;
    kObserver.item(&Rig::Draw, 0, t.mat, t.item, r.ctx, r.self);
    t_call = nullptr;
    Check(!Sum(g_win.none, kParts) && g_win.frees == 1 && g_recs.empty() && g_win.r[0][0].c[0].left[kFresh] == 1,
          "own census: a free not taken in yet is, before a difference is judged");
  }
  {  // a full log is said, and what was kept before it is not judged; a mission event forgets
    Rig r;
    scene(r, s, g, t);
    const size_t cap = town::g_log.in.capacity();
    for (size_t i = 0; i < cap + 5; ++i) DtorHook<1>(r.vt, 0);
    r.Frame(kIdle);
    const bool lost = g_win.lost == 5 && g_win.frees == cap && g_recs.empty();  // the lost one may have been this item's free
    r.Frame(kRead), r.Frame(kRead);
    g_win = Window{};
    NoteMission();
    t.item[0xb0] ^= 1;
    r.Frame(kRead, 1);
    Check(lost && g_win.missions == 1 && !g_win.looks && g_win.r[0][4].c[0].left[kFresh] == 1, "own census: lost events are counted; they and a mission event forget every copy");
  }
  {  // a list that is not one
    Rig r;
    scene(r, s, g, t);
    Wr(g.node, 0, g.node);
    g.obj[0xc] = 1;
    UnloadHook<1>(g.obj);
    Wr(g.obj, 0x90, reinterpret_cast<uint8_t*>(8)), g.obj[0xc] = 1;
    UnloadHook<1>(g.obj);
    r.Frame(kIdle);
    Check(g_win.lost == 2, "own census: a geometry list that does not end, or cannot be read, counts as a lost event");
  }
}

void Share() {
  Rig r;
  auto s = r.MakeShader();
  auto ctxS = r.MakeShader(7, r.vt + 0x1f0), getS = r.MakeShader(13), unkS = r.MakeShader(99);
  auto mpaS = r.MakeShader(7, g_env.mpa);
  auto g = r.MakeGeo();
  for (int i = 0; i < 5; ++i) r.Add(i & 1, s, g, false);  // 5 ours
  auto pred = r.Add(0, s, g, false);
  Wr(pred.item, 0x78, r.vt);
  r.Add(0, s, g, false), r.Add(0, mpaS, g, false);      // 2 ours
  r.Add(0, ctxS, g, false);
  r.Add(0, s, g, false);                                // 1 ours
  r.Add(0, getS, g, false), r.Add(0, unkS, g, false);
  auto lay = r.Add(0, s, g, false);
  r.layer.push_back(lay.item);
  auto cls = r.Add(0, s, g, false);
  Wr(cls.item, 0, r.vt + 0x1e0);
  auto bad = r.Add(0, s, g, false);
  Wr(bad.mat, 0x188, reinterpret_cast<uint8_t*>(0x10));
  for (bool sampled : {true, false}) {  // seen by the look of a sampled item, and by the one reading of any other
    auto tex = r.Add(0, s, g, sampled);
    Wr(tex.tex, 0, r.vt);
  }
  for (int i = 0; i < 9; ++i) r.Add(0, s, g, false);  // 9 ours
  g_win = Window{};
  r.Frame(kRead);
  const uint64_t first = g_win.r[0][0].c[0].left[kFresh] + g_win.r[0][0].c[1].left[kFresh];
  g_win = Window{}, g_drawn = 0;
  r.Frame(kRead);
  const Row& a = g_win.r[0][2];
  const uint64_t* w = a.c[0].left;
  Check(first == 19 && a.c[0].left[kOurs] == 15 && a.c[1].left[kOurs] == 2 && w[kPredicate] == 1 && w[kContext] == 1 && w[kGetter] == 1 && w[kParam] == 1 &&
            w[kLayer] == 1 && w[kClass] == 1 && w[kFault] == 1 && w[kTexClass] == 2 && !w[kFresh] && g_drawn == 26 * 4,
        "own census: every reason to leave an item to DCS has its count; an item is new once; DCS draws all of them");
  const Row& v0 = g_win.r[0][0];
  Check(v0.c[0].left[kTexClass] == 2 && v0.runs[2] == 1 && v0.runItems[2] == 5 && v0.runs[1] == 1 && v0.runItems[1] == 2 && v0.runs[0] == 1 && v0.runs[3] == 1 &&
            v0.runItems[3] == 9 && Sum(v0.runs, kRunBins) == 4,
        "own census: a run ends at every refusal and at the end of the call (5, 2, 1, 9)");
  Check(v0.listed == 26 && v0.foreign == 1, "own census: items of another class in DCS's list are counted");

  g_win = Window{};
  r.Frame(kRead, 0);
  r.Cascades(10);
  const Row &c0 = g_win.r[1][0], &c8 = g_win.r[1][8];
  Check(c0.calls[kRead] == 1 && c8.calls[kRead] == 2 && c0.c[0].left[kOurs] + c0.c[1].left[kOurs] == 17 && c0.c[0].known + c0.c[1].known == 17 && c8.c[0].left[kOurs] + c8.c[1].left[kOurs] == 36 &&
            c8.c[0].known + c8.c[1].known == 34 && !c0.c[0].left[kLayer],
        "own census: cascades by their place in the frame; their items are known when the G-buffer has a record (not the layer item)");
  g_win = Window{};
  for (auto& q : g_recs) q.second.gMs -= 2000;
  r.Frame(kRead, 0), r.Cascades(1);
  Check(g_win.r[1][0].c[0].known + g_win.r[1][0].c[1].known == 0, "own census: not when the G-buffer has not drawn them for a second");
}

void Passes() {  // the passes outside the first three, by name, also nested
  Rig r;
  auto s = r.MakeShader();
  auto g = r.MakeGeo();
  r.Add(0, s, g);
  r.Settle();
  uint8_t* vtbl = r.New(0x40);
  auto pass = [&](const char* name) {
    uint8_t* p = r.New(0x60);
    Wr(p, 0, vtbl), Wr<uint64_t>(p, 8, strlen(name)), strcpy_s(reinterpret_cast<char*>(p) + 0x10, 0x30, name);
    return p;
  };
  auto draw = [&] { tslots::TerrHook(r.self, 0, r.callCtx, 0); };
  r.Frame(kRead, 0);
  g_win = Window{};
  dpass::g_cur = dpass::kForward;
  draw();  // in no pass
  const char* const names[] = {"WaterWaveMaskPass", "RiversPass", "TransparentDecalPass", "HeightMapPass", "LightMapPass"};
  for (const char* n : names) {
    uint8_t* p = pass(n);
    OnPass(p, true, 0), draw(), OnPass(p, false, 0);
  }
  uint8_t *out = pass("WaterWaveMaskPass"), *in = pass("RiversPass");
  OnPass(out, true, 0), OnPass(in, true, 1), draw(), OnPass(in, false, 1), draw(), OnPass(out, false, 0);
  dpass::g_cur = dpass::kGBuffer;
  bool ok = g_win.outside == 1;
  const uint64_t want[kGroups] = {0, 0, 0, 2, 2, 1, 1, 1};
  for (int k = 0; k < kGroups; ++k) {
    uint64_t n = 0;
    for (const Row& row : g_win.r[k]) n += row.c[0].left[kOurs] * row.calls[kRead];
    ok = ok && n == want[k];
  }
  Check(ok && !Sum(g_win.none, kParts), "own census: water mask, rivers, decals, height map and the rest each under their own name, a nested pass too");
  // an item first met in a pass before the G-buffer is still looked at in the G-buffer
  g_win = Window{};
  r.Seal(), OnFrame(0), g_kind = kRead;
  r.Cascades(1);
  const uint64_t before = g_win.looks;
  r.View(0);
  Check(!before && g_win.looks == 1 && g_win.liveN[kFlags] == 1, "own census: an item the G-buffer draws is looked at there, where its live fields are counted");
}

void Time() {
  Rig r;
  auto s = r.MakeShader();
  auto g = r.MakeGeo();
  r.Add(0, s, g, false), r.Add(1, s, g, false);
  auto p = r.Add(0, s, g, false);
  Wr(p.item, 0x78, r.vt);
  r.Frame(kItem, 1);
  const bool unknown = !g_win.r[0][0].c[0].ourN && g_win.r[0][0].c[0].leftN == 2 && g_recs.empty();  // never read: not priced as ours
  r.Frame(kRead), r.Frame(kRead);
  const size_t recs = g_recs.size();
  g_win = Window{}, g_drawn = 0;
  r.Frame(kIdle);
  const bool idle = unknown && !g_win.r[0][0].c[0].n[kIdle] && g_win.r[0][0].calls[kIdle] == 1;
  r.Frame(kSpan);
  const Row& a = g_win.r[0][3];
  const bool span = a.calls[kSpan] == 1 && a.spanTicks && a.c[0].n[kSpan] == 2 && a.c[1].n[kSpan] == 1 && !a.c[0].ourN;
  r.Frame(kItem);
  const bool item = a.c[0].n[kItem] == 2 && a.c[0].ourN == 1 && a.c[0].leftN == 1 && a.c[1].ourN == 1 && a.c[0].ourTicks && g_recs.size() == recs && !Sum(a.runs, kRunBins);
  Check(idle && span && item && g_drawn == 3 * 4 * 3, "own census: idle frames count calls only, span frames the loop, item frames each item by kind; no frame does two");
  g_spike = 0;
  g_win = Window{};
  r.Frame(kItem, 1);
  Check(g_win.spikes == 3 && !g_win.r[0][0].c[0].ourN, "own census: an interval with an interrupt in it is dropped and counted");
  g_spike = ~0ull;

  int n[kKinds] = {};
  bool mixed = false;
  g_at = 16;
  std::string a1, a2;
  for (int i = 0; i < 160; ++i) {
    const int k = NextKind();
    ++n[k], (i < 16 ? a1 : i < 32 ? a2 : a1) += i < 32 ? std::string(1, static_cast<char>('0' + k)) : "";
  }
  mixed = a1 != a2;
  Check(n[kIdle] == 80 && n[kSpan] == 20 && n[kItem] == 20 && n[kRead] == 40 && mixed, "own census: each block of 16 frames holds its quota, in a new order");

  double it = -1, sp = -1;
  OwnTicks(&it, &sp);
  Check(it >= 0 && it < 1000 && sp >= 0 && sp < 1000 && !t_call && !g_win.r[0][0].c[0].n[kSpan], "own census: its own cost is measured and leaves no count");
}

void Quiet() {
  Rig r;
  auto s = r.MakeShader();
  auto g = r.MakeGeo();
  auto t = r.Add(0, s, g);
  r.Settle();
  const uint64_t f = g_frame;
  g_drawn = g_passed = 0;
  std::thread([&] { r.View(0); }).join();  // another thread: passed on
  const bool other = g_drawn == 1 && !g_win.r[0][0].calls[kRead];
  Quiesce();
  r.Frame(kRead);
  DtorHook<0>(t.item, 1), LoadHook<0>(g.obj), UnloadHook<0>(g.obj), ShLoadHook(s.impl, nullptr, nullptr, nullptr), ShDownHook(s.impl, nullptr, nullptr, nullptr);
  Check(other && g_frame == f && g_drawn == 5 && g_passed == 5 && town::g_log.in.empty() && !town::g_log.n.load() && !Sum(g_win.r[0][0].calls, kKinds) && g_recs.size() == 1,
        "own census: at exit, and on another thread, every hook only passes on");
  Keys k;
  k.on = true;
  Tick(k, true, 3e9);
  Check(!g_t.in, "own census: nothing is installed while DCS closes");
  g_exit = false;
  k.on = false;
  Tick(k, true, 3e9);
  Check(!g_t.in && !Config{}.ownCensusOn && !(dpass::g_users.load() & dpass::kUserOwn), "own census: off by default; the tick does nothing");
}

void Lifecycle() {  // off inside a loop; first sight; slots whose module is gone
  Rig r;
  auto s = r.MakeShader();
  auto g = r.MakeGeo();
  auto t = r.Add(0, s, g);
  Wr(t.tex, 0, r.vt);  // a texture of another class: DCS's, but only its reading tells
  r.Frame(kRead, 1);
  const bool first = g_recs.size() == 1;
  g_win = Window{};
  r.Frame(kItem, 1);
  Check(first && !g_win.r[0][0].c[0].ourN && g_win.r[0][0].c[0].leftN == 1, "own census: an item seen once, its inputs not read yet, is not priced as ours");
  r.Frame(kRead);
  g_win = Window{}, g_drawn = 0;
  CallNow c;
  c.kind = kRead, c.self = r.self;
  t_call = &c;
  Quiesce();
  kObserver.item(&Rig::Draw, 0, t.mat, t.item, r.ctx, r.self);
  c.kind = kItem;
  kObserver.item(&Rig::Draw, 0, t.mat, t.item, r.ctx, r.self);
  t_call = nullptr;
  const Cell& cell = g_win.r[0][0].c[0];
  Check(g_drawn == 2 && !Sum(cell.left, kLefts) && !cell.ourN && !cell.leftN, "own census: switched off inside a running loop, the rest of it only passes on");
  {
    Rig q;
    auto two = q.MakeShader(9);  // two texture parameters on one item, both waiting for their swap
    auto a = q.Add(0, two, q.MakeGeo());
    auto none = q.Add(0, q.MakeShader(), q.MakeGeo());
    auto* set = q.New(0x400);
    Wr(set, 0x40, 5), Wr(set, 0x20, set);
    Wr(a.tex, 0x1a0, set);
    Wr(none.mat, 0x188, static_cast<uint8_t*>(nullptr));
    q.Frame(kRead), q.Frame(kRead);
    g_win = Window{};
    q.Frame(kRead, 1);
    Check(g_win.texs == 2 && g_win.due == 1, "own census: an item with two textures due is one item left to DCS");
    const Row& v = g_win.r[0][0];
    Check(v.c[0].left[kShape] == 1 && !v.c[0].left[kClass] && !v.foreign, "own census: an item of ours without a shader is refused, and is not of another class");
  }
  {
    Rig q;
    auto a = q.Add(0, q.MakeShader(), q.MakeGeo());
    g_win = Window{};
    q.Frame(kRead, 1), q.Cascades(1);  // sampled: the cascades leave its reading to the G-buffer
    const bool waits = g_win.r[1][0].c[0].left[kFresh] == 1 && !g_win.r[1][0].c[0].left[kOurs];
    q.Frame(kRead, 1), q.Cascades(1);
    Check(waits && g_win.r[1][0].c[0].left[kOurs] == 1, "own census: an item the G-buffer has not read yet is not ours in a cascade either");
    g_win = Window{};
    CallNow n;
    n.kind = kItem, n.self = q.self;
    t_call = &n;
    kObserver.item([](void*, void*, void*, void*) { Quiesce(); }, 0, a.mat, a.item, q.ctx, q.self);
    t_call = nullptr;
    Check(!n.inItem && !g_win.spikes && !g_win.r[0][0].c[0].ourN && !g_win.r[0][0].c[0].leftN, "own census: DCS closes inside a timed item: the item is not read afterwards");
  }
  auto* page = static_cast<void**>(VirtualAlloc(nullptr, 4096, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
  const auto keep = std::array{tslots::g_slots[0], tslots::g_slots[1], tslots::g_slots[2]};
  for (int i = 0; i < 3; ++i) page[i] = tslots::kHooks[i], tslots::g_slots[i].slot = page + i;
  for (int i = 0; i < kOwnSlots; ++i) page[8 + i] = kOwnHooks[i], g_hooked[i].slot = page + 8 + i;
  g_nHooked = kOwnSlots;
  const bool here = StillOurs();
  page[1] = &g_passed;
  const bool shared = !StillOurs();
  VirtualFree(page, 0, MEM_RELEASE);
  const bool gone = !StillOurs() && Leave(50) && !g_nHooked && !tslots::Installed();
  for (int i = 0; i < 3; ++i) tslots::g_slots[i] = keep[i];
  Check(here && shared && gone, "own census: a shared slot taken by another part is seen too; slots of a module that is gone are dropped, not read");
}

void Rows() {
  Rig r;
  auto s = r.MakeShader();
  auto g = r.MakeGeo();
  auto t = r.Add(0, s, g);
  r.Settle();
  t.item[0xb0] = 0xab;
  r.Frame(kRead);
  g_report = 1;
  OnFrame(0);
  const std::vector<std::string> l = Lines(g_out, 10, 3, false, 3000, 8, 5);
  const size_t want = 1 + 4 * (1 + kCls) + 2 + 1 + 1;  // four views ran
  bool note = false, full = true;
  for (const std::string& q : l) {
    note |= q.find("own census no event: block=3 part=numbers beside=0 cls=patch") == 0 && q.find("at=0xb0 byte=00->ab") != std::string::npos;
    full &= q.size() < 700;
  }
  Check(g_report.load() == 2 && l.size() == want && l.back() == "own census end: block=3 empty=68 lines=" + std::to_string(want) && note && full && !g_win.looks,
        "own census: every pass that ran is printed, with the number of empty rows and lines at the end; a change with no event names the byte");
}

// The installed DCS: every slot found, hooked with the shared one, all back; refused beside another observer and when a slot is taken.
void Installed() {
  HMODULE etg = dcsinstall::LoadBinary(L"edterrainGraphics41.dll"), ms = dcsinstall::LoadBinary(L"metaShader.dll"), dx = dcsinstall::LoadBinary(L"dx11backend.dll");
  if (!etg || !ms || !dx) {
    for (HMODULE m : {etg, ms, dx})
      if (m) FreeLibrary(m);
    dcsinstall::Skip("own census: its slots on the installed edterrainGraphics41 / metaShader / dx11backend");
    return;
  }
  auto base = [](HMODULE m) { return reinterpret_cast<uint8_t*>(m); };
  Slots s;
  Env env;
  std::string why;
  {
    resolve::Engine e(resolve::gen::kManifest);
    why = ResolveIn(e, base(etg), base(ms), base(dx), &s, &env);
  }
  if (!why.empty()) printf("  %s\n", why.c_str());
  bool distinct = why.empty();
  std::set<void**> slots;
  for (const auto& x : s.item) slots.insert(x.slot);
  for (const auto& x : s.own) slots.insert(x.slot);
  distinct = distinct && slots.size() == 11 && !slots.count(nullptr) && env.item[0] && env.tex && env.statBind && env.item[0] != env.item[1];
  Check(distinct, "own census: eleven different slots found by content on the installed build");
  if (!why.empty()) return;
  dpass::g_rt = GetCurrentThreadId();
  auto all = [&](bool in) {
    bool ok = true;
    for (int i = 0; i < kOwnSlots; ++i) ok = ok && *s.own[i].slot == (in ? kOwnHooks[i] : s.own[i].fn);
    for (int i = 0; i < 3; ++i) ok = ok && *s.item[i].slot == (in ? tslots::kHooks[i] : s.item[i].fn);
    return ok;
  };
  Keys k;
  k.on = true;
  Tick(k, false, 3e9);
  const bool waits = !g_t.in && all(false);
  Tick(k, true, 3e9);
  const bool in = g_t.in && g_on.load() && all(true) && (dpass::g_users.load() & dpass::kUserOwn) && g_dtor[0] == s.own[0].fn;
  k.on = false;
  Tick(k, true, 3e9);
  Check(waits && in && !g_t.in && !g_on.load() && all(false) && !(dpass::g_users.load() & dpass::kUserOwn) && !tslots::Installed(),
        "own census: in with the key and the frame boundary, all eleven; out again, each slot DCS's own");
  static const tslots::Observer other = {"another", &town::Render, &town::Item};
  tslots::SetObserver(&other);
  const std::string held = Install(3e9);
  const bool none = *s.own[0].slot == s.own[0].fn && !g_on.load();
  tslots::RemoveObserver(&other);
  tslots::g_want = true;
  const std::string timer = Install(3e9);
  tslots::g_want = false;
  auto put = [](void** p, void* v) {
    DWORD old;
    VirtualProtect(p, 8, PAGE_READWRITE, &old);
    *p = v;
    VirtualProtect(p, 8, old, &old);
  };
  put(s.own[5].slot, &g_passed);
  const std::string taken = Install(3e9);
  const bool clean = *s.own[0].slot == s.own[0].fn && !tslots::Installed();
  put(s.own[5].slot, s.own[5].fn);
  Check(held == "the terrain item slots are watched by another" && none && timer == "the terrain item loops' timer ([D3D] TerrainPrefetchSpanSec) is on" && !taken.empty() && clean,
        "own census: refused whole beside another observer, beside the prefetch, and when one slot is another part's");
  k.on = true;
  g_t = TickState{};
  Tick(k, true, 3e9);
  const bool again = g_t.in;
  put(s.own[7].slot, &g_passed);  // taken while in: out, and the other's value stays
  Tick(k, true, 3e9);
  const bool left = !g_t.in && *s.own[7].slot == &g_passed && *s.own[0].slot == s.own[0].fn && !tslots::Installed();
  put(s.own[7].slot, s.own[7].fn);
  Check(again && left && all(false), "own census: a slot taken by another part while in: everything of ours goes out, the other's stays");
  g_t = TickState{};
  k.on = true;
  tslots::g_inHook = 1;  // DCS is inside the render hook
  // the module's other user lets go of it during the install, and again while the hook waits for the call to leave (then it is really
  // gone and loaded anew: no slot of ours in it, nothing written)
  static HMODULE mod;
  static bool held1, held2;
  mod = etg, held1 = held2 = false;
  static wchar_t path[MAX_PATH];
  GetModuleFileNameW(etg, path, MAX_PATH);
  auto letGo = [](bool* held) {
    FreeLibrary(mod);
    *held = GetModuleHandleW(L"edterrainGraphics41.dll") == mod;
    LoadLibraryExW(path, nullptr, DONT_RESOLVE_DLL_REFERENCES);
  };
  static auto once = letGo;
  g_hookAll = [](const Slots&) { return once(&held1), false; };
  Tick(k, true, 3e9);
  std::thread away([] {
    Sleep(60);
    once(&held2);
  });
  Tick(k, true, 3e9);  // waits 200 ms for the call
  away.join();
  Check(held1 && !held2, "own census: the modules stay loaded while an install writes their slots; while it waits for a call nothing of ours keeps them");
  const bool known = g_t.in && g_t.leaving && tslots::Installed() && !g_on.load();
  if (GetModuleHandleW(L"edterrainGraphics41.dll") != etg) {  // Windows put it elsewhere this time: nothing here is at its old address
    tslots::g_inHook = 0, g_hookAll = &HookAll, Tick(k, true, 3e9);
    Check(!g_t.in && !tslots::Installed(), "own census: an install that failed is given up when its module came back at another address");
    g_t = TickState{}, ResetAll();
    for (HMODULE m : {GetModuleHandleW(L"edterrainGraphics41.dll"), ms, dx}) if (m) FreeLibrary(m);
    return;
  }
  tslots::g_inHook = 0, g_hookAll = &HookAll;
  Tick(k, true, 3e9);
  Check(known && !g_t.in && g_t.retry && all(false) && !tslots::Installed(), "own census: an install that failed while a call was inside is taken out by the next tick");
  g_t = TickState{};
  ResetAll();
  namespace rg = resolve::gen;
  const uint32_t bad[][2] = {{0x6e050, 0x72f80}, {0x61050, 0x613a3}, {0x61d50, 0x620e6}, {0x62586, 0x626a2}, {0x5f475, 0x5f4cd}};
  int hits = 0;
  for (uint16_t d : {rg::ETG_matItemDtor, rg::ETG_instItemDtor, rg::ETG_geoAsynchLoad, rg::ETG_geoAsynchUnload, rg::ETG_geoStructAsynchLoad, rg::ETG_geoStructAsynchUnload})
    for (const auto& q : bad) hits += rg::kDeps[d].hint < q[1] && q[0] < rg::kDeps[d].hint + rg::kDeps[d].sig.len;
  Check(!hits, "own census: no function it hooks lies in the terrain zone check or next to the decoder");
  for (HMODULE m : {etg, ms, dx}) FreeLibrary(m);
}

void Run() {
  printf("own terrain census:\n");
  const DWORD top = ptiming::g_topTid.load(), rt = dpass::g_rt.load();
  const auto t0 = tslots::g_terrOrig;
  const tslots::MatFn m0 = tslots::g_matOrig[0], m1 = tslots::g_matOrig[1];
  Changes(), Flown(), Reviewed(), SelfChecks(), Events(), Share(), Passes(), Time(), Quiet(), Lifecycle(), Rows();
  tslots::g_terrOrig = t0, tslots::g_matOrig[0] = m0, tslots::g_matOrig[1] = m1;
  Installed();
  ptiming::g_topTid = top, dpass::g_rt = rt;
}

}  // namespace towntest
