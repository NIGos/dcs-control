// DCS Control (0190): the frame contract's reader (xrfg/frame_contract_reader.hpp): the window's statistics, tags
// between frames of one scene and across a scene change, and the block round trip (a writer as the engine module's:
// idle without the reader's heartbeat, frames once it is fresh, found by display time).
#include "xrfg/frame_contract_reader.hpp"

#include <cmath>
#include <cstdint>
#include <iostream>
#include <stdexcept>
#include <string>

namespace {

namespace dfc = ::dcsvr_frame_contract;
using xrfg::frame_contract::Reader;
using xrfg::frame_contract::Tag;
using xrfg::frame_contract::Window;

void require(bool pass, const std::string& message) {
    if (!pass) {
        throw std::runtime_error(message);
    }
}

void window_statistics() {
    Window w;
    for (double x : {0.5, -0.5, 1.5, -1.5}) {
        w.add(x);
    }
    w.add(80.0);
    require(w.judder_ms.size() == 4 && w.outliers == 1, "window: outliers over 50 ms kept apart");
    require(std::fabs(w.sd() - std::sqrt(5.0 / 3.0)) < 1e-12, "window: sd");
    require(w.p95_abs() == 1.5, "window: p95 of the absolute values");
    require(Window{}.sd() == 0 && Window{}.p95_abs() == 0, "window: empty");
}

void tags() {
    Reader r;
    Tag a{};
    a.display_time = 1'000'000'000;
    a.content_ns = 500'000'000;
    a.scene_generation = 3;
    a.content_source = dfc::content_source::pose;
    r.note(a);
    Tag b = a;
    b.display_time += 11'111'111;
    b.content_ns += 10'611'111;  // 0.5 ms shorter content step
    r.note(b);
    Tag c = b;
    c.display_time += 11'111'111;
    c.content_ns += 11'111'111;
    c.scene_generation = 4;  // a scene change: not compared
    r.note(c);
    Tag got{};
    require(r.tag(b.display_time, got) && got.content_ns == b.content_ns && got.scene_generation == 3,
            "tags: a frame's tag found by its display time");
    require(!r.tag(12345, got), "tags: an unknown display time has none");
}

void tags_window() {
    // The same three tags, the window read through on_end_frame after a second (no block: only frames counted).
    Reader r;
    Tag a{};
    a.display_time = 1'000'000'000;
    a.content_ns = 500'000'000;
    a.scene_generation = 3;
    a.content_source = dfc::content_source::pose;
    r.note(a);
    Tag b = a;
    b.display_time += 11'111'111;
    b.content_ns += 10'611'111;
    r.note(b);
    Tag c = b;
    c.display_time += 11'111'111;
    c.scene_generation = 4;
    r.note(c);
    Window w;
    r.on_end_frame(0, w);  // starts the window
    Sleep(1050);
    require(r.on_end_frame(0, w), "window: closed after a second");
    require(w.tagged == 3 && w.pose == 3 && w.scene_changes == 1 && w.judder_ms.size() == 1 &&
                std::fabs(w.judder_ms[0] - 0.5) < 1e-9 && w.frames == 2,
            "window: d(display) - d(content) between frames of one scene; a scene change counted, not compared");
}

// DCS Control (0215): an application frame the contract does not tag ends the run: the next tagged frame is not
// compared with the one before the gap (its display step spans the untagged frame).
void untagged_frame_breaks_run() {
    Reader r;
    Window w;
    r.on_end_frame(0, w);  // starts the window (untagged)
    Tag a{};
    a.display_time = 1'000'000'000;
    a.content_ns = 500'000'000;
    a.scene_generation = 3;
    a.content_source = dfc::content_source::pose;
    r.note(a);
    r.on_end_frame(1'011'111'111, w);  // no block: this frame is not tagged
    Tag b = a;
    b.display_time += 2 * 11'111'111;
    b.content_ns += 11'111'111;  // one content step for two display steps: 11.1 ms of judder if compared
    r.note(b);
    Tag c = b;
    c.display_time += 11'111'111;
    c.content_ns += 10'611'111;
    r.note(c);
    Sleep(1050);
    require(r.on_end_frame(0, w), "untagged: window closed after a second");
    require(w.tagged == 3 && w.judder_ms.size() == 1 && std::fabs(w.judder_ms[0] - 0.5) < 1e-9 && w.outliers == 0,
            "untagged: the step across an untagged frame is not compared (" + std::to_string(w.judder_ms.size()) +
                " compared)");
}

// DCS Control (0215): a pose content time and a begin one are not compared (different clocks of the frame).
void content_sources_not_mixed() {
    Reader r;
    Tag a{};
    a.display_time = 1'000'000'000;
    a.content_ns = 500'000'000;
    a.scene_generation = 3;
    a.content_source = dfc::content_source::pose;
    r.note(a);
    Tag b = a;
    b.display_time += 11'111'111;
    b.content_ns += 14'111'111;  // a begin time: later in the frame than the pose
    b.content_source = dfc::content_source::begin;
    r.note(b);
    Tag c = b;
    c.display_time += 11'111'111;
    c.content_ns += 10'611'111;
    r.note(c);
    Tag d = c;
    d.display_time += 11'111'111;
    d.content_ns += 8'111'111;  // back to the pose clock
    d.content_source = dfc::content_source::pose;
    r.note(d);
    Window w;
    r.on_end_frame(0, w);
    Sleep(1050);
    require(r.on_end_frame(0, w), "sources: window closed after a second");
    require(w.tagged == 4 && w.pose == 2 && w.judder_ms.size() == 1 && std::fabs(w.judder_ms[0] - 0.5) < 1e-9,
            "sources: only the begin-begin step compared (" + std::to_string(w.judder_ms.size()) + " compared)");
}

// DCS Control (0215): a block the reader must not read: bad magic, another version, inactive, another frame count,
// a write in progress (odd sequence number). Each leaves the frame untagged; the good block tags it.
void block_rejected() {
    SetEnvironmentVariableW(L"DCSVR_PERCEPTION_SHM_SUFFIX", L"_ofxr0215test");
    const std::wstring name = std::wstring(dfc::block_name) + L"_ofxr0215test";
    HANDLE m = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, dfc::block_size, name.c_str());
    require(m != nullptr, "rejected: block made");
    auto* v = static_cast<dfc::Header*>(MapViewOfFile(m, FILE_MAP_ALL_ACCESS, 0, 0, dfc::block_size));
    require(v != nullptr, "rejected: block mapped");
    LARGE_INTEGER f, q;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&q);
    const auto good = [&] {
        dfc::Header h{};
        h.magic = dfc::block_magic;
        h.version = dfc::block_version;
        h.structSize = sizeof(dfc::Header);
        h.flags = dfc::header_flags::active | dfc::header_flags::reader_heartbeat;
        h.revision = dfc::contract_revision;
        h.ownerPid = GetCurrentProcessId();
        h.qpcFrequency = f.QuadPart;
        h.frameCount = dfc::frame_count;
        h.newestSeq = 1;
        dfc::Frame& fr = h.frame[0];
        fr.seq = 1;
        fr.flags = dfc::frame_flags::complete | dfc::frame_flags::display_time | dfc::frame_flags::pose;
        fr.displayTime = 3'000'000'000;
        fr.contentQpc = q.QuadPart;
        fr.contentSource = dfc::content_source::pose;
        fr.sceneGeneration = 1;
        return h;
    };
    struct Case {
        const char* what;
        void (*spoil)(dfc::Header&);
        bool odd;
    };
    const Case cases[] = {
        {"bad magic", [](dfc::Header& h) { h.magic ^= 1u; }, false},
        {"another version", [](dfc::Header& h) { h.version = dfc::block_version + 1; }, false},
        {"inactive", [](dfc::Header& h) { h.flags &= ~dfc::header_flags::active; }, false},
        {"another frame count", [](dfc::Header& h) { h.frameCount = dfc::frame_count + 1; }, false},
        {"odd sequence number", [](dfc::Header&) {}, true},
        {"good block", [](dfc::Header&) {}, false},
    };
    for (const Case& c : cases) {
        dfc::Header h = good();
        c.spoil(h);
        dfc::seqlock_write(v, h);
        if (c.odd) {
            dfc::seq_of(v).fetch_add(1);  // a writer between its two stores
        }
        Reader r;
        Window w;
        r.on_end_frame(3'000'000'000, w);
        Tag t{};
        const bool expect = std::string(c.what) == "good block";
        require(r.attached(), std::string("rejected: attached for ") + c.what);
        require(r.tag(3'000'000'000, t) == expect,
                std::string("rejected: ") + c.what + (expect ? " tags the frame" : " leaves the frame untagged"));
        r.close();
        dfc::seq_of(v).store(0);
    }
    UnmapViewOfFile(v);
    CloseHandle(m);
    SetEnvironmentVariableW(L"DCSVR_PERCEPTION_SHM_SUFFIX", nullptr);
}

void block_round_trip() {
    SetEnvironmentVariableW(L"DCSVR_PERCEPTION_SHM_SUFFIX", L"_ofxr0190test");
    const std::wstring name = std::wstring(dfc::block_name) + L"_ofxr0190test";
    HANDLE m = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, dfc::block_size, name.c_str());
    require(m != nullptr, "block: made");
    auto* v = static_cast<dfc::Header*>(MapViewOfFile(m, FILE_MAP_ALL_ACCESS, 0, 0, dfc::block_size));
    require(v != nullptr, "block: mapped");
    LARGE_INTEGER f, q;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&q);
    dfc::Header h{};
    h.magic = dfc::block_magic;
    h.version = dfc::block_version;
    h.structSize = sizeof(dfc::Header);
    h.flags = dfc::header_flags::active | dfc::header_flags::reader_heartbeat;
    h.revision = dfc::contract_revision;
    h.ownerPid = GetCurrentProcessId();
    h.qpcFrequency = f.QuadPart;
    h.frameCount = dfc::frame_count;
    h.newestSeq = 1;
    dfc::Frame& fr = h.frame[1];
    fr.seq = 1;
    fr.flags = dfc::frame_flags::complete | dfc::frame_flags::display_time | dfc::frame_flags::pose |
               dfc::frame_flags::sim;
    fr.displayTime = 2'000'000'000;
    fr.contentQpc = q.QuadPart - f.QuadPart / 100;
    fr.contentSource = dfc::content_source::pose;
    fr.sceneGeneration = 9;
    fr.simTime = 42.5;
    dfc::seqlock_write(v, h);
    Reader r;
    Window w;
    r.on_end_frame(2'000'000'000, w);
    Tag t{};
    require(r.attached(), "block: the reader attached by name and suffix");
    require(dfc::reader_alive(v, q.QuadPart + 1, f.QuadPart), "block: the reader's heartbeat is fresh");
    require(r.tag(2'000'000'000, t) && t.scene_generation == 9 && t.sim && t.sim_time == 42.5 &&
                t.content_ns == dfc::content_ns(h, fr) && t.content_source == dfc::content_source::pose,
            "block: the frame found by display time and tagged");
    require(!r.tag(2'000'000'001, t), "block: no tag for another display time");
    Reader other;
    other.set_owner_pid(GetCurrentProcessId() + 1);
    other.on_end_frame(2'000'000'000, w);
    require(!other.tag(2'000'000'000, t), "block: a block of another process is not read");
    r.close();
    require(!dfc::reader_alive(v, q.QuadPart + 1, f.QuadPart), "block: closing clears the reader's heartbeat");
    UnmapViewOfFile(v);
    CloseHandle(m);
    SetEnvironmentVariableW(L"DCSVR_PERCEPTION_SHM_SUFFIX", nullptr);
}

// 0221: contract revision 2 adds Frame::rawModelTime (the old reserved bytes) under frame_flags::raw_model_time. The
// reader reads both revisions and ignores the new field.
void block_revisions() {
    static_assert(sizeof(dfc::Frame) == 1472 && offsetof(dfc::Frame, rawModelTime) == 120 &&
                      offsetof(dfc::Frame, view) == 128,
                  "revision 2 keeps the frame layout");
    require(dfc::contract_revision == 2 && dfc::frame_flags::raw_model_time == 1024u &&
                dfc::header_flags::raw_model_time == 64u,
            "revisions: revision 2, frame flag 1024, header flag 64");
    LARGE_INTEGER f, q;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&q);
    for (int rev = 1; rev <= 2; ++rev) {
        const std::wstring sfx = L"_ofxr0221test" + std::to_wstring(rev);
        SetEnvironmentVariableW(L"DCSVR_PERCEPTION_SHM_SUFFIX", sfx.c_str());
        const std::wstring name = std::wstring(dfc::block_name) + sfx;
        HANDLE m = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, dfc::block_size, name.c_str());
        require(m != nullptr, "revisions: block made");
        auto* v = static_cast<dfc::Header*>(MapViewOfFile(m, FILE_MAP_ALL_ACCESS, 0, 0, dfc::block_size));
        require(v != nullptr, "revisions: block mapped");
        dfc::Header h{};
        h.magic = dfc::block_magic;
        h.version = dfc::block_version;
        h.structSize = sizeof(dfc::Header);
        h.flags = dfc::header_flags::active | dfc::header_flags::reader_heartbeat;
        if (rev == 2) h.flags |= dfc::header_flags::raw_model_time;
        h.revision = static_cast<std::uint32_t>(rev);
        h.ownerPid = GetCurrentProcessId();
        h.qpcFrequency = f.QuadPart;
        h.frameCount = dfc::frame_count;
        h.newestSeq = 1;
        dfc::Frame& fr = h.frame[0];
        fr.seq = 1;
        fr.flags = dfc::frame_flags::complete | dfc::frame_flags::display_time | dfc::frame_flags::pose |
                   dfc::frame_flags::sim;
        if (rev == 2) {
            fr.flags |= dfc::frame_flags::raw_model_time;
            fr.rawModelTime = 61.25;
        }
        fr.displayTime = 5'000'000'000;
        fr.contentQpc = q.QuadPart;
        fr.contentSource = dfc::content_source::pose;
        fr.sceneGeneration = 3;
        fr.simTime = 12.5;
        dfc::seqlock_write(v, h);
        require(dfc::header_usable(h, GetCurrentProcessId()), "revisions: the header is usable");
        Reader r;
        Window w;
        r.on_end_frame(5'000'000'000, w);
        Tag t{};
        require(r.attached() && r.tag(5'000'000'000, t) && t.sim && t.sim_time == 12.5 && t.scene_generation == 3,
                "revisions: a revision " + std::to_string(rev) + " block is read and tagged as before");
        r.close();
        UnmapViewOfFile(v);
        CloseHandle(m);
        SetEnvironmentVariableW(L"DCSVR_PERCEPTION_SHM_SUFFIX", nullptr);
    }
}

}  // namespace

int main() {
    try {
        window_statistics();
        tags();
        tags_window();
        block_round_trip();
        untagged_frame_breaks_run();
        content_sources_not_mixed();
        block_rejected();
        block_revisions();
    } catch (const std::exception& e) {
        std::cerr << "FAIL " << e.what() << '\n';
        return 1;
    }
    std::cout << "frame contract reader tests passed\n";
    return 0;
}
