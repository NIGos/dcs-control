// vb_pin_calls: what the billboard pin's driver calls do, in a process of its own with a few dozen buffers (BSOD
// 2026-12-16). Counts every kernel graphics call (win32u.dll's NtGdiDdDDI* / NtDxgk* stubs, patched in THIS process
// only) during: an idle step, stock creates, candidate creates, NvAPI_D3D11_GetResourceHandle,
// NvAPI_D3D11_GetResourceGPUVirtualAddress, and the releases. Prints where the two NVAPI queries go (module + RVA of
// the DXGI entry and of the user-mode driver's function), for static reading. No DCS, no stress: 256 buffers of 720 B.
// Every tool of this folder is one file, not part of the build (from the repository root, NAME = calls, stress, dpc_watch,
// meter_test):
//   scripts\msvc.cmd cl /nologo /W4 /O2 /EHsc /std:c++17 /DUNICODE /DWIN32_LEAN_AND_MEAN /DNOMINMAX
//     native\dcsqvcull\tools\vb_pin_stress\NAME.cpp /link d3d11.lib dxgi.lib user32.lib gdi32.lib
#include <d3d11.h>
#include <dxgi.h>
#include <windows.h>

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "../../src/nvapi_va_min.h"

struct Stub {
  const char* name;
  long long* n;
};
static std::vector<Stub> g_stubs;

// Every win32u system-call stub of the family: `lock inc [counter]` in front of a copy of the 24-byte stub.
static int PatchKernelEntries() {
  HMODULE m = LoadLibraryW(L"win32u.dll");
  auto* b = reinterpret_cast<uint8_t*>(m);
  auto* nt = reinterpret_cast<IMAGE_NT_HEADERS*>(b + reinterpret_cast<IMAGE_DOS_HEADER*>(b)->e_lfanew);
  auto* e = reinterpret_cast<IMAGE_EXPORT_DIRECTORY*>(b + nt->OptionalHeader.DataDirectory[0].VirtualAddress);
  auto* names = reinterpret_cast<uint32_t*>(b + e->AddressOfNames);
  auto* ords = reinterpret_cast<uint16_t*>(b + e->AddressOfNameOrdinals);
  auto* fns = reinterpret_cast<uint32_t*>(b + e->AddressOfFunctions);
  auto* code = static_cast<uint8_t*>(VirtualAlloc(nullptr, 1 << 20, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
  auto* cnt = static_cast<long long*>(VirtualAlloc(nullptr, 1 << 16, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
  int k = 0;
  for (uint32_t i = 0; i < e->NumberOfNames; ++i) {
    const char* nm = reinterpret_cast<const char*>(b + names[i]);
    if (strncmp(nm, "NtGdiDdDDI", 10) && strncmp(nm, "NtDxgk", 6)) continue;
    uint8_t* f = b + fns[ords[i]];
    if (memcmp(f, "\x4c\x8b\xd1\xb8", 4) || f[18] != 0x0f || f[19] != 0x05) continue;
    uint8_t* t = code + k * 64;
    long long* c = cnt + k;
    // push rax; mov rax, c; lock inc qword [rax]; pop rax; <stub 24 bytes>
    uint8_t h[] = {0x50, 0x48, 0xb8, 0, 0, 0, 0, 0, 0, 0, 0, 0xf0, 0x48, 0xff, 0x00, 0x58};
    memcpy(h + 3, &c, 8);
    memcpy(t, h, sizeof h);
    memcpy(t + sizeof h, f, 24);
    uint8_t j[12] = {0x48, 0xb8, 0, 0, 0, 0, 0, 0, 0, 0, 0xff, 0xe0};  // mov rax, t; jmp rax
    memcpy(j + 2, &t, 8);
    DWORD old;
    VirtualProtect(f, 12, PAGE_EXECUTE_READWRITE, &old);
    memcpy(f, j, 12);
    VirtualProtect(f, 12, old, &old);
    g_stubs.push_back({nm, c});
    ++k;
  }
  FlushInstructionCache(GetCurrentProcess(), nullptr, 0);
  return k;
}
static std::vector<long long> Snap() {
  std::vector<long long> v;
  for (auto& s : g_stubs) v.push_back(InterlockedAdd64(s.n, 0));
  return v;
}
static void Report(const char* what, const std::vector<long long>& a, double us, int n) {
  const auto b = Snap();
  long long tot = 0;
  std::string d;
  for (size_t i = 0; i < b.size(); ++i)
    if (b[i] != a[i]) tot += b[i] - a[i], d += " " + std::string(g_stubs[i].name) + "=" + std::to_string(b[i] - a[i]);
  printf("%-34s %4d calls, %8.2f us each, kernel calls %lld:%s\n", what, n, us / (n ? n : 1), tot, d.c_str());
}
static double Us() {
  LARGE_INTEGER q, f;
  QueryPerformanceCounter(&q);
  QueryPerformanceFrequency(&f);
  return double(q.QuadPart) * 1e6 / double(f.QuadPart);
}
static void Where(const char* what, void* p) {
  HMODULE m = nullptr;
  char n[MAX_PATH] = "?";
  GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, static_cast<char*>(p), &m);
  GetModuleFileNameA(m, n, MAX_PATH);
  const char* s = strrchr(n, '\\');
  printf("%s: %s + 0x%llx\n", what, s ? s + 1 : n, static_cast<unsigned long long>(static_cast<char*>(p) - reinterpret_cast<char*>(m)));
}

int main() {
  const int patched = PatchKernelEntries();
  printf("win32u graphics stubs counted: %d\n", patched);
  ID3D11Device* dev = nullptr;
  ID3D11DeviceContext* c = nullptr;
  if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &dev, nullptr, &c))) return 1;
  auto q = reinterpret_cast<nvva::QueryFn>(reinterpret_cast<void*>(GetProcAddress(LoadLibraryW(L"nvapi64.dll"), "nvapi_QueryInterface")));
  if (!q) return 2;
  auto s = Snap();
  double t = Us();
  const int st = reinterpret_cast<nvva::InitFn>(q(nvva::kId_Initialize))();
  Report("NvAPI_Initialize", s, Us() - t, 1);
  auto gh = reinterpret_cast<nvva::GetHandleFn>(q(nvva::kId_D3D11_GetResourceHandle));
  auto gv = reinterpret_cast<nvva::GetVaFn>(q(nvva::kId_D3D11_GetResourceGPUVirtualAddress));
  s = Snap(), t = Us();
  reinterpret_cast<nvva::InitFn>(q(nvva::kId_Initialize))();
  Report("NvAPI_Initialize, again", s, Us() - t, 1);
  printf("init %d, entries %d %d\n", st, gh != nullptr, gv != nullptr);
  IDXGIDevice* dx = nullptr;
  dev->QueryInterface(__uuidof(IDXGIDevice), reinterpret_cast<void**>(&dx));
  Where("IDXGIDevice::QueryResourceResidency", (*reinterpret_cast<void***>(dx))[9]);
  Where("ID3D11Device::CreateBuffer", (*reinterpret_cast<void***>(dev))[3]);

  uint8_t bytes[720] = {1, 2, 3};
  const D3D11_BUFFER_DESC d{720, D3D11_USAGE_IMMUTABLE, D3D11_BIND_VERTEX_BUFFER, 0, 0, 0};
  const D3D11_SUBRESOURCE_DATA sd{bytes, 0, 0};
  s = Snap();
  t = Us();
  Sleep(50);
  Report("idle 50 ms", s, 0, 0);
  for (int round = 0; round < 4; ++round) {
    const int n = 64;
    ID3D11Buffer* b[64] = {};
    nvva::Handle h[64] = {};
    uint64_t va[64] = {};
    printf("-- round %d\n", round);
    s = Snap(), t = Us();
    for (auto& x : b) dev->CreateBuffer(&d, &sd, &x);
    Report("CreateBuffer 720 B IMMUTABLE", s, Us() - t, n);
    s = Snap(), t = Us();
    int bad = 0;
    for (int i = 0; i < n; ++i) bad += gh(dev, b[i], &h[i]) != 0;
    Report("NvAPI GetResourceHandle", s, Us() - t, n);
    s = Snap(), t = Us();
    for (int i = 0; i < n; ++i) bad += gv(dev, h[i], &va[i]) != 0;
    Report("NvAPI GetResourceGPUVirtualAddress", s, Us() - t, n);
    if (round == 0) {  // NVAPI's per-device object (private data of the device): the driver entry the query calls
      const GUID g = {0x55007386, 0x1530, 0x4a02, {0xb5, 0xfe, 0x7a, 0x7b, 0x64, 0xd9, 0x67, 0x01}};
      void* o = nullptr;
      UINT sz = sizeof o;
      if (SUCCEEDED(dev->GetPrivateData(g, &sz, &o)) && o) {
        Where("driver entry of the address query", *reinterpret_cast<void**>(static_cast<char*>(o) + 0x438));
        void** k = *reinterpret_cast<void***>(static_cast<char*>(o) + 0x10);
        if (k) Where("  ... and what it jumps to", k[1]);
        static_cast<IUnknown*>(o)->Release();
      }
    }
    int fast = 0;
    for (int i = 0; i < n; ++i) fast += (va[i] >> 10) != ((va[i] + 719) >> 10);
    printf("failed %d, fast %d of %d; offsets in 4 KB:", bad, fast, n);
    for (int i = 0; i < 16; ++i) printf(" %03x", unsigned(va[i] & 0xfff));
    printf("  va0 %llx handle0 %p buffer0 %p\n", static_cast<unsigned long long>(va[0]), h[0], static_cast<void*>(b[0]));
    s = Snap(), t = Us();
    c->Flush();
    Report("Flush", s, Us() - t, 1);
    s = Snap(), t = Us();
    for (auto& x : b) x->Release();
    Report("Release", s, Us() - t, n);
    s = Snap(), t = Us();
    c->Flush();
    Report("Flush", s, Us() - t, 1);
  }
  dx->Release(), c->Release(), dev->Release();
  return 0;
}
