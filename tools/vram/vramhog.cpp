// vramhog: holds N MB of video memory on command, for a repeatable over-budget rig flight with the VRAM guard on (VRAM
// audit 2026-12-07, gap G5). TEST-ONLY; nothing else on the machine changes. The memory is freed when the target goes
// down, when the program ends, or when the process is killed (the driver frees a dead process's allocations).
//
//   vramhog.exe --control <file> [--status <file>] [--adapter hw|warp] [--chunk-mb 256] [--max-mb 16384]
//               [--parent-pid P] [--duration-s S] [--poll-ms 200]
//
// Control file: one line, re-read every --poll-ms when its time stamp changes:
//   "<MB>"  hold that many MB (0 = free everything), e.g. "4096"
//   "quit"  free everything and exit
// The file is the command channel so that the rig's schedule (a 'sidescript' or a file write at a time after FLY) can
// drive it without input or focus. The hog grows or shrinks in --chunk-mb textures (D3D11 DEFAULT R8G8B8A8, render
// target bind so the driver keeps them in VRAM), each touched once with a clear so it is resident, and kept touched
// with one tiny clear per chunk every 2 s (low GPU cost) so VidMm does not demote them first.
// Status file (rewritten after every change and every 2 s): "held_mb=<n> target_mb=<n> chunks=<n> failed=<n>
// local_usage_mb=<n> local_budget_mb=<n> state=<holding|growing|short|capped|quit>" (DXGI numbers of this process).
// Ends at --duration-s (default 1800), when --parent-pid exits, or on "quit". --max-mb caps the target (default 16384).
// Exit 0 ok, 1 no device, 2 arguments.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <d3d11_1.h>
#include <dxgi1_4.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <cstdio>
#include <string>
#include <vector>

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dxgi.lib")

using Microsoft::WRL::ComPtr;

namespace {

struct Opts {
  std::wstring control, status;
  bool warp = false;
  int chunkMb = 256, maxMb = 16384, durationS = 1800, pollMs = 200;
  DWORD parentPid = 0;
};

struct Chunk {
  ComPtr<ID3D11Texture2D> tex;
  ComPtr<ID3D11RenderTargetView> rtv;
};

// "<MB>" -> MB, "quit" -> -2, unreadable / empty -> -1
int ReadCommand(const std::wstring& path, FILETIME* last, bool* changed) {
  *changed = false;
  WIN32_FILE_ATTRIBUTE_DATA a{};
  if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &a)) return -1;
  if (CompareFileTime(&a.ftLastWriteTime, last) == 0) return -1;
  HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                         OPEN_EXISTING, 0, nullptr);
  if (h == INVALID_HANDLE_VALUE) return -1;
  char buf[64] = {};
  DWORD n = 0;
  ReadFile(h, buf, sizeof(buf) - 1, &n, nullptr);
  CloseHandle(h);
  *last = a.ftLastWriteTime;
  *changed = true;
  std::string s(buf, n);
  while (!s.empty() && (s.back() == '\r' || s.back() == '\n' || s.back() == ' ')) s.pop_back();
  size_t i = 0;
  while (i < s.size() && (s[i] == ' ' || s[i] == '\xef' || s[i] == '\xbb' || s[i] == '\xbf')) ++i;  // BOM, spaces
  s = s.substr(i);
  if (s == "quit") return -2;
  if (s.empty() || s.find_first_not_of("0123456789") != std::string::npos || s.size() > 7) return -1;
  return atoi(s.c_str());
}

void WriteStatus(const std::wstring& path, const char* text) {
  if (path.empty()) return;
  const std::wstring tmp = path + L".tmp";
  HANDLE h = CreateFileW(tmp.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, 0, nullptr);
  if (h == INVALID_HANDLE_VALUE) return;
  DWORD n = 0;
  WriteFile(h, text, static_cast<DWORD>(strlen(text)), &n, nullptr);
  CloseHandle(h);
  MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING);
}

bool ParseArgs(int argc, wchar_t** argv, Opts& o) {
  for (int i = 1; i < argc; ++i) {
    std::wstring a = argv[i], v;
    auto next = [&]() {
      if (i + 1 >= argc) return false;
      v = argv[++i];
      return true;
    };
    if (a == L"--control" && next()) o.control = v;
    else if (a == L"--status" && next()) o.status = v;
    else if (a == L"--adapter" && next()) o.warp = (v == L"warp");
    else if (a == L"--chunk-mb" && next()) o.chunkMb = std::min(1024, std::max(16, _wtoi(v.c_str())));
    else if (a == L"--max-mb" && next()) o.maxMb = std::max(0, _wtoi(v.c_str()));
    else if (a == L"--duration-s" && next()) o.durationS = std::max(1, _wtoi(v.c_str()));
    else if (a == L"--poll-ms" && next()) o.pollMs = std::max(20, _wtoi(v.c_str()));
    else if (a == L"--parent-pid" && next()) o.parentPid = static_cast<DWORD>(_wtoi(v.c_str()));
    else {
      fwprintf(stderr, L"vramhog: unknown or incomplete argument %s\n", a.c_str());
      return false;
    }
  }
  if (o.control.empty()) {
    fwprintf(stderr, L"vramhog: --control <file> is required\n");
    return false;
  }
  return true;
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
  Opts o;
  if (!ParseArgs(argc, argv, o)) return 2;
  SetPriorityClass(GetCurrentProcess(), BELOW_NORMAL_PRIORITY_CLASS);
  ComPtr<ID3D11Device> dev;
  ComPtr<ID3D11DeviceContext> ctx;
  if (FAILED(D3D11CreateDevice(nullptr, o.warp ? D3D_DRIVER_TYPE_WARP : D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0,
                               D3D11_SDK_VERSION, &dev, nullptr, &ctx))) {
    fprintf(stderr, "vramhog: no D3D11 device\n");
    return 1;
  }
  ComPtr<IDXGIDevice> dxd;
  ComPtr<IDXGIAdapter> ad;
  ComPtr<IDXGIAdapter3> ad3;
  if (SUCCEEDED(dev.As(&dxd)) && SUCCEEDED(dxd->GetAdapter(&ad))) ad.As(&ad3);
  // a chunk: square RGBA8 texture of chunkMb (side = sqrt(bytes / 4))
  const UINT side = static_cast<UINT>(std::sqrt(static_cast<double>(o.chunkMb) * 1048576.0 / 4.0));
  const double chunkMbReal = static_cast<double>(side) * side * 4 / 1048576.0;
  std::vector<Chunk> chunks;
  int target = 0, failed = 0;
  bool capped = false, quit = false;
  FILETIME last{};
  HANDLE parent = o.parentPid ? OpenProcess(SYNCHRONIZE, FALSE, o.parentPid) : nullptr;
  const ULONGLONG t0 = GetTickCount64();
  ULONGLONG lastTouch = 0;
  const float black[4] = {0, 0, 0, 0};
  auto status = [&](const char* state) {
    DXGI_QUERY_VIDEO_MEMORY_INFO li{};
    if (ad3) ad3->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &li);
    char b[256];
    snprintf(b, sizeof(b), "held_mb=%d target_mb=%d chunks=%zu failed=%d local_usage_mb=%llu local_budget_mb=%llu state=%s\n",
             static_cast<int>(chunks.size() * chunkMbReal + 0.5), target, chunks.size(), failed,
             (unsigned long long)(li.CurrentUsage >> 20), (unsigned long long)(li.Budget >> 20), state);
    WriteStatus(o.status, b);
  };
  status("holding");
  while (!quit) {
    bool changed = false;
    const int cmd = ReadCommand(o.control, &last, &changed);
    if (changed) {
      if (cmd == -2) quit = true;
      else if (cmd >= 0) target = std::min(cmd, o.maxMb), capped = cmd > o.maxMb, failed = 0;
    }
    if (quit) break;
    const size_t want = static_cast<size_t>(target / chunkMbReal + 0.5);
    bool moved = false;
    while (chunks.size() > want) chunks.pop_back(), moved = true;
    if (chunks.size() < want && !failed) {
      D3D11_TEXTURE2D_DESC d{};
      d.Width = d.Height = side;
      d.MipLevels = d.ArraySize = 1;
      d.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
      d.SampleDesc.Count = 1;
      d.Usage = D3D11_USAGE_DEFAULT;
      d.BindFlags = D3D11_BIND_RENDER_TARGET;
      while (chunks.size() < want) {
        Chunk c;
        if (FAILED(dev->CreateTexture2D(&d, nullptr, &c.tex)) || FAILED(dev->CreateRenderTargetView(c.tex.Get(), nullptr, &c.rtv))) {
          ++failed;  // stays at what it has until the next command
          break;
        }
        ctx->ClearRenderTargetView(c.rtv.Get(), black);  // resident now
        chunks.push_back(std::move(c));
        moved = true;
      }
      ctx->Flush();
    }
    if (chunks.size() < want) ctx->Flush();
    const ULONGLONG now = GetTickCount64();
    if (now - lastTouch >= 2000) {
      for (auto& c : chunks) {
        const D3D11_RECT r{0, 0, 1, 1};
        ComPtr<ID3D11DeviceContext1> c1;
        if (SUCCEEDED(ctx.As(&c1))) c1->ClearView(c.rtv.Get(), black, &r, 1);
      }
      ctx->Flush();
      lastTouch = now;
      moved = true;
    }
    if (moved || changed) status(capped ? "capped" : chunks.size() < want ? (failed ? "short" : "growing") : "holding");
    if (now - t0 >= static_cast<ULONGLONG>(o.durationS) * 1000) break;
    if (parent && WaitForSingleObject(parent, 0) == WAIT_OBJECT_0) break;
    Sleep(o.pollMs);
  }
  chunks.clear();
  ctx->ClearState();
  ctx->Flush();
  status("quit");
  if (parent) CloseHandle(parent);
  return 0;
}
