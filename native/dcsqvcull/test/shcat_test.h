// f7 [Diag] ShaderCatalog (shcat_capture.h): the pure parts on shaders of all six stages compiled here (our own HLSL),
// and, with QV_SHCAT_ONLY=1, the whole path: key 0 installs nothing; key 1 hooks the creation entries, shaders created
// on a WARP device land in a temporary folder once each (id = container checksum, index line, repeats counted), and
// Shutdown takes the observers and the HS / DS hooks out and joins the writer. The hook path is left out of the full run
// because it installs the shared creation record for the rest of the process.
#pragma once

namespace shcattest {

const char kSrcVs[] = "float4 main(float3 p : POSITION) : SV_Position { return float4(p, 1); }";
const char kSrcPs[] = "float4 c; float4 main() : SV_Target { return c * 2; }";
const char kSrcGs[] =
    "struct V { float4 p : SV_Position; };\n"
    "[maxvertexcount(3)] void main(triangle V i[3], inout TriangleStream<V> s) { s.Append(i[0]); s.Append(i[1]); "
    "s.Append(i[2]); }";
const char kSrcHs[] =
    "struct C { float4 p : POS; };\n"
    "struct K { float e[3] : SV_TessFactor; float i : SV_InsideTessFactor; };\n"
    "K Pc(InputPatch<C, 3> ip) { K k; k.e[0] = 2; k.e[1] = 2; k.e[2] = 2; k.i = 2; return k; }\n"
    "[domain(\"tri\")] [partitioning(\"integer\")] [outputtopology(\"triangle_cw\")] [outputcontrolpoints(3)] "
    "[patchconstantfunc(\"Pc\")] C main(InputPatch<C, 3> ip, uint i : SV_OutputControlPointID) { return ip[i]; }";
const char kSrcDs[] =
    "struct C { float4 p : POS; };\n"
    "struct K { float e[3] : SV_TessFactor; float i : SV_InsideTessFactor; };\n"
    "[domain(\"tri\")] float4 main(K k, float3 b : SV_DomainLocation, const OutputPatch<C, 3> q) : SV_Position "
    "{ return q[0].p * b.x + q[1].p * b.y + q[2].p * b.z; }";
const char kSrcCs[] = "RWBuffer<uint> u; [numthreads(8, 1, 1)] void main(uint3 t : SV_DispatchThreadID) { u[t.x] = t.x; }";

std::vector<uint8_t> Build(const char* src, const char* target) {
  ID3DBlob* code = nullptr;
  ID3DBlob* err = nullptr;
  std::vector<uint8_t> out;
  if (!chainfast::LoadCompiler()) return out;  // d3dcompiler_47 from System32 (the tests link no import library)
  if (SUCCEEDED(chainfast::g_compile(src, strlen(src), "shcat", nullptr, nullptr, "main", target, 0, 0, &code, &err)) && code)
    out.assign(static_cast<uint8_t*>(code->GetBufferPointer()),
               static_cast<uint8_t*>(code->GetBufferPointer()) + code->GetBufferSize());
  if (err) {
    if (!code) printf("  shcat: %s: %s\n", target, static_cast<const char*>(err->GetBufferPointer()));
    err->Release();
  }
  if (code) code->Release();
  return out;
}

struct Src {
  const char* src;
  const char* target;
  int stage;
};
const Src kAll[6] = {{kSrcVs, "vs_5_0", shcat::kVs}, {kSrcPs, "ps_5_0", shcat::kPs}, {kSrcGs, "gs_5_0", shcat::kGs},
                     {kSrcHs, "hs_5_0", shcat::kHs}, {kSrcDs, "ds_5_0", shcat::kDs}, {kSrcCs, "cs_5_0", shcat::kCs}};

void Pure() {
  bool stagesOk = true, validOk = true, idOk = true, fnvOk = true;
  for (const Src& s : kAll) {
    const std::vector<uint8_t> b = Build(s.src, s.target);
    if (b.empty()) {
      stagesOk = false;
      continue;
    }
    stagesOk = stagesOk && shcat::StageOf(b.data(), b.size()) == s.stage;
    validOk = validOk && shcat::Valid(b.data(), b.size()) && !shcat::Valid(b.data(), 20);
    char want[33];
    for (int i = 0; i < 16; ++i) snprintf(want + 2 * i, 3, "%02x", b[4 + i]);
    idOk = idOk && shcat::IdHex(b.data()) == want;
    const uint8_t* p = nullptr;
    uint32_t len = 0;
    fnvOk = fnvOk && chainfast::ShexChunk(b.data(), b.size(), &p, &len) && shcat::ShexFnv(b.data(), b.size()) == chainfast::Fnv64(p, len);
  }
  Check(stagesOk, "shader catalog: the stage of each of the six kinds read from its code token");
  Check(validOk, "shader catalog: compiled containers valid, a cut one not");
  Check(idOk, "shader catalog: id = container checksum (bytes 4..19) in lower-case hex");
  Check(fnvOk, "shader catalog: shex_fnv = chain fast's FNV-1a 64 of the code chunk");
  std::vector<uint8_t> junk(64, 0);
  memcpy(junk.data(), "DXBC", 4);
  Check(!shcat::Valid(junk.data(), junk.size()) && shcat::StageOf(junk.data(), junk.size()) < 0 &&
            !shcat::Valid(nullptr, 100) && !shcat::Valid("NOPE0000000000000000000000000000000", 36),
        "shader catalog: junk, null and non-DXBC bytes refused");
  const std::string line = shcat::IndexLine(std::string(32, 'a'), shcat::kHs, 1234, 0x0123456789abcdefull, 5021.4);
  Check(line == std::string(32, 'a') + "\ths\t1234\t0123456789abcdef\t5021\t1", "shader catalog: index line format");
  const std::wstring mod = L"C:\\mod\\";
  Check(shcat::ResolveDir(L"", mod) == L"C:\\mod\\shaders\\" && shcat::ResolveDir(L"rel\\x", mod) == L"C:\\mod\\shaders\\" &&
            shcat::ResolveDir(L"E:/a/b", mod) == L"E:\\a\\b\\" && shcat::ResolveDir(L"E:\\a\\b\\", mod) == L"E:\\a\\b\\" &&
            shcat::ResolveDir(L"\\\\srv\\s", mod) == L"\\\\srv\\s\\" &&
            shcat::ResolveDir(std::wstring(L"E:\\") + std::wstring(230, L'x'), mod) == L"C:\\mod\\shaders\\",
        "shader catalog: output folder from the key (absolute kept, relative / empty / too long -> module folder)");
}

int CountFiles(const std::wstring& dir, const wchar_t* pattern) {
  WIN32_FIND_DATAW fd;
  HANDLE h = FindFirstFileW((dir + pattern).c_str(), &fd);
  if (h == INVALID_HANDLE_VALUE) return 0;
  int n = 0;
  do ++n;
  while (FindNextFileW(h, &fd));
  FindClose(h);
  return n;
}

void HookPath() {
  Check(!shcat::AtStart(0, L"", L"C:\\none\\") && !shcat::g_on.load() && !eshd::g_createObs.load() &&
            !chainfast::g_createObs.load() && !shcat::g_writer.joinable(),
        "shader catalog: key 0 installs nothing (no observer, no hook, no thread)");
  wchar_t tmp[MAX_PATH];
  GetTempPathW(MAX_PATH, tmp);
  wchar_t name[64];
  swprintf_s(name, L"qv_shcat_%lu\\", GetCurrentProcessId());
  const std::wstring dir = std::wstring(tmp) + name + L"sub\\";
  const bool on = shcat::AtStart(1, dir, L"C:\\none\\");
  Check(on && shcat::g_on.load() && eshd::g_createObs.load() && chainfast::g_createObs.load() && shcat::g_slotHs &&
            shcat::g_slotDs,
        "shader catalog: key 1 hooks PS/VS/GS (creation record), CS (chain fast) and HS/DS");
  ID3D11Device* d = nullptr;
  ID3D11DeviceContext* c = nullptr;
  D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;
  if (!on || FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, &fl, 1, D3D11_SDK_VERSION, &d, nullptr, &c))) {
    QvSkip("shader catalog: no WARP device\n");
    shcat::Shutdown();
    return;
  }
  int made = 0;
  for (int rep = 0; rep < 2; ++rep)  // every shader twice: one file each, two creations
    for (const Src& s : kAll) {
      const std::vector<uint8_t> b = Build(s.src, s.target);
      IUnknown* o = nullptr;
      HRESULT hr = E_FAIL;
      switch (s.stage) {
        case shcat::kVs: hr = d->CreateVertexShader(b.data(), b.size(), nullptr, reinterpret_cast<ID3D11VertexShader**>(&o)); break;
        case shcat::kPs: hr = d->CreatePixelShader(b.data(), b.size(), nullptr, reinterpret_cast<ID3D11PixelShader**>(&o)); break;
        case shcat::kGs: hr = d->CreateGeometryShader(b.data(), b.size(), nullptr, reinterpret_cast<ID3D11GeometryShader**>(&o)); break;
        case shcat::kHs: hr = d->CreateHullShader(b.data(), b.size(), nullptr, reinterpret_cast<ID3D11HullShader**>(&o)); break;
        case shcat::kDs: hr = d->CreateDomainShader(b.data(), b.size(), nullptr, reinterpret_cast<ID3D11DomainShader**>(&o)); break;
        default: hr = d->CreateComputeShader(b.data(), b.size(), nullptr, reinterpret_cast<ID3D11ComputeShader**>(&o)); break;
      }
      if (SUCCEEDED(hr) && o) ++made, o->Release();
    }
  shcat::Shutdown();
  c->Release();
  d->Release();
  const int files = CountFiles(dir, L"*.dxbc");
  int lines = 0;
  bool stagesSeen[6] = {};
  FILE* f = nullptr;
  _wfopen_s(&f, (dir + L"index.tsv").c_str(), L"r");
  char ln[256];
  while (f && fgets(ln, sizeof(ln), f)) {
    ++lines;
    for (int k = 0; k < 6; ++k)
      if (strstr(ln, (std::string("\t") + shcat::kStageName[k] + "\t").c_str())) stagesSeen[k] = true;
  }
  if (f) fclose(f);
  bool allStages = true;
  for (bool b : stagesSeen) allStages = allStages && b;
  printf("  shader catalog: %d created, %d files, %d index lines, %s\n", made, files, lines, shcat::Summary().c_str());
  Check(made == 12 && files == 6 && lines == 6 && allStages && shcat::g_unique.load() == 6 && shcat::g_calls.load() >= 12 &&
            shcat::g_written.load() == 6 && shcat::g_dropped.load() == 0,
        "shader catalog: twelve creations of six shaders on WARP -> six files, six index lines, every stage");
  Check(!shcat::g_on.load() && !eshd::g_createObs.load() && !chainfast::g_createObs.load() && !shcat::g_slotHs &&
            !shcat::g_writer.joinable(),
        "shader catalog: Shutdown removes the observers and the HS/DS hooks and joins the writer");
  // a second run over the same folder: nothing rewritten, counted as on disk
  shcat::g_seen.clear();
  shcat::g_written = 0;
  shcat::g_onDisk = 0;
  if (shcat::AtStart(1, dir, L"C:\\none\\")) {
    const std::vector<uint8_t> b = Build(kSrcPs, "ps_5_0");
    shcat::Note(b.data(), b.size());
    shcat::Shutdown();
  }
  Check(shcat::g_written.load() == 0 && shcat::g_onDisk.load() == 1, "shader catalog: a file from an earlier flight is kept");
  // clean up the temporary folder
  WIN32_FIND_DATAW fd;
  HANDLE h = FindFirstFileW((dir + L"*").c_str(), &fd);
  if (h != INVALID_HANDLE_VALUE) {
    do
      if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) DeleteFileW((dir + fd.cFileName).c_str());
    while (FindNextFileW(h, &fd));
    FindClose(h);
  }
  RemoveDirectoryW(dir.c_str());
  RemoveDirectoryW((std::wstring(tmp) + name).c_str());
}

void Run(bool hooks) {
  Pure();
  if (hooks) HookPath();
}

}  // namespace shcattest
