// The in-flight keys pressed from outside DCS (src/dcsvr_flight_keys.h): the module's side against a block written as the
// app writes it. No DCS, no GPU, no keyboard.
#include "../src/dcsvr_flight_press.h"

#include <cstdio>

namespace {
namespace fk = dcsvr_flight_keys;
int g_failed = 0;
void Check(bool ok, const char* what) {
  printf("%s %s\n", ok ? "ok  " : "FAIL", what);
  if (!ok) ++g_failed;
}
// The reader's side.
struct Reader {
  HANDLE mapping = nullptr;
  fk::Block* block = nullptr;
  explicit Reader(DWORD pid) {
    wchar_t name[64];
    fk::BlockName(pid, name);
    mapping = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, sizeof(fk::Block), name);
    if (mapping) block = static_cast<fk::Block*>(MapViewOfFile(mapping, FILE_MAP_READ | FILE_MAP_WRITE, 0, 0, sizeof(fk::Block)));
  }
  ~Reader() {
    if (block) UnmapViewOfFile(block);
    if (mapping) CloseHandle(mapping);
  }
  void Press(fk::Action a, DWORD at) {
    block->pressedAt[a] = static_cast<LONG>(at);
    InterlockedIncrement(&block->presses[a]);
  }
};
}  // namespace

int main() {
  const DWORD pid = GetCurrentProcessId();
  {
    fk::Listener none;
    Check(!none.Take() && !none.Listening(), "not started: nothing is taken");
  }
  {
    Reader r(pid);
    Check(r.block != nullptr, "the reader makes the block first");
    r.Press(fk::kEngine, 100);  // before anyone listens
    fk::Listener engine;
    Check(engine.Start(fk::kEngine) && r.block->listening[fk::kEngine] == 1 && r.block->magic == fk::kMagic, "the module says it listens");
    Check(!engine.Take(100), "a press from before is not taken");
    r.Press(fk::kEngine, 200);
    Check(engine.Take(230) && !engine.Take(230) && r.block->taken[fk::kEngine] == r.block->presses[fk::kEngine], "one press is taken once and confirmed");
    r.Press(fk::kColor, 300);
    Check(!engine.Take(300) && r.block->listening[fk::kColor] == 0, "another action's press is not");
    r.Press(fk::kEngine, 400);
    r.Press(fk::kEngine, 410);
    Check(engine.Take(420) && engine.Take(470) && !engine.Take(520), "two presses between two polls are two");
    r.Press(fk::kEngine, 1000);
    const LONG before = r.block->taken[fk::kEngine];
    Check(!engine.Take(1000 + fk::kStaleMs + 1) && r.block->taken[fk::kEngine] == before, "a stale press is dropped and never confirmed");
    r.Press(fk::kEngine, 0xFFFFFFF0u);
    Check(engine.Take(0x10u), "the tick count may wrap");
    r.block->presses[fk::kEngine] = r.block->presses[fk::kEngine] + 1000;
    r.block->pressedAt[fk::kEngine] = 5000;
    Check(!engine.Take(5000) && !engine.Take(5000), "a count that jumps is no press");
    fk::Listener other;
    Check(other.Start(fk::kEngine, pid + 1) && !other.Take(), "another DCS has its own block");
    r.Press(fk::kEngine, 6000);
    Check(!other.Take(6000) && engine.Take(6000), "and only the right one takes the press");
    {
      fk::Listener next;
      Check(next.Start(fk::kEngine) && r.block->listening[fk::kEngine] == 2, "a second listener, as in a new OpenXR session");
    }
    Check(r.block->listening[fk::kEngine] == 1, "one that ends leaves the other listening");
    engine.Stop();
    Check(r.block->listening[fk::kEngine] == 0 && !engine.Take(6000), "stopped: the reader sees it");
    r.block->presses[fk::kEngine] = 0x7FFFFFFF;
    Check(engine.Start(fk::kEngine), "started again, as after a reload of the module");
    r.Press(fk::kEngine, 7000);
    Check(engine.Take(7000) && !engine.Take(7000), "the count may wrap");
  }
  {
    fk::Listener none;
    none.Tell(fk::kOn);
    none.Switched(fk::kOn);  // not started: nowhere to write
    Reader r(pid);
    const auto state = [&r] { return static_cast<uint32_t>(r.block->state[fk::kColor]); };
    {
      fk::Listener color;
      Check(color.Start(fk::kColor) && state() == 0, "a state is not told until the module does");
      color.Tell(fk::kOff);
      Check(state() == 1, "off, by no key");
      color.Switched(fk::kColorFix);
      Check(state() == 0x10202, "the key made it Fix: the state, what the switch made it, and one switch");
      color.Tell(fk::kColorFix);
      Check(state() == 0x10202, "told again: the same");
      color.Tell(fk::kColorEnhanced);
      Check(state() == 0x10203, "changed in another way: no switch by key");
      color.Switched(fk::kColorEnhanced);
      Check(state() == 0x20303, "a second switch counts even when the state is the same");
      r.block->state[fk::kColor] = static_cast<LONG>(0xFFFF0303u);
      color.Switched(fk::kOff);
      Check(state() == 0x0101, "the count of switches may wrap");
      color.Switched(fk::kColorFix);
      Check(r.block->state[fk::kEngine] == 0, "another action's state is left alone");
      {
        fk::Listener next;
        (void)next.Start(fk::kColor);
      }
      Check(state() == 0x10202, "one listener that ends leaves the other's state");
    }
    Check(state() == 0x10200, "the last one takes its state away and leaves the count");
  }
  {
    fk::Listener first;
    Check(first.Start(fk::kEngine), "the module makes the block first");
    Reader r(pid);
    Check(r.block && r.block->magic == fk::kMagic && r.block->version == fk::kVersion && r.block->bytes == sizeof(fk::Block) && r.block->listening[fk::kEngine] == 1, "the reader finds it");
    r.Press(fk::kEngine, 50);
    Check(first.Take(60), "and its press arrives");
  }
  {
    Reader r(pid);
    r.block->magic = fk::kMagic;
    r.block->version = fk::kVersion + 1;
    fk::Listener engine;
    Check(!engine.Start(fk::kEngine) && !engine.Listening() && r.block->listening[fk::kEngine] == 0, "a block of another version is left alone");
  }
  printf("%d failure(s)\n", g_failed);
  return g_failed ? 1 : 0;
}
