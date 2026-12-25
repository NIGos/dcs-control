// DCS Control: frame contract v1 (fable audit 2026-12-07, ED-WISHLIST.md section D), the shared-memory side of the
// engine module's frame contract (contract_frame.h writes it; a reader such as OFXR copies this header verbatim as
// xrfg/dcsvr_frame_contract.h). It publishes, per rendered DCS frame, what Eagle Dynamics would give as a runtime
// contract, built from what the engine module already infers, with self-checks:
//   - the frame's views, begin / end, with a type (periphery L/R, focus L/R, stereo L/R, shadow cascade N, flat
//     shadow, sensor / other) and, for the HMD views, the camera DCS culled them with;
//   - the passes by a stable pass id (G-buffer, cascades, flat shadow, terrain, forward, transparent, HUD overlay
//     pre-tone-map, tone map, post, DLSS, LDR overlay, copy to HMD, lights buffers), first begin / last end;
//   - the content time (when DCS sampled the frame: its own xrLocateViews call, poseQpc; DCS's model time) and the
//     display time DCS ends the frame with (XrFrameEndInfo::displayTime: the predictedDisplayTime its xrWaitFrame
//     returned, which DCS passes through);
//   - the HUD range: each HMD view's OverlayHDRPass (cockpit HUD / HMCS symbology, pre-tone-map, R89) and
//     OverlayLDRPass (indicators drawn after post effects);
//   - load / mission change / scene reset events, as a scene generation.
//
//   Local\DcsVrFrameContract_v1   written by the engine module per frame while [Contract] Enable=1 AND a reader's
//                                 heartbeat is fresh (<= 2 s); otherwise only the header (flags::idle) once a second.
//
// Times. QPC values are QueryPerformanceCounter ticks (header.qpcFrequency). Offsets inside a frame ("Us") are
// microseconds from that frame's beginQpc (the first top-level render pass), measured on the render thread's TSC;
// 0xffffffff = not seen. displayTime is an XrTime (ns on the runtime's clock): a different epoch from QPC, so only
// its differences mean anything next to QPC values.
//
// Which frame. A reader pairs a frame by its display time: find_frame(header, displayTime) (the newest frame with
// frame_flags::display_time and that displayTime), as with the cockpit mask's slots.
//
// Identity of the HMD views. The ordinal of the view's CopyToHMDPass in the frame (DCS renders periphery L, periphery
// R, focus L, focus R, each ending with CopyToHMDPass; the rule fixation_depth.h / periph_lod.h / cockpit_mask.h use),
// checked against DCS's own per-view depth target where it is seen (review 3's B1 rule, terrain_items.h ViewMap: a
// texture -> view map learnt from a clean four-view frame). Where both are known and differ, the depth identity wins
// and SelfCheck::depthIdMismatch counts it (view_source::depth set, view_source::ordinal clear).
//
// Seqlock and reader heartbeat as the cockpit mask's blocks (R67 rules): the writer copies bytes 8 .. 8183 under the
// seqlock; readerHeartbeatQpc (offset 8184, the last 8 bytes) is the one field the reader writes (>= once a second).
//
// Versions. version changes only on an incompatible layout change. revision grows with additive changes; a reader
// accepts any revision >= the one it was written for.
//   revision 1  the block as first written.
//   revision 2  Frame::rawModelTime (the eight bytes that were Frame::reserved, always 0 in revision 1), valid only
//               where frame_flags::raw_model_time is set; header_flags::raw_model_time says the writer fills it. DCS's
//               raw model time: the sample of the world clock its per-frame function takes first (World.dll
//               wTime::GetModelTimeRaw), read from Visualizer's own stored sample or by calling the export
//               (native/dcsqvcull/src/raw_model_time.h). No other field moved. A revision 1 reader ignores it; a
//               revision 2 reader on a revision 1 block finds the flag clear and the field 0.
//
// Self-contained: <atomic>, <cstddef>, <cstdint>, <cstring>. #pragma pack(8), little-endian. The name takes the
// optional suffix of the environment variable DCSVR_PERCEPTION_SHM_SUFFIX (as the other blocks; tests use it).
#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace dcsvr_frame_contract {

constexpr const wchar_t* block_name = L"Local\\DcsVrFrameContract_v1";
constexpr const char* name_suffix_variable = "DCSVR_PERCEPTION_SHM_SUFFIX";
constexpr std::uint32_t block_magic = 0x54434644u;  // "DFCT"
constexpr std::uint32_t block_version = 1;
constexpr std::uint32_t contract_revision = 2;
constexpr std::uint32_t block_size = 8192;
constexpr int frame_count = 4;     // ring of the newest frames
constexpr int max_views = 16;      // per frame
constexpr int max_cameras = 4;     // HMD cameras per frame (collect order: periphery L, periphery R, focus L, focus R)
constexpr int pass_ids = 16;
constexpr int event_count = 8;     // ring of the newest events
constexpr std::uint32_t no_us = 0xffffffffu;
constexpr std::int64_t reader_heartbeat_period_ms = 1000;
constexpr std::int64_t reader_heartbeat_timeout_ms = 2000;

// The type of a view.
namespace view_type {
constexpr std::uint8_t unknown = 0;
constexpr std::uint8_t periphery_left = 1;
constexpr std::uint8_t periphery_right = 2;
constexpr std::uint8_t focus_left = 3;
constexpr std::uint8_t focus_right = 4;
constexpr std::uint8_t stereo_left = 5;    // an HMD view of a frame with two HMD views (no quad views)
constexpr std::uint8_t stereo_right = 6;
constexpr std::uint8_t shadow_cascade = 7; // index = the cascade (CascadeShadowPassData +0x60)
constexpr std::uint8_t shadow_flat = 8;
constexpr std::uint8_t sensor = 9;         // a render view without CopyToHMDPass (MFD / TGP / mirror; DCS's "other")
constexpr std::uint8_t hmd_extra = 10;     // an HMD view past the expected count (ordinal >= 4)
}  // namespace view_type

// Stable pass ids (what DCS's render graph would name; built from the RTTI and inline names, contract_frame.h).
namespace pass_id {
constexpr std::uint8_t other = 0;
constexpr std::uint8_t gbuffer = 1;
constexpr std::uint8_t shadow_cascade = 2;
constexpr std::uint8_t shadow_flat = 3;
constexpr std::uint8_t terrain = 4;        // culling modules, height map, terrain shadow, generators
constexpr std::uint8_t forward = 5;        // lighting, SSAO / SSLR, sky, sea, water, reflections, clouds
constexpr std::uint8_t transparent = 6;
constexpr std::uint8_t overlay_hdr = 7;    // OverlayHDRPass: cockpit HUD / HMCS symbology before the tone map (R89)
constexpr std::uint8_t tonemap = 8;
constexpr std::uint8_t post = 9;           // resolve, glare, bloom, aux colour, FXAA, ...
constexpr std::uint8_t dlss = 10;
constexpr std::uint8_t overlay_ldr = 11;   // OverlayLDRPass / GUI: indicators after post effects
constexpr std::uint8_t copy_to_hmd = 12;   // the HMD view's end
constexpr std::uint8_t lights_buffers = 13;// the start of a view's culling chain
constexpr std::uint8_t count = 14;
}  // namespace pass_id

namespace view_source {
constexpr std::uint8_t ordinal = 1;   // the CopyToHMDPass ordinal (or the cascade index)
constexpr std::uint8_t depth = 2;     // DCS's per-view depth target, looked up in the learnt map
constexpr std::uint8_t collect = 4;   // the frame's collect classified that many HMD views (cameras valid)
}  // namespace view_source

namespace view_flags {
constexpr std::uint8_t closed = 1;        // its end was seen (CopyToHMDPass end, the next view's start, the frame end)
constexpr std::uint8_t depth_seen = 2;    // a G-buffer depth target was seen in it
constexpr std::uint8_t gbuffer = 4;       // it ran a G-buffer pass
constexpr std::uint8_t hud = 8;           // it ran OverlayHDRPass
}  // namespace view_flags

namespace frame_flags {
constexpr std::uint32_t complete = 1u;        // the frame ended (xrEndFrame or the next frame's start)
constexpr std::uint32_t xr_end = 2u;          // ended by DCS's xrEndFrame (displayTime read)
constexpr std::uint32_t display_time = 4u;    // displayTime is DCS's XrFrameEndInfo::displayTime (pairable)
constexpr std::uint32_t pose = 8u;            // poseQpc / poseReturnQpc: DCS's xrLocateViews call for this frame
constexpr std::uint32_t pose_ambiguous = 16u; // more than one call had this displayTime (locateCalls)
constexpr std::uint32_t sim = 32u;            // simTime read at that call (DCS's model time, World.dll)
constexpr std::uint32_t sim_at_begin = 64u;   // simAtBegin read at the frame's first pass
constexpr std::uint32_t scene_event = 128u;   // an event (load, mission change, scene cut) since the previous frame
constexpr std::uint32_t view_count_bad = 256u;// HMD views != what the collect classified (self-check)
constexpr std::uint32_t depth_learnt = 512u;  // the depth target map was learnt (views carry view_source::depth)
constexpr std::uint32_t raw_model_time = 1024u; // rawModelTime is DCS's raw model time at the frame's first pass (revision 2)
}  // namespace frame_flags

// contentQpc's source.
namespace content_source {
constexpr std::uint32_t none = 0;
constexpr std::uint32_t pose = 1;   // poseQpc: DCS's own xrLocateViews entry for this frame (R74a; the head-pose clock)
constexpr std::uint32_t begin = 2;  // beginQpc: the first top-level pass (no pose record paired)
}  // namespace content_source

namespace event_kind {
constexpr std::uint32_t none = 0;
constexpr std::uint32_t simulation_stopped = 1;  // the Lua hook's onSimulationStop (mission end)
constexpr std::uint32_t mission_load_begin = 2;  // onMissionLoadBegin
constexpr std::uint32_t slot_changed = 3;        // the local player changed slot
constexpr std::uint32_t scene_cut_gap = 4;       // no quad frame for > 1 s (load, render-graph rebuild); scene_cut.h
constexpr std::uint32_t scene_cut_jump = 5;      // the camera jumped or turned (F1 / F2 / F10, respawn); scene_cut.h
constexpr std::uint32_t render_thread = 6;       // a new render thread (a mission reload)
constexpr std::uint32_t started = 7;             // the contract started (arg 1) or stopped (arg 0)
}  // namespace event_kind

#pragma pack(push, 8)
struct View {                    // 24 bytes
    std::uint8_t type;           // view_type
    std::uint8_t index;          // HMD ordinal (0..), cascade index, or the sensor view's number in the frame
    std::uint8_t source;         // view_source
    std::uint8_t flags;          // view_flags
    std::uint16_t passes;        // top-level passes inside the view
    std::uint16_t depthWidth;    // the G-buffer depth target's width (0 not seen)
    std::uint32_t beginUs;       // from the frame's beginQpc
    std::uint32_t endUs;         // no_us while open
    std::int32_t camera;         // index into Frame::camera (HMD views with a collect camera), -1 none
    std::uint32_t reserved;
};

struct Pass {                    // 16 bytes, per pass id
    std::uint16_t count;         // top-level passes of this id in the frame
    std::uint16_t nested;        // nested passes of this id
    std::uint32_t firstBeginUs;  // no_us: none
    std::uint32_t lastEndUs;
    std::uint32_t topUs;         // the top-level passes' summed inclusive render-thread time
};

struct Camera {                  // 160 bytes: what DCS culled the HMD view with (its ClippingVolume), DCS world axes
    double apex[3];              // camera position (metres, world)
    float forward[3];            // unit view axis
    float corners[4][3];         // image-plane rectangle at distance 1 along forward, relative to apex, winding order
    float viewProj[16];          // the collection's view-projection (osg::Matrixf, camera-relative; scene_layout.h)
    std::uint32_t role;          // 1 periphery, 2 focus
    std::int32_t partner;        // periphery: index of its focus camera here; -1 none
    std::uint32_t reserved;
};

struct Hud {                     // 16 bytes, per HMD view ordinal
    std::uint32_t hdrBeginUs, hdrEndUs;  // OverlayHDRPass (pre-tone-map HUD / HMCS); no_us none
    std::uint32_t ldrBeginUs, ldrEndUs;  // OverlayLDRPass
};

struct Frame {                   // 1472 bytes
    std::uint64_t seq;           // the contract's frame number (1..); 0 never written
    std::uint64_t engineFrame;   // the engine module's frame counter (perfgov frames)
    std::uint64_t quadFrame;     // its quad-view collect counter (0 without quad views)
    std::int64_t beginQpc;       // the frame's first top-level pass
    std::int64_t endQpc;         // DCS's xrEndFrame entry (frame_flags::xr_end), else the next frame's begin
    std::int64_t displayTime;    // XrFrameEndInfo::displayTime (frame_flags::display_time)
    std::int64_t contentQpc;     // the content time (content_source)
    std::int64_t poseQpc;        // DCS's xrLocateViews entry for this displayTime (frame_flags::pose)
    std::int64_t poseReturnQpc;
    double simTime;              // DCS model time (s) at that call (frame_flags::sim)
    double simAtBegin;           // DCS model time (s) at the first top-level pass (frame_flags::sim_at_begin)
    std::uint32_t flags;         // frame_flags
    std::uint32_t sceneGeneration;  // the header's sceneGeneration when the frame began
    std::uint32_t contentSource; // content_source
    std::uint32_t locateCalls;   // DCS's xrLocateViews calls with this displayTime
    std::uint16_t viewCount;     // views[] used
    std::uint16_t hmdViews;      // CopyToHMDPass ends in the frame
    std::uint16_t collectHmd;    // HMD views the frame's collect classified (cameras)
    std::uint16_t collectPairs;  // periphery / focus pairs it found
    std::uint32_t passCount;     // top-level passes
    std::uint32_t unknownPasses; // top-level passes of pass_id::other
    double rawModelTime;         // DCS's raw model time (s) at the first pass (frame_flags::raw_model_time; revision 2; 0 before)
    View view[max_views];
    Pass pass[pass_ids];
    Camera camera[max_cameras];
    Hud hud[4];
};

struct Event {                   // 24 bytes
    std::uint32_t kind;          // event_kind
    std::uint32_t arg;           // scene_cut: the cut count; started: 1 / 0
    std::uint64_t frameSeq;      // the contract frame open (or next) when it came
    std::int64_t qpc;
};

struct SelfCheck {               // 128 bytes, cumulative since the contract started
    std::uint64_t frames;
    std::uint64_t unknownPasses;     // top-level passes of pass_id::other
    std::uint64_t unknownViews;      // views of view_type::unknown / hmd_extra
    std::uint64_t viewCountBad;      // frames whose HMD views != the collect's (no event in the frame)
    std::uint64_t depthIdMismatch;   // HMD views whose ordinal and depth identity differ
    std::uint64_t contentMissing;    // frames with content_source::begin (no pose record)
    std::uint64_t contentBackwards;  // contentQpc not after the previous frame's (no event between)
    std::uint64_t simBackwards;      // simTime before the previous frame's (no event between)
    std::uint64_t latencyOutliers;   // |d(display - content)| > 50 ms between two frames (no event between)
    std::uint64_t framesNoXrEnd;     // frames ended by the next frame's start (no xrEndFrame seen)
    std::uint64_t reserved[6];
};

struct Header {                  // 8192 bytes
    std::uint64_t seq;           // seqlock: even = stable
    std::uint32_t magic;         // block_magic
    std::uint32_t version;       // block_version
    std::uint32_t structSize;    // sizeof(Header)
    std::uint32_t flags;         // header_flags
    std::uint32_t revision;      // contract_revision of the writer
    std::uint32_t ownerPid;      // DCS
    std::int64_t qpcFrequency;
    std::int64_t heartbeatQpc;   // the last write
    std::uint64_t newestSeq;     // the newest frame written (0 none)
    std::uint32_t newestSlot;
    std::uint32_t frameCount;    // frame_count
    std::uint32_t sceneGeneration;  // +1 per event
    std::uint32_t eventCount;    // events ever (the ring holds the newest event_count)
    SelfCheck check;
    Event event[event_count];
    std::uint8_t reserved0[120];
    Frame frame[frame_count];
    std::uint8_t reserved1[block_size - 512 - frame_count * sizeof(Frame) - 8];
    std::uint64_t readerHeartbeatQpc;  // written by the READER only, outside the seqlock; 0 = no reader
};
#pragma pack(pop)

static_assert(sizeof(View) == 24 && sizeof(Pass) == 16 && sizeof(Camera) == 160 && sizeof(Hud) == 16, "records");
static_assert(sizeof(Frame) == 1472 && offsetof(Frame, displayTime) == 40 && offsetof(Frame, contentQpc) == 48 &&
                  offsetof(Frame, simTime) == 72 && offsetof(Frame, flags) == 88 && offsetof(Frame, viewCount) == 104 &&
                  offsetof(Frame, rawModelTime) == 120 &&
                  offsetof(Frame, view) == 128 && offsetof(Frame, pass) == 512 && offsetof(Frame, camera) == 768 &&
                  offsetof(Frame, hud) == 1408,
              "Frame layout");
static_assert(sizeof(Event) == 24 && sizeof(SelfCheck) == 128, "Event / SelfCheck");
static_assert(offsetof(Header, qpcFrequency) == 32 && offsetof(Header, newestSeq) == 48 &&
                  offsetof(Header, sceneGeneration) == 64 && offsetof(Header, check) == 72 &&
                  offsetof(Header, event) == 200 && offsetof(Header, frame) == 512 &&
                  offsetof(Header, readerHeartbeatQpc) == block_size - 8 && sizeof(Header) == block_size,
              "Header layout");

namespace header_flags {
constexpr std::uint32_t active = 1u;            // the contract runs ([Contract] Enable=1)
constexpr std::uint32_t reader_heartbeat = 2u;  // the writer honours readerHeartbeatQpc
constexpr std::uint32_t idle = 4u;              // no fresh heartbeat: no new frames
constexpr std::uint32_t content_time = 8u;      // DCS's xrLocateViews is observed (pose records can pair)
constexpr std::uint32_t xr_end = 16u;           // DCS's xrEndFrame is observed (display times)
constexpr std::uint32_t depth_identity = 32u;   // depth targets are reported (Depth boost's G-buffer capture)
constexpr std::uint32_t raw_model_time = 64u;   // the writer fills Frame::rawModelTime (revision 2; per frame: frame_flags::raw_model_time)
}  // namespace header_flags

// ---- Seqlock (the cockpit mask's protocol; copies bytes 8 .. 8183, never the reader's field) ------------------------
static_assert(sizeof(std::atomic<std::uint64_t>) == 8 && std::atomic<std::uint64_t>::is_always_lock_free, "seq");

inline std::atomic<std::uint64_t>& seq_of(Header* h) { return *reinterpret_cast<std::atomic<std::uint64_t>*>(&h->seq); }

inline void seqlock_write(Header* block, const Header& value) {
    auto& seq = seq_of(block);
    const std::uint64_t start = seq.load(std::memory_order_relaxed) | 1u;
    seq.store(start, std::memory_order_relaxed);
    std::atomic_thread_fence(std::memory_order_release);
    constexpr std::size_t offset = sizeof(std::uint64_t);
    constexpr std::size_t end = offsetof(Header, readerHeartbeatQpc);
    std::memcpy(reinterpret_cast<unsigned char*>(block) + offset, reinterpret_cast<const unsigned char*>(&value) + offset,
                end - offset);
    std::atomic_thread_fence(std::memory_order_release);
    seq.store(start + 1, std::memory_order_release);
}

inline bool seqlock_read(const Header* block, Header& out, int attempts = 4) {
    auto& seq = seq_of(const_cast<Header*>(block));
    for (int i = 0; i < attempts; ++i) {
        const std::uint64_t before = seq.load(std::memory_order_acquire);
        if (before == 0) return false;
        if (before & 1u) continue;
        std::memcpy(&out, block, sizeof(Header));
        std::atomic_thread_fence(std::memory_order_acquire);
        if (seq.load(std::memory_order_relaxed) == before) {
            out.seq = before;
            return true;
        }
    }
    return false;
}

// ---- Reader heartbeat (outside the seqlock) ------------------------------------------------------------------------
inline std::atomic<std::uint64_t>& reader_heartbeat_of(Header* h) {
    return *reinterpret_cast<std::atomic<std::uint64_t>*>(&h->readerHeartbeatQpc);
}
inline void reader_heartbeat(Header* h, std::int64_t nowQpc) {
    reader_heartbeat_of(h).store(static_cast<std::uint64_t>(nowQpc), std::memory_order_release);
}
inline bool reader_alive(const Header* h, std::int64_t nowQpc, std::int64_t qpcFrequency,
                         std::int64_t maxAgeMs = reader_heartbeat_timeout_ms) {
    const std::uint64_t hb = reader_heartbeat_of(const_cast<Header*>(h)).load(std::memory_order_acquire);
    if (hb == 0 || qpcFrequency <= 0 || nowQpc <= 0) return false;
    const std::int64_t limit = qpcFrequency / 1000 * maxAgeMs + qpcFrequency % 1000 * maxAgeMs / 1000;
    const std::int64_t age = nowQpc - static_cast<std::int64_t>(hb);
    return age <= limit && -age <= limit;
}

// ---- Reader helpers (pure) -----------------------------------------------------------------------------------------

// The header describes a running contract of process `pid`.
inline bool header_usable(const Header& h, std::uint32_t pid) {
    return h.magic == block_magic && h.version == block_version && h.structSize >= sizeof(Header) &&
           (h.flags & header_flags::active) && h.frameCount == frame_count && h.ownerPid == pid;
}

// The newest complete frame DCS ended with `displayTime`, or -1.
inline int find_frame(const Header& h, std::int64_t displayTime) {
    if (displayTime == 0) return -1;
    int best = -1;
    for (int i = 0; i < frame_count; ++i) {
        const Frame& f = h.frame[i];
        const std::uint32_t need = frame_flags::complete | frame_flags::display_time;
        if (f.seq == 0 || (f.flags & need) != need || f.displayTime != displayTime) continue;
        if (best < 0 || f.seq > h.frame[best].seq) best = i;
    }
    return best;
}

// The frame's content time in nanoseconds on the steady clock of QPC (as std::chrono::steady_clock on Windows), or 0.
inline std::int64_t content_ns(const Header& h, const Frame& f) {
    if (h.qpcFrequency <= 0 || f.contentQpc <= 0) return 0;
    const std::int64_t q = f.contentQpc, fr = h.qpcFrequency;
    return q / fr * 1000000000LL + q % fr * 1000000000LL / fr;
}

// The scene generation changed between two frames of the same block (a load, a mission change, a scene cut).
inline bool scene_changed(const Frame& before, const Frame& after) {
    return before.sceneGeneration != after.sceneGeneration;
}

}  // namespace dcsvr_frame_contract
