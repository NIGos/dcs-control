// Unload menu hangar in flight: DCS keeps the VR main menu's scene (a hangar with an aircraft) loaded during a mission.
// Scripts/UI/ManagerDemoScene.lua changes that scene through a function of DCS's menu state, which the hooks' own Lua
// state does not have. This calls what that function calls, HMDUtils::UI_VRScene::changeScene (exported by
// Visualizer.dll), on the same thread: an empty scene when a mission begins to load, the menu's own when it ends. Nothing
// is patched or hooked and no DCS file changes. The scene object and its path are found from the one place in
// Visualizer.dll that calls changeScene; where the code there is not the expected one, nothing is touched.
#pragma once

#include <windows.h>

#include <cstdint>
#include <cstring>
#include <string>

namespace menuscene {

using ChangeFn = void (*)(void* scene, const char* path, const char* function);
constexpr const char* kChangeName = "?changeScene@UI_VRScene@HMDUtils@@QEAAXPEBD0@Z";
constexpr const char* kFunction = "loadScene";  // the scene scripts' function, as DCS passes it

struct Target {
  void** scene = nullptr;  // DCS's pointer to the menu's scene (null outside VR)
  uint32_t path = 0;       // its current script's path: an std::string at this offset
  ChangeFn change = nullptr;
};

inline int32_t Rel(const uint8_t* p) {
  int32_t v;
  memcpy(&v, p, 4);
  return v;
}

// `change` = changeScene in the mapped image.
inline bool Resolve(const uint8_t* image, const uint8_t* change, Target& out, const char*& why) {
  why = "changeScene is not in this DCS version";
  if (!image || !change) return false;
  const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(image + reinterpret_cast<const IMAGE_DOS_HEADER*>(image)->e_lfanew);
  const uint32_t size = nt->OptionalHeader.SizeOfImage;
  const auto* sec = IMAGE_FIRST_SECTION(nt);
  const auto at = [&](const uint8_t* p, size_t n, DWORD need, DWORD bar) {
    if (p < image || p >= image + size) return false;
    const uint32_t rva = static_cast<uint32_t>(p - image);
    for (int i = 0; i < nt->FileHeader.NumberOfSections; ++i)
      if (rva >= sec[i].VirtualAddress && rva + n <= sec[i].VirtualAddress + sec[i].Misc.VirtualSize)
        return (sec[i].Characteristics & need) == need && !(sec[i].Characteristics & bar);
    return false;
  };
  if (!at(change, 0x40, IMAGE_SCN_MEM_EXECUTE, 0)) return false;
  // changeScene compares the path with the scene's own first: add rcx, <offset>; call
  uint32_t path = 0;
  for (int i = 0; i + 8 <= 0x40 && !path; ++i)
    if (change[i] == 0x48 && change[i + 1] == 0x81 && change[i + 2] == 0xC1 && change[i + 7] == 0xE8)
      path = static_cast<uint32_t>(Rel(change + i + 3));
  why = "changeScene does not read the scene's path as expected";
  if (path < 0x40 || path > 0x4000 || (path & 7)) return false;
  // mov rcx, [scene]; lea r8, "loadScene"; mov rdx, rax; call changeScene
  const uint8_t* found = nullptr;
  int n = 0;
  for (int i = 0; i < nt->FileHeader.NumberOfSections; ++i) {
    if (!(sec[i].Characteristics & IMAGE_SCN_MEM_EXECUTE) || sec[i].Misc.VirtualSize < 0x20) continue;
    const uint8_t* p = image + sec[i].VirtualAddress + 0x11;
    const uint8_t* end = image + sec[i].VirtualAddress + sec[i].Misc.VirtualSize - 5;
    for (; p <= end; ++p)
      if (*p == 0xE8 && p + 5 + Rel(p + 1) == change && p[-0x11] == 0x48 && p[-0x10] == 0x8B && p[-0xF] == 0x0D &&
          p[-0xA] == 0x4C && p[-9] == 0x8D && p[-8] == 0x05 && p[-3] == 0x48 && p[-2] == 0x8B && p[-1] == 0xD0)
        found = p, ++n;
  }
  why = "the menu's call of changeScene is not as expected";
  if (n != 1) return false;
  const uint8_t* name = found - 3 + Rel(found - 7);
  const uint8_t* scene = found - 0xA + Rel(found - 0xE);
  if (!at(name, strlen(kFunction) + 1, IMAGE_SCN_MEM_READ, 0) || strcmp(reinterpret_cast<const char*>(name), kFunction) != 0 ||
      !at(scene, 8, IMAGE_SCN_MEM_WRITE, IMAGE_SCN_MEM_EXECUTE) || (reinterpret_cast<uintptr_t>(scene) & 7))
    return false;
  out.scene = reinterpret_cast<void**>(const_cast<uint8_t*>(scene));
  out.path = path;
  out.change = reinterpret_cast<ChangeFn>(const_cast<uint8_t*>(change));
  why = "";
  return true;
}

// The scene's current script path (an std::string: 16 bytes of text or a pointer, the length, the capacity).
inline bool ReadPath(const Target& t, const void* scene, char (&out)[1024]) {
  __try {
    const uint8_t* s = static_cast<const uint8_t*>(scene) + t.path;
    size_t len, cap;
    memcpy(&len, s + 16, 8);
    memcpy(&cap, s + 24, 8);
    if (len == 0 || len > cap || cap < 15 || len >= sizeof(out)) return false;
    const char* text = reinterpret_cast<const char*>(s);
    if (cap > 15) memcpy(&text, s, 8);
    memcpy(out, text, len);
    out[len] = 0;
    return strlen(out) == len && len > 4 && _stricmp(out + len - 4, ".lua") == 0;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}

struct Swap {
  Target t;
  std::string menu;  // the menu's own scene while the empty one is loaded

  // Both return the line to log; `ok` = the scene is now the one asked for.
  std::string Out(const char* empty, bool& ok) {
    ok = false;
    void* scene = t.scene ? *t.scene : nullptr;
    if (!scene) return "kept: DCS shows no VR menu";
    char now[1024];
    if (!ReadPath(t, scene, now)) return "kept: the menu's scene is not known";
    if (strcmp(now, empty) != 0) {
      t.change(scene, empty, kFunction);
      menu = now;
    }
    ok = !menu.empty();
    return ok ? "unloaded for the mission (" + menu + ")" : "kept: the menu's scene is not known";
  }
  std::string Back(const char* empty, bool& ok) {
    ok = false;
    if (menu.empty()) return "";
    const std::string own = std::move(menu);
    menu.clear();
    void* scene = t.scene ? *t.scene : nullptr;
    if (!scene) return "DCS has no VR menu any more";
    char now[1024];
    ok = true;
    if (ReadPath(t, scene, now) && strcmp(now, empty) != 0) return std::string("the menu has another scene already (") + now + ")";
    t.change(scene, own.c_str(), kFunction);
    return "loaded again (" + own + ")";
  }
};

}  // namespace menuscene
