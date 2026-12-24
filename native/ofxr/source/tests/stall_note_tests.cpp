// DCS Control (0284): the stall note (xrfg/stall_note.hpp, GitHub #86).
//   xrfg_stall_note_tests rule    the rule and its arithmetic
//   xrfg_stall_note_tests stalls  real stalls of a frame thread, read back from the flight log
//   xrfg_stall_note_tests off     nothing with `stall_note=0`
//   xrfg_stall_note_tests bench   the cost a frame, for a quiet PC: not a registered test
#include "xrfg/bridge_flight_logger.hpp"
#include "xrfg/stall_note.hpp"

#include <Windows.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace {

namespace sn = xrfg::stall_note;
namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;

void require(bool pass, const std::string& message) {
    if (!pass) {
        throw std::runtime_error(message);
    }
}

void rule() {
    // The reporter's frames: 10 ms neighbours; 15 ms is no stall yet, 25 is.
    require(sn::limit_us(10'000) == 15'000, "10 ms: 1.5 times and 5 ms more agree");
    require(sn::limit_us(4'000) == 9'000, "a fast frame: 5 ms more counts");
    require(sn::limit_us(20'000) == 30'000, "a slow frame: 1.5 times counts");
    require(sn::limit_us(0xFFFFFFFFU) == 0xFFFFFFFFU, "no wrap");
    sn::Neighbours neighbours;
    for (std::size_t i = 0; i + 1 < sn::kNeighbours; ++i) {
        neighbours.push(10'000);
        require(neighbours.median() == 0, "judged by too few neighbours");
    }
    neighbours.push(10'000);
    require(neighbours.median() == 10'000, "the median of equal frames");
    for (int i = 0; i < 10; ++i) {
        neighbours.push(30'000);
    }
    require(neighbours.median() == 10'000, "ten stalls of 21 leave the median");
    neighbours.push(30'000);
    require(neighbours.median() == 30'000, "a lasting change is the new normal");

    require(sn::running_us(20'000, 50, 100) == 10'000, "half its cycles");
    require(sn::running_us(20'000, 110, 100) == 20'000 && sn::running_us(20'000, 5, 0) == 0, "bounds");
    require(sn::spent_of(2) == sn::Spent::running && sn::spent_of(1) == sn::Spent::ready &&
            sn::spent_of(3) == sn::Spent::ready && sn::spent_of(7) == sn::Spent::ready &&
            sn::spent_of(5) == sn::Spent::waiting && sn::spent_of(4) == sn::Spent::unknown, "thread states");

    sn::Budget budget;
    std::uint32_t samples = 0;
    for (int i = 0; i < 100; ++i) {
        samples += budget.sample(5'000'000U + static_cast<std::uint64_t>(i));
    }
    require(samples == sn::kSampledStallsPerSecond, "samples a second");
    require(budget.sample(6'000'000U), "the next second samples again");
    std::uint32_t lines = 0;
    for (std::uint32_t i = 0; i < sn::kMaximumLines + 100U; ++i) {
        lines += budget.line();
    }
    require(lines == sn::kMaximumLines, "the line cap");
}

void spin(std::chrono::microseconds length) {
    const auto until = Clock::now() + length;
    while (Clock::now() < until) {
        YieldProcessor();
    }
}

fs::path start_logger(const char* extra) {
    const fs::path directory = fs::temp_directory_path() /
        ("ofxr-stall-note-" + std::to_string(GetCurrentProcessId()) + (extra[0] != '\0' ? "-off" : ""));
    fs::remove_all(directory);
    fs::create_directories(directory);
    std::ofstream(directory / "ofxr_bridge.ini", std::ios::binary)
        << "[diagnostics]\r\nlogging_enabled=1\r\n" << extra;
    xrfg::bridge_flight_logger().initialize(directory);
    require(xrfg::bridge_flight_logger().enabled(), "the logger did not start");
    return directory;
}

struct Record {
    int result{};
    std::uint64_t duration{}, a{}, b{}, c{};
};
std::vector<Record> read(const fs::path& directory) {
    std::vector<Record> records;
    for (const auto& entry : fs::directory_iterator(directory)) {
        std::ifstream log(entry.path());
        for (std::string line; std::getline(log, line);) {
            const auto at = line.find(" op=stall_note result=");
            Record r;
            unsigned long long dur = 0, a = 0, b = 0, c = 0;
            if (at != std::string::npos && sscanf_s(line.c_str() + at, " op=stall_note result=%d dur_us=%llu a=%llu b=%llu c=%llu",
                    &r.result, &dur, &a, &b, &c) == 5) {
                r.duration = dur, r.a = a, r.b = b, r.c = c;
                records.push_back(r);
            }
        }
    }
    return records;
}

void frame(const std::function<void()>& part) {
    sn::frame_open();
    part();
    sn::frame_close();
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
}

void stalls() {
    const fs::path directory = start_logger("");
    const auto calm = [] {
        for (int i = 0; i < 24; ++i) {
            frame([] { spin(std::chrono::microseconds(1'500)); });
        }
    };
    // Each stall is told by its length: a busy PC may add some of its own.
    calm();
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);  // or a busy PC takes its core
    frame([] { spin(std::chrono::milliseconds(70)); });
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_NORMAL);
    calm();
    frame([] { Sleep(110); });
    calm();
    SRWLOCK lock = SRWLOCK_INIT;
    HANDLE held = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    std::thread owner([&] {
        AcquireSRWLockExclusive(&lock);
        SetEvent(held);
        Sleep(150);
        ReleaseSRWLockExclusive(&lock);
    });
    WaitForSingleObject(held, INFINITE);
    frame([&] {
        AcquireSRWLockExclusive(&lock);
        ReleaseSRWLockExclusive(&lock);
    });
    owner.join();
    calm();
    frame([] {
        const sn::CallScope call(sn::Call::release);
        sn::context_wait(true);
        sn::context_wait(false);
        Sleep(190);
    });
    Sleep(1'100);  // four stalls were sampled within a second: the cap
    calm();
    // No core: this thread and a stronger one on one processor. Behind it, it is ready and does not run.
    HANDLE go = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    HANDLE armed = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    const DWORD_PTR one = DWORD_PTR{1} << GetCurrentProcessorNumber();
    std::thread hog([&] {
        SetThreadAffinityMask(GetCurrentThread(), one);
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
        SetEvent(armed);
        WaitForSingleObject(go, INFINITE);
        spin(std::chrono::milliseconds(230));
    });
    WaitForSingleObject(armed, INFINITE);
    frame([&] {
        const DWORD_PTR before = SetThreadAffinityMask(GetCurrentThread(), one);
        const auto until = Clock::now() + std::chrono::milliseconds(240);  // before the other thread takes the core
        SetEvent(go);
        while (Clock::now() < until) {
            YieldProcessor();
        }
        SetThreadAffinityMask(GetCurrentThread(), before);
    });
    hog.join();
    CloseHandle(go);
    CloseHandle(armed);
    CloseHandle(held);
    sn::stop();
    sn::frame_open();  // starts the watcher again
    sn::frame_close();
    sn::stop();
    xrfg::bridge_flight_logger().shutdown();
    const auto records = read(directory);
    fs::remove_all(directory);

    struct Seen {
        const char* name;
        std::uint64_t least_ms, most_ms;
        std::uint32_t state, reason, call;
        bool ran;
    };
    // The last one's thread runs for the 10 ms left at the end at most.
    for (const Seen& want : {Seen{"running", 68, 95, 2, 0, 0, true}, Seen{"asleep", 108, 135, 5, 4, 0, false},
             Seen{"a lock", 140, 175, 5, 37, 0, false}, Seen{"a layer call", 188, 215, 5, 4, 3, false},
             Seen{"no core", 225, 300, 1, 0, 0, false}}) {
        const std::string name = want.name;
        const auto stall = std::ranges::find_if(records, [&](const Record& r) {
            return r.result == 1 && r.duration >= want.least_ms * 1000 && r.duration <= want.most_ms * 1000;
        });
        if (stall == records.end()) {
            for (const Record& r : records) {
                std::cout << "  record " << r.result << ' ' << r.duration << ' ' << r.a << ' ' << r.b << ' ' << r.c << '\n';
            }
        }
        require(stall != records.end(), name + ": the stall is not in the log");
        const std::uint64_t ran = stall->a & 0xFFFFFFFFU;
        const std::uint64_t called = stall->c & 0xFFFFFFFFU;
        std::cout << name << ": " << stall->duration << " us, ran " << ran << ", in calls " << called << '\n';
        require((stall->a >> 32U) >= 1'400 && (stall->a >> 32U) < 6'000, name + ": the neighbours' median");
        require(want.ran ? ran * 10 > stall->duration * 6 : ran * 10 < stall->duration * 3, name + ": the time it ran");
        require(want.call != 0 ? called > 180'000 : called == 0, name + ": the time in the layer's calls");
        require(((stall->b >> 56U) & 1U) == 0, name + ": the cycles were read");
        require((stall->b >> 57U) == (want.call != 0 ? 1U : 0U), name + ": the pending GPU waits");
        std::vector<Record> samples;
        std::ranges::copy_if(records, std::back_inserter(samples), [&](const Record& r) {
            return r.result == 2 && r.c >> 32U == stall->c >> 32U;
        });
        require(samples.size() == 2 && ((stall->b >> 48U) & 0xFFU) == 2, name + ": two samples");
        for (const Record& s : samples) {
            const auto state = static_cast<std::uint32_t>(s.a & 0xFFU);
            std::cout << "  at " << s.duration << " us: state " << state << ", reason " << ((s.a >> 8U) & 0xFFU)
                      << ", switches " << (s.b & 0xFFFFFFFFU) << ", system running " << ((s.b >> 32U) & 0xFFFFU)
                      << " ready " << (s.b >> 48U) << '\n';
            require(sn::spent_of(state) == sn::spent_of(want.state), name + ": the thread's state");
            require(want.state != 5 || ((s.a >> 8U) & 0xFFU) == want.reason, name + ": the wait's kind");
            require(((s.a >> 24U) & 0xFFU) == want.call, name + ": the call it was in");
            require(s.duration < stall->duration, name + ": the sample lies in the frame");
        }
        if (want.state == 5) {
            require((samples[0].b & 0xFFFFFFFFU) == (samples[1].b & 0xFFFFFFFFU), name + ": one single wait");
        }
    }
    std::uint64_t frames = 0, stalled = 0, pending = 0;
    for (const Record& r : records) {
        if (r.result == 8) {
            pending += r.a * 1000U + r.b;
        }
        if (r.result == 9) {
            frames += r.a & 0xFFFFFFFFU;
            stalled += r.a >> 32U;
        }
    }
    const auto lines = static_cast<std::uint64_t>(std::ranges::count(records, 1, &Record::result));
    require(frames == 5U * 24U + 5U + 1U && stalled == lines, "the totals: every frame, every stall");
    require(pending == 1001U, "the totals: one frame with a pending GPU wait, a stalled one");
}

// Switched off: nothing is written. A process of its own: the logger starts once.
void off() {
    const fs::path off = start_logger("stall_note=0\r\n");
    for (int i = 0; i < 30; ++i) {
        frame([i] { Sleep(i == 28 ? 40 : 1); });
    }
    sn::stop();
    xrfg::bridge_flight_logger().shutdown();
    require(read(off).empty(), "stall_note=0 wrote a record");
    fs::remove_all(off);
}

void bench() {
    const fs::path directory = start_logger("");
    constexpr int kFrames = 200'000;
    std::vector<double> us(kFrames);
    LARGE_INTEGER frequency{}, from{}, to{};
    QueryPerformanceFrequency(&frequency);
    for (double& value : us) {
        QueryPerformanceCounter(&from);
        sn::frame_open();
        for (int call = 0; call < 8; ++call) {
            const sn::CallScope scope(sn::Call::release);
        }
        sn::frame_close();
        QueryPerformanceCounter(&to);
        value = static_cast<double>(to.QuadPart - from.QuadPart) * 1e6 / static_cast<double>(frequency.QuadPart);
    }
    double total = 0;
    for (const double value : us) {
        total += value;
    }
    std::ranges::sort(us);
    std::cout << "a frame with 8 layer calls: mean " << total / kFrames << " us, median " << us[kFrames / 2] << ", p99 "
              << us[kFrames * 99 / 100] << ", p99.9 " << us[kFrames * 999LL / 1000] << '\n';
    // The watcher's reading of every thread, on its own thread: seen through one sampled stall each.
    sn::stop();
    xrfg::bridge_flight_logger().shutdown();
    fs::remove_all(directory);
    require(total / kFrames < 10.0, "the note costs 0.01 ms a frame or more");
}

}  // namespace

int main(int argc, char** argv) {
    try {
        const std::string mode = argc > 1 ? argv[1] : "rule";
        mode == "stalls" ? stalls() : mode == "off" ? off() : mode == "bench" ? bench() : rule();
        std::cout << "stall note " << mode << ": passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "stall note: " << error.what() << '\n';
        return 1;
    }
}
