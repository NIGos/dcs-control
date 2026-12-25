// Config thread: the handshake with OFXR's layer about the helmet symbols (TickHelmet)
// Part of symbology.h, included there in its place (inside its namespace); not a header of its own.

// Private V2 handshake with the loaded reader. Resolve under a short DLL
// reference on the config thread. An older reader leaves all flags zero.
constexpr unsigned kWhole = 1, kRelative = 2, kUnlocked = 4, kDiag = 8, kArmed = 16, kOmit = 32, kReserve = 64;
std::atomic<unsigned> g_helmetFlags{0}, g_helmetViews{0};
unsigned g_frameFlags = 0;
Wide g_wanted{};
bool g_wideFailed = false;
std::atomic<uint32_t> g_learnResets{0};  // ResetLearn's count: TickHelmet tells the reader of each
bool PrepareSamples();
using HelmetPoll = unsigned (*)(unsigned);
inline unsigned HelmetFlags(HelmetPoll poll, unsigned seen) {
  if (!poll) return 0;
  const unsigned response = poll(0x48420000u | (seen & 15u));
  return seen && (response & ~127u) == 0x52420000u ? response & 127u : 0;
}
inline unsigned HelmetPollOnce(HelmetPoll poll, unsigned seen, bool reset) {
  if (reset && seen) HelmetFlags(poll, 0);
  return HelmetFlags(poll, seen);
}
void TickHelmet() {
  // A mission reset is told by itself (a poll without views): the next aircraft's views may be learnt before this tick,
  // and the reader would keep its refusal of Best (no memory) from the aircraft before.
  static uint32_t told = 0;
  const uint32_t resets = g_learnResets.load(std::memory_order_acquire);
  const bool reset = resets != told;
  const unsigned seen = g_helmetViews.load();
  if (!seen && !reset) {  // (views dropped with a scene overlay, GitHub #79: a poll without views means a reset)
    g_helmetFlags.store(0);
    return;
  }
  // A bound trial follows every key poll. Otherwise discovery only needs
  // the normal configuration cadence. Always send a mission reset promptly.
  static ULONGLONG next = 0;
  const auto now = GetTickCount64();
  if (seen && now < next && !reset && !(g_helmetFlags.load() & kArmed)) return;
  next = seen ? now + 1000 : 0;
  told = resets;
  unsigned flags = 0;
  HMODULE mod = nullptr;
  if (GetModuleHandleExW(0, L"XR_APILAYER_XRFrameBridge_diagnostic.dll", &mod)) {
    const auto poll = reinterpret_cast<HelmetPoll>(GetProcAddress(mod, "OFXR_HelmetControlV2"));
    flags = HelmetPollOnce(poll, seen, reset);
    FreeLibrary(mod);
  }
  if ((flags & kDiag) && !PrepareSamples()) flags &= ~kDiag;
  if ((flags & kArmed) && flags != g_helmetFlags.load()) {
    const unsigned mode = (flags & kOmit) ? 5 : (flags & kUnlocked) ? 4 : (flags & kWhole) ? 3 : (flags & kRelative) ? 2 : 1;
    Log("helmet comparison mode=%u flags=%u", mode, flags);
  }
  g_helmetFlags.store(flags);
}
