// DCS Control: in-flight keys pressed from outside DCS, without the keyboard.
//
// The reader of the combinations (DcsVr.Cli bindings; src/DcsVr.Core/Bindings/FlightKeys.cs has the same layout) knows
// which joystick buttons and keys are held. It counts each press of an action in this block, one per DCS process, and the
// module that owns the action takes it at its next key poll. A module that listens says so; for the others the reader
// presses a key, as before, so an older module works with a newer app and the other way round.
//
//  - Either side creates the block (CreateFileMapping opens an existing one). It is all zero until someone writes, which
//    reads as "nobody listens, nothing pressed". The name holds the process id of DCS: a server or a second DCS on the
//    same PC never takes another one's press.
//  - One writer per field: presses and pressedAt are the reader's, listening, taken and state the module's. listening counts, so
//    that a listener that ends after its successor has started (a new OpenXR session) does not silence it.
//  - No waits, no locks: Take is two loads when nothing was pressed.
//  - state says how the action stands (Tell, Switched), so that nobody has to read it out of the module's log. Three parts:
//    bits 0-7 the state now + 1, bits 8-15 what the last switch by key made + 1, and from bit 16 a count of those switches.
//    0 in a part is "not told". A press the module refuses leaves the count as it is. The states are the names below.
//  - A press older than kStaleMs is dropped (the module was busy or DCS was loading): the pilot has pressed again by
//    then, and the reader has reported it as not taken.
#pragma once

#include <windows.h>

#include <cstddef>
#include <cstdint>
#include <cwchar>

namespace dcsvr_flight_keys {

constexpr uint32_t kMagic = 0x4B464344;  // "DCFK"
constexpr uint32_t kVersion = 2;         // another layout is another version: neither side uses a block it does not know
constexpr uint32_t kActions = 16;
constexpr uint32_t kStaleMs = 1000;
constexpr uint32_t kMaxBehind = 8;       // more unread presses than this is not a pilot: start over

// The names are those of the profile's settings.
enum Action : uint32_t {
  kPanel = 0,       // diagnosticOverlayKey
  kFrameGen = 1,    // frameGenModeKey
  kEngine = 2,      // engineToggleKey
  kColor = 3,       // colorModeKey
  kNeural = 4,      // neuralToggleKey
  kFarDepth = 5,    // farDepthToggleKey
  kDepthBoost = 6,  // depthBoostToggleKey
  kPupilShift = 7,  // pupilShiftToggleKey
  kAudio = 8,       // audioToggleKey
};

enum State : uint32_t {
  kOff = 0,
  kOn = 1,
  // kColor, beside kOff:
  kColorFix = 1,
  kColorEnhanced = 2,
  // kFrameGen:
  kFgNative = 0,
  kFgAuto = 1,
  kFg2x = 2,
  kFg3x = 3,
};

struct Block {
  uint32_t magic, version, bytes, reserved;
  volatile LONG presses[kActions];    // counts up, wraps
  volatile LONG pressedAt[kActions];  // GetTickCount of the last press
  volatile LONG listening[kActions];  // above 0 while a module takes this action's presses
  volatile LONG taken[kActions];      // the press count the module last acted on
  volatile LONG state[kActions];      // how the action stands, see above
};
static_assert(sizeof(Block) == 336 && offsetof(Block, presses) == 16 && offsetof(Block, pressedAt) == 80 &&
              offsetof(Block, listening) == 144 && offsetof(Block, taken) == 208 && offsetof(Block, state) == 272, "FlightKeys.cs has these offsets");

inline void BlockName(DWORD pid, wchar_t (&out)[64]) { swprintf_s(out, 64, L"Local\\DcsControl.FlightKeys.%lu", pid); }

// The module's side, for one action. Used from one thread (its key poll).
class Listener {
 public:
  Listener() = default;
  Listener(const Listener&) = delete;
  Listener& operator=(const Listener&) = delete;
  ~Listener() { Stop(); }

  // False when the block cannot be made or is of another version: the module goes on with its key alone.
  bool Start(Action action, DWORD pid = GetCurrentProcessId()) {
    Stop();
    wchar_t name[64];
    BlockName(pid, name);
    mapping_ = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, sizeof(Block), name);
    if (mapping_) block_ = static_cast<Block*>(MapViewOfFile(mapping_, FILE_MAP_READ | FILE_MAP_WRITE, 0, 0, sizeof(Block)));
    if (block_ && block_->magic == 0) {  // both sides write the same values: the order does not matter
      block_->bytes = sizeof(Block);
      block_->version = kVersion;
      block_->magic = kMagic;
    }
    if (!block_ || block_->magic != kMagic || block_->version != kVersion) {
      Close();
      return false;
    }
    action_ = action;
    seen_ = block_->presses[action_];  // what was pressed before this module listened is not its business
    InterlockedExchange(&block_->taken[action_], seen_);
    InterlockedIncrement(&block_->listening[action_]);
    return true;
  }

  // One press, once. Several since the last poll come one by one.
  bool Take(DWORD now = GetTickCount()) {
    if (!block_) return false;
    const LONG presses = block_->presses[action_];
    const uint32_t behind = static_cast<uint32_t>(presses) - static_cast<uint32_t>(seen_);
    if (behind == 0) return false;
    if (behind > kMaxBehind || static_cast<uint32_t>(now) - static_cast<uint32_t>(block_->pressedAt[action_]) > kStaleMs) {
      seen_ = presses;
      return false;
    }
    seen_ = static_cast<LONG>(static_cast<uint32_t>(seen_) + 1);
    InterlockedExchange(&block_->taken[action_], seen_);
    return true;
  }

  // How the action stands now, whoever changed it: at every poll, a load and a compare when it is the same.
  void Tell(uint32_t state) { Write(state, false); }
  // The key (the keyboard's or a press taken here) has just made it this.
  void Switched(uint32_t state) { Write(state, true); }

  bool Listening() const { return block_ != nullptr; }

  void Stop() {
    // The last one leaves no state behind that nobody keeps up to date.
    if (block_ && InterlockedDecrement(&block_->listening[action_]) == 0) InterlockedAnd(&block_->state[action_], ~0xFFL);
    Close();
  }

 private:
  void Write(uint32_t state, bool switched) {
    if (!block_) return;
    const uint32_t was = static_cast<uint32_t>(block_->state[action_]), told = (state + 1) & 0xFF;
    const uint32_t now = switched ? (((was >> 16) + 1) << 16) | (told << 8) | told : (was & ~0xFFu) | told;
    if (now != was) InterlockedExchange(&block_->state[action_], static_cast<LONG>(now));
  }

  void Close() {
    if (block_) UnmapViewOfFile(block_);
    if (mapping_) CloseHandle(mapping_);
    block_ = nullptr;
    mapping_ = nullptr;
  }

  HANDLE mapping_ = nullptr;
  Block* block_ = nullptr;
  Action action_ = kPanel;
  LONG seen_ = 0;
};

}  // namespace dcsvr_flight_keys
