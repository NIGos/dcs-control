// DCS Control: Local\DcsVrEdgeLead_v1, the turn OFXR gave the views of a display time ("Fast head-turn compensation", docs/EDGE_LEAD.md).
// Standalone contract header: the standard library, and <windows.h> before it for Mapping.
//
// OFXR answers xrLocateViews and xrLocateSpace with a head turned ahead. DCS draws and submits that turned view, so whoever
// only wants to know what DCS draws needs nothing from here. This block is for the readers that need the head as the runtime
// gave it: whoever compares or filters a gaze from frame to frame, and whoever takes a gaze that did not come through
// OFXR (Pimax's PVR client, xrGetEyeGazesFB).
//
//   A gaze goes to the world through the head the runtime gave, and to pixels through the view DCS draws.
//
// What OFXR turns, for one display time always by the same turn, whoever asks and in whatever space:
//   views located in a space that is not VIEW        orientation only, drawn = given * eyeTurn[eye]; the places bit for bit
//   VIEW located in a space that is not VIEW         orientation only, drawn = given * turn
//   anything else located in VIEW (an eye tracker's  position and orientation, seen from the turned head: inverse(turn)
//     gaze, a controller, the world)                   applied from the left
// VIEW in VIEW and views located in VIEW stay as they are, and so does a display time that is not ahead of now. A VIEW space
// with an offset of its own turns about the head, as anything fixed to it.
//
// Writer: OFXR only (one writer, under its own lock), in DCS's process. It writes an entry for each display time it turned,
// complete before the first call for that time returns and never changed afterwards.
// Readers: Quad Views and the pupil shift layer. A reader looks a time up after its own locate call for it. No block or no
// entry (find() is false): the views are the runtime's, and nothing may be touched. `mode` is not asked for that: frames
// located before the option was switched off were still drawn turned.
//
// Either side may create the mapping first (all zero then). Until the option turns the first view writeCount is 0, and
// find() ends after that one load. Little-endian, #pragma pack(8). The name takes the suffix from
// DCSVR_PERCEPTION_SHM_SUFFIX (tests only; empty in DCS).
#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace dcsvr_edge_lead {

constexpr const wchar_t* block_name = L"Local\\DcsVrEdgeLead_v1";
constexpr std::uint32_t magic_value = 0x44454C45u;  // "ELED" in memory
constexpr std::uint32_t version_value = 1u;         // a reader takes no other
constexpr std::uint32_t ring_size = 16u;

#pragma pack(push, 8)
struct Entry {
    std::uint64_t seq;         // odd while the writer is in it, 0: never written
    std::int64_t displayTime;  // XrTime, as the caller asked for it
    std::uint32_t reserved;    // 0
    float degrees;             // how far the head was turned
    float turn[4];             // of the head, x y z w, in its own axes: drawn = given * turn
    float eyeTurn[2][4];       // of the left and the right eye's views, in the eye's own axes: drawn = given * eyeTurn
    float leadMs;              // how far ahead the forecast looked
    float speedDegS;           // how fast the head turned
};

struct Block {
    std::uint32_t magic;             // magic_value
    std::uint32_t version;           // version_value
    std::uint32_t size;              // sizeof(Block)
    std::uint32_t ringSize;          // ring_size
    std::uint32_t writerPid;         // GetCurrentProcessId() of the writer
    std::uint32_t mode;              // modes below: what the option is now
    std::uint64_t writeCount;        // entries so far; the newest is at (writeCount - 1) % ring_size
    std::uint32_t reserved[8];       // 0
    Entry entries[ring_size];
};
#pragma pack(pop)

namespace modes {
constexpr std::uint32_t off = 0u, on = 1u, only_log = 2u;  // [ofxr] edge_lead; only_log turns nothing and writes no entry
}  // namespace modes

static_assert(offsetof(Entry, displayTime) == 8 && offsetof(Entry, reserved) == 16 && offsetof(Entry, degrees) == 20 &&
              offsetof(Entry, turn) == 24 && offsetof(Entry, eyeTurn) == 40 && offsetof(Entry, leadMs) == 72 &&
              offsetof(Entry, speedDegS) == 76 && sizeof(Entry) == 80, "Entry layout");
static_assert(offsetof(Block, size) == 8 && offsetof(Block, ringSize) == 12 && offsetof(Block, writerPid) == 16 &&
              offsetof(Block, mode) == 20 && offsetof(Block, writeCount) == 24 && offsetof(Block, reserved) == 32 &&
              offsetof(Block, entries) == 64 && sizeof(Block) == 1344, "Block layout");
static_assert(sizeof(std::atomic<std::uint64_t>) == 8 && std::atomic<std::uint64_t>::is_always_lock_free, "seq");

namespace detail {
inline std::atomic<std::uint64_t>& word(const std::uint64_t& at) noexcept {
    return *reinterpret_cast<std::atomic<std::uint64_t>*>(const_cast<std::uint64_t*>(&at));
}
inline std::atomic<std::uint32_t>& word(const std::uint32_t& at) noexcept {
    return *reinterpret_cast<std::atomic<std::uint32_t>*>(const_cast<std::uint32_t*>(&at));
}
inline void multiply(const float a[4], const float b[4], float out[4]) noexcept {
    const float r[4] = {a[3] * b[0] + a[0] * b[3] + a[1] * b[2] - a[2] * b[1], a[3] * b[1] - a[0] * b[2] + a[1] * b[3] + a[2] * b[0],
                        a[3] * b[2] + a[0] * b[1] - a[1] * b[0] + a[2] * b[3], a[3] * b[3] - a[0] * b[0] - a[1] * b[1] - a[2] * b[2]};
    std::memcpy(out, r, sizeof r);
}
inline void inverse(const float q[4], float out[4]) noexcept { out[0] = -q[0]; out[1] = -q[1]; out[2] = -q[2]; out[3] = q[3]; }
inline void rotate(const float q[4], float v[3]) noexcept {
    const float p[4] = {v[0], v[1], v[2], 0.0f};
    float back[4], r[4];
    inverse(q, back);
    multiply(q, p, r);
    multiply(r, back, r);
    std::memcpy(v, r, 3 * sizeof(float));
}
}  // namespace detail

// ---- Reader -----------------------------------------------------------------------------------------------------------

// Whether the views of this display time were turned; then `out` says by how much. False: touch nothing.
inline bool find(const Block* block, std::int64_t displayTime, Entry& out) noexcept {
    if (block == nullptr || displayTime == 0) return false;
    const std::uint64_t count = detail::word(block->writeCount).load(std::memory_order_acquire);
    if (count == 0 || block->magic != magic_value || block->version != version_value || block->size != sizeof(Block)) return false;
    for (std::uint64_t back = 1; back <= ring_size && back <= count; ++back) {
        const Entry& e = block->entries[(count - back) % ring_size];
        const std::uint64_t before = detail::word(e.seq).load(std::memory_order_acquire);
        if (before == 0 || (before & 1u)) continue;  // being written: a newer time than any a caller already holds
        std::memcpy(&out, &e, sizeof out);
        std::atomic_thread_fence(std::memory_order_acquire);
        if (detail::word(e.seq).load(std::memory_order_relaxed) == before && out.displayTime == displayTime) return true;
    }
    return false;
}
inline std::uint32_t mode(const Block* block) noexcept {
    return block != nullptr && block->magic == magic_value && block->version == version_value
        ? detail::word(block->mode).load(std::memory_order_relaxed) : modes::off;
}

// With the entry find() gave, in place, x y z w as in XrQuaternionf. eye: 0 left, 1 right (a quad view's index % 2).
inline void view_to_given(const Entry& e, std::uint32_t eye, float orientation[4]) noexcept {
    float back[4];
    detail::inverse(e.eyeTurn[eye & 1u], back);
    detail::multiply(orientation, back, orientation);
}
inline void head_to_given(const Entry& e, float orientation[4]) noexcept {
    float back[4];
    detail::inverse(e.turn, back);
    detail::multiply(orientation, back, orientation);
}
// A direction or a place in the head's axes, from the head the runtime gave to the one DCS draws with, and back.
inline void in_head_to_drawn(const Entry& e, float v[3]) noexcept {
    float back[4];
    detail::inverse(e.turn, back);
    detail::rotate(back, v);
}
inline void in_head_to_given(const Entry& e, float v[3]) noexcept { detail::rotate(e.turn, v); }
// The same for a direction in one eye's axes.
inline void in_eye_to_drawn(const Entry& e, std::uint32_t eye, float v[3]) noexcept {
    float back[4];
    detail::inverse(e.eyeTurn[eye & 1u], back);
    detail::rotate(back, v);
}
inline void in_eye_to_given(const Entry& e, std::uint32_t eye, float v[3]) noexcept { detail::rotate(e.eyeTurn[eye & 1u], v); }

// ---- Writer (OFXR) ---------------------------------------------------------------------------------------------------

inline void set_mode(Block* block, std::uint32_t mode) noexcept { detail::word(block->mode).store(mode, std::memory_order_relaxed); }

// The entry of a new display time that was turned. value.seq is not looked at.
inline void publish(Block* block, const Entry& value) noexcept {
    const std::uint64_t count = block->writeCount;
    Entry& e = block->entries[count % ring_size];
    auto& seq = detail::word(e.seq);
    const std::uint64_t start = seq.load(std::memory_order_relaxed) | 1u;
    seq.store(start, std::memory_order_relaxed);
    std::atomic_thread_fence(std::memory_order_release);
    constexpr std::size_t offset = sizeof(std::uint64_t);
    std::memcpy(reinterpret_cast<unsigned char*>(&e) + offset, reinterpret_cast<const unsigned char*>(&value) + offset, sizeof(Entry) - offset);
    seq.store(start + 1, std::memory_order_release);
    detail::word(block->writeCount).store(count + 1, std::memory_order_release);
}

// Once per session, before the first publish(): an empty ring (a new session may use display times again).
inline void start_session(Block* block, std::uint32_t pid, std::uint32_t mode) noexcept {
    detail::word(block->writeCount).store(0, std::memory_order_release);
    for (Entry& e : block->entries) {
        const std::uint64_t next = (detail::word(e.seq).load(std::memory_order_relaxed) | 1u) + 1;
        e.displayTime = 0;
        detail::word(e.seq).store(next, std::memory_order_release);
    }
    block->magic = magic_value;
    block->version = version_value;
    block->size = sizeof(Block);
    block->ringSize = ring_size;
    block->writerPid = pid;
    set_mode(block, mode);
}

#ifdef _WINDOWS_
// The named mapping, created if it does not exist yet. Open it once when the layer starts, not per frame.
class Mapping {
public:
    Mapping() = default;
    Mapping(const Mapping&) = delete;
    Mapping& operator=(const Mapping&) = delete;
    ~Mapping() { close(); }
    bool open(const wchar_t* suffix = nullptr) noexcept {
        if (view_ != nullptr) return true;
        wchar_t name[160]{};
        std::size_t n = 0;
        for (const wchar_t* from = block_name; *from != 0; ++from) name[n++] = *from;
        for (; suffix != nullptr && *suffix != 0 && n + 1 < sizeof(name) / sizeof(name[0]); ++suffix) name[n++] = *suffix;
        handle_ = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, static_cast<DWORD>(sizeof(Block)), name);
        if (handle_ == nullptr) return false;
        view_ = static_cast<Block*>(MapViewOfFile(handle_, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(Block)));
        if (view_ == nullptr) close();
        return view_ != nullptr;
    }
    void close() noexcept {
        if (view_ != nullptr) UnmapViewOfFile(view_);
        if (handle_ != nullptr) CloseHandle(handle_);
        view_ = nullptr;
        handle_ = nullptr;
    }
    [[nodiscard]] Block* get() const noexcept { return view_; }

private:
    HANDLE handle_{};
    Block* view_{};
};
#endif

}  // namespace dcsvr_edge_lead
