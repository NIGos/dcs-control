// The offline resolve report, and the tests of the refusal line that names every refusing dependency.
//
// Report (update day, minutes, DCS closed or open: nothing is started, injected or written in the install):
//   set DCS_BIN=<DCS>\bin            (or DCS_ROOT=<DCS>; else the Steam libraries / the registry, dcs_install.h)
//   set QV_RESOLVE_REPORT=1          (or a file path: the report is also written there)
//   DcsQvCullTests_resolve.exe
// Each DCS DLL of the manifest is read from disk into a private buffer (rstest::Image: sections at their RVAs, never
// executed, the file opened for reading only) and resolved with the payload's own resolver and manifest. Per module:
// verified / moved / refused. Per lever: OK, or REFUSED with every refusing dependency, its state and reason (the
// ones that only rest on another refused dependency too), and the exact-byte leaves (resolve::LeavesOk's table).
// Exit code: 0 every lever OK, 1 a lever refused, 2 no DCS install or a DLL not readable.
// Not covered (a lever's own checks at install, and everything outside the manifest): docs/ROBUSTNESS.md.
// Included from part_resolve.cpp after resolve_test.h.
#pragma once

#include <memory>
#include <string>
#include <vector>
#pragma comment(lib, "version.lib")  // GetFileVersionInfoW (DCS.exe's product version in the report's header)

namespace rreport {

namespace rg = resolve::gen;

inline std::string FileVersion(const std::wstring& path) {
  DWORD handle = 0;
  const DWORD n = GetFileVersionInfoSizeW(path.c_str(), &handle);
  if (!n) return "version not read";
  std::vector<uint8_t> buf(n);
  VS_FIXEDFILEINFO* f = nullptr;
  UINT len = 0;
  if (!GetFileVersionInfoW(path.c_str(), 0, n, buf.data()) ||
      !VerQueryValueW(buf.data(), L"\\", reinterpret_cast<void**>(&f), &len) || !f || len < sizeof(*f))
    return "version not read";
  char b[64];
  snprintf(b, sizeof(b), "%u.%u.%u.%u", HIWORD(f->dwFileVersionMS), LOWORD(f->dwFileVersionMS),
           HIWORD(f->dwFileVersionLS), LOWORD(f->dwFileVersionLS));
  return b;
}

struct LeverRow {
  bool ok = true;
  std::vector<std::string> reasons;  // every refusing dependency, then every leaf that differs
};
struct Result {
  std::vector<LeverRow> levers;
  int refused = 0, unreadable = 0;
  std::string text;
};

// The exact-byte leaves of `lever` (gen::kLeaves) in the images the engine resolved: the ones that differ.
inline void Leaves(const resolve::Engine& e, uint16_t lever, std::vector<std::string>* out) {
  const resolve::Lever& l = rg::kLevers[lever];
  for (uint16_t k = 0; k < l.count; ++k) {
    const uint16_t d = l.deps[k];
    for (const resolve::LeafBytes* f = rg::kLeaves; f->dep != resolve::kNoDep; ++f) {
      if (f->dep != static_cast<int16_t>(d)) continue;
      const resolve::Outcome& o = e.Dep(d);
      const uint8_t* base = e.Run(rg::kDeps[d].module).base;
      if (o.state != resolve::State::Verified || !base) continue;  // listed as a refusing dependency already
      if (!resolve::pe::In(base, o.rva, f->len) || memcmp(base + o.rva, f->bytes, f->len) != 0)
        out->push_back(std::string(rg::kDeps[d].id) + " changed: its exact bytes differ (leaf)");
    }
  }
}

// Resolves every module of the manifest in `images` (one per module, null: not readable) and builds the report.
inline Result Build(resolve::Engine& e, const std::vector<const uint8_t*>& images, const std::string& header) {
  Result r;
  char b[512];
  r.text = header;
  r.text += "\nModules\n";
  for (uint8_t m = 0; m < rg::kManifest.moduleCount; ++m) {
    const wchar_t* name = rg::kManifest.modules[m].name;
    if (!images[m]) {
      ++r.unreadable;
      snprintf(b, sizeof(b), "  %-26ls not readable\n", name);
      r.text += b;
      continue;
    }
    const resolve::ModuleRun& run = e.ResolveModule(m, images[m], false);
    snprintf(b, sizeof(b), "  %-26ls 0x%08x  %3d verified (%d moved), %d refused%s%s\n", name, run.key.stamp, run.verified,
             run.moved, run.refused, run.key.stamp == rg::kManifest.modules[m].stamp ? "" : "  [not the manifest's build]",
             run.forbid.all ? "  [forbidden zone not located: every write refused]" : "");
    r.text += b;
  }
  r.text += "\nLevers\n";
  for (uint16_t l = 0; l < rg::kManifest.leverCount; ++l) {
    LeverRow row;
    const resolve::Engine::Decision d = e.Lever(l);
    for (uint16_t id : d.refusing) row.reasons.push_back(e.Describe(id));
    Leaves(e, l, &row.reasons);
    row.ok = row.reasons.empty();
    if (!row.ok) ++r.refused;
    snprintf(b, sizeof(b), "  %-8s %s\n", row.ok ? "OK" : "REFUSED", rg::kLevers[l].name);
    r.text += b;
    for (const std::string& why : row.reasons) r.text += "             " + why + "\n";
    r.levers.push_back(std::move(row));
  }
  snprintf(b, sizeof(b), "\nSummary: %d levers, %d OK, %d refused%s\n", static_cast<int>(rg::kManifest.leverCount),
           static_cast<int>(rg::kManifest.leverCount) - r.refused, r.refused,
           r.unreadable ? "; some DLLs were not readable" : "");
  r.text += b;
  return r;
}

// QV_RESOLVE_REPORT: the report of the installed DCS; the process exit code.
inline int Main(const char* out) {
  if (!dcsinstall::Found()) {
    printf("resolve report: DCS install not found: set DCS_BIN (the bin folder) or DCS_ROOT (the install folder)\n");
    return 2;
  }
  std::vector<std::unique_ptr<rstest::Image>> owned;
  std::vector<const uint8_t*> images;
  for (uint8_t m = 0; m < rg::kManifest.moduleCount; ++m) {
    owned.push_back(std::make_unique<rstest::Image>());
    images.push_back(owned.back()->Load(rg::kManifest.modules[m].name, 0) ? owned.back()->p : nullptr);
  }
  char head[1024];
  snprintf(head, sizeof(head),
           "DCS Control engine module: resolve report (read from disk; DCS not started, nothing written)\n"
           "DCS install: %ls\nDCS.exe: %s\nManifest version: 0x%llx\n",
           dcsinstall::Root().c_str(), FileVersion(dcsinstall::Bin() + L"DCS.exe").c_str(),
           static_cast<unsigned long long>(rg::kManifest.version));
  resolve::Engine e(rg::kManifest);
  const Result r = Build(e, images, head);
  fputs(r.text.c_str(), stdout);
  if (out && *out && strcmp(out, "1") != 0) {
    FILE* f = nullptr;
    if (fopen_s(&f, out, "wb") == 0 && f) {
      fwrite(r.text.data(), 1, r.text.size(), f);
      fclose(f);
      printf("Written to %s\n", out);
    } else {
      printf("resolve report: %s could not be written\n", out);
    }
  }
  return r.unreadable ? 2 : r.refused ? 1 : 0;
}

// ---- Tests -----------------------------------------------------------------------------------------------------

inline int CountOf(const std::string& s, const char* what) {
  int n = 0;
  for (size_t at = s.find(what); at != std::string::npos; at = s.find(what, at + 1)) ++n;
  return n;
}

// Two unrelated functions of one lever changed (as an update that recompiled both): the one refusal line names both.
void TwoCauses() {
  rstest::Image img;
  if (!img.Load(L"edterrainGraphics41.dll")) {
    Check(false, "resolve report: edterrainGraphics41.dll mapped");
    return;
  }
  uint32_t terr = 0, meta = 0;
  {
    resolve::Engine clean(rg::kManifest);
    clean.ResolveModule(rg::kedterrainGraphics41, img.p, false);
    const resolve::Engine::Decision d = clean.Lever(rg::kLeverTerrainItems);
    Check(d.ready && d.refusing.empty() && d.line.empty() && d.dep == -1,
          "resolve report: terrain items on the installed edterrainGraphics41: ready, nothing refusing, no line");
    terr = clean.Dep(rg::ETG_terrRender).rva, meta = clean.Dep(rg::ETG_metaMaterialRender).rva;
  }
  const uint32_t offT = rstest::Unmasked(rg::kSig_ETG_terrRender, 0x20);
  const uint32_t offM = rstest::Unmasked(rg::kSig_ETG_metaMaterialRender, 0x20);
  if (!terr || !meta || !offT || !offM) {
    Check(false, "resolve report: the two terrain render functions found, with an unmasked byte each");
    return;
  }
  img.p[terr + offT] ^= 0x01;
  img.p[meta + offM] ^= 0x01;
  resolve::Engine e(rg::kManifest);
  e.ResolveModule(rg::kedterrainGraphics41, img.p, false);
  const resolve::Engine::Decision d = e.Lever(rg::kLeverTerrainItems);
  const size_t first = d.line.find("etg.terrainRenderable.render changed"), second = d.line.find("; etg.metaMaterial.render changed");
  Check(!d.ready && d.dep == rg::ETG_terrRender && d.refusing.size() == 2 && d.refusing[0] == rg::ETG_terrRender &&
            d.refusing[1] == rg::ETG_metaMaterialRender &&
            d.line.rfind("resolve: " + std::string(rg::kLevers[rg::kLeverTerrainItems].name) + " off: etg.terrainRenderable.render changed", 0) == 0 &&
            first != std::string::npos && second != std::string::npos && first < second &&
            CountOf(d.line, "(edterrainGraphics41.dll 0x") == 2 && d.line.find("resting") == std::string::npos &&
            d.line.find('\n') == std::string::npos,
        "resolve report: two changed functions of one lever: one line, the first refusing dependency first as before, "
        "then the second with its state, reason and module");
  printf("     %s\n", d.line.c_str());
  // The report on the same images: that lever REFUSED with both reasons; a lever resting on neither still OK.
  std::vector<const uint8_t*> images(rg::kManifest.moduleCount, nullptr);
  images[rg::kedterrainGraphics41] = img.p;
  resolve::Engine re(rg::kManifest);
  const Result r = Build(re, images, "test\n");
  const LeverRow& items = r.levers[rg::kLeverTerrainItems];
  const LeverRow& spatial = r.levers[rg::kLeverMotionSpatial];
  Check(!items.ok && items.reasons.size() == 2 && spatial.ok && r.unreadable == rg::kManifest.moduleCount - 1 &&
            r.text.find("REFUSED  " + std::string(rg::kLevers[rg::kLeverTerrainItems].name)) != std::string::npos &&
            r.text.find("OK       " + std::string(rg::kLevers[rg::kLeverMotionSpatial].name)) != std::string::npos &&
            r.text.find("             etg.metaMaterial.render changed") != std::string::npos,
        "resolve report: the table lists that lever REFUSED with both reasons and an untouched lever of the module OK");
}

// A changed root with dependencies resting on it: the root named, the rest counted (the line stays short); the
// decision still carries every refusing dependency, which the report lists.
void Resting() {
  rstest::Image img;
  if (!img.Load(L"Visualizer.dll")) {
    Check(false, "resolve report: Visualizer.dll mapped");
    return;
  }
  const uint32_t off = rstest::Unmasked(rg::kSig_VIS_getInstance, 0x40);
  resolve::Engine probe(rg::kManifest);
  probe.ResolveModule(rg::kVisualizer, img.p, false);
  const uint32_t getter = probe.Dep(rg::VIS_getInstance).rva;
  if (!getter || !off) {
    Check(false, "resolve report: Visualizer's instance getter found");
    return;
  }
  img.p[getter + off] ^= 0x01;
  resolve::Engine e(rg::kManifest);
  e.ResolveModule(rg::kVisualizer, img.p, false);
  const resolve::Engine::Decision d = e.Lever(rg::kLeverFrameStartXr);
  int resting = 0, causes = 0;
  for (uint16_t id : d.refusing) (resolve::Engine::RestsOnRefused(e.Dep(id)) ? resting : causes)++;
  const std::string tail = "; +" + std::to_string(resting) + " resting on them";
  Check(!d.ready && d.dep == rg::VIS_getInstance && d.refusing.size() >= 3 && resting >= 2 && causes >= 1 &&
            d.line.find("vis.getInstance changed") != std::string::npos && d.line.size() > tail.size() &&
            d.line.compare(d.line.size() - tail.size(), tail.size(), tail) == 0 &&
            CountOf(d.line, "needs vis.getInstance") == 0 && d.line.size() < resolve::Engine::kLineRoom,
        "resolve report: a changed instance getter: named once, the dependencies that only rest on it counted "
        "(+N resting on them), every one of them in the decision's list");
  printf("     %s\n", d.line.c_str());
  // Not loaded at all (the module's DLL absent): every dependency of the lever refuses as a cause; the line stays
  // within the payload's log line.
  resolve::Engine none(rg::kManifest);
  const resolve::Engine::Decision n = none.Lever(rg::kLeverSceneLayout);
  Check(!n.ready && n.refusing.size() == rg::kLevers[rg::kLeverSceneLayout].count && n.line.size() < 2000 &&
            n.line.find("not loaded") != std::string::npos,
        "resolve report: a lever whose module is not loaded lists its dependencies as not loaded within one log line");
}

void Run() {
  if (!dcsinstall::Found()) {
    dcsinstall::Skip("resolve report: every refusing dependency in one line (edterrainGraphics41, Visualizer)");
    return;
  }
  TwoCauses();
  Resting();
}

}  // namespace rreport
