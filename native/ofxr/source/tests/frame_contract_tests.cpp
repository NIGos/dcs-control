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

}  // namespace

int main() {
    try {
        window_statistics();
        tags();
        tags_window();
        block_round_trip();
    } catch (const std::exception& e) {
        std::cerr << "FAIL " << e.what() << '\n';
        return 1;
    }
    std::cout << "frame contract reader tests passed\n";
    return 0;
}
