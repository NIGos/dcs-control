#include "xrfg/bridge_flight_logger.hpp"

#include <windows.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <thread>
#include <unordered_map> // DCS Control (0152)
#include <vector>
#include <cstdint>
#include <cstdio>

namespace fs = std::filesystem;

namespace {

void require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

void write(const fs::path& path, const std::string& contents) {
    std::ofstream stream(path, std::ios::binary | std::ios::trunc);
    stream << contents;
    require(static_cast<bool>(stream), "fixture write failed");
}

std::string read(const fs::path& path) {
    std::ifstream stream(path, std::ios::binary);
    return {(std::istreambuf_iterator<char>(stream)), {}};
}

struct TempDirectory {
    fs::path path;

    TempDirectory() {
        std::array<wchar_t, MAX_PATH> root{};
        GetTempPathW(static_cast<DWORD>(root.size()), root.data());
        path = fs::path(root.data()) /
            (L"xrfg-flight-tests-" + std::to_wstring(GetCurrentProcessId()));
        fs::remove_all(path);
        fs::create_directories(path);
    }

    ~TempDirectory() {
        std::error_code error;
        fs::remove_all(path, error);
    }
};

} // namespace

int main(int argc, char** argv) {
    // DCS Control (0065): a child that logs, tears down (the last
    // xrDestroyInstance) and is terminated, as DCS's exit skips the static
    // destructor.
    if (argc == 3 && std::string(argv[2]) == "teardown") {
        xrfg::BridgeFlightLogger child;
        child.initialize(argv[1]);
        child.event(xrfg::BridgeFlightOperation::application_wait_frame, 6, 11, 22, 33);
        child.stop_writer();
        TerminateProcess(GetCurrentProcess(), 73);
        return 1;
    }
    if (argc == 2 || argc == 3) {
        xrfg::BridgeFlightLogger child;
        child.initialize(argv[1]);
        child.event(xrfg::BridgeFlightOperation::application_wait_frame, 6, 11, 22, 33);
        // DCS Control (0051): the writer thread writes within 100 ms; a
        // synchronous log (flush_each_event=1, the third argument) at once.
        if (argc == 2) {
            Sleep(300);
        }
        TerminateProcess(GetCurrentProcess(), 73);
        return 1;
    }
    try {
        TempDirectory temporary;

        // A child that logs one event and is terminated; true when the event
        // is in its log.
        const auto child_event_persisted = [](const fs::path& directory, bool synchronous) {
            wchar_t exe[32768]{};
            GetModuleFileNameW(nullptr, exe, 32768);
            std::wstring command = L"\"" + std::wstring(exe) + L"\" \"" + directory.wstring() + L"\"";
            if (synchronous) {
                command += L" sync";
            }
            STARTUPINFOW startup{sizeof(startup)};
            PROCESS_INFORMATION process{};
            require(CreateProcessW(nullptr, command.data(), nullptr, nullptr, FALSE, 0,
                nullptr, nullptr, &startup, &process) != FALSE, "child launch failed");
            const DWORD wait = WaitForSingleObject(process.hProcess, 10000);
            if (wait != WAIT_OBJECT_0) TerminateProcess(process.hProcess, 74);
            DWORD code{};
            GetExitCodeProcess(process.hProcess, &code);
            CloseHandle(process.hThread);
            CloseHandle(process.hProcess);
            require(wait == WAIT_OBJECT_0 && code == 73, "child did not terminate as expected");
            bool persisted = false;
            for (const auto& item : fs::directory_iterator(directory)) {
                if (item.path().extension() == ".log") {
                    persisted |= read(item.path()).find(
                        "op=app_wait_frame result=6 dur_us=0 a=11 b=22 c=33") != std::string::npos;
                }
            }
            return persisted;
        };
        // A logger's directory with this ini.
        const auto logger_directory = [&temporary](const char* name, const std::string& ini) {
            const fs::path directory = temporary.path / name;
            fs::create_directories(directory);
            write(directory / "ofxr_bridge.ini", "[diagnostics]\r\nlogging_enabled=1\r\n" + ini);
            return directory;
        };
        // The lines of a log.
        const auto lines_of = [](const std::string& text) {
            std::vector<std::string> lines;
            std::size_t start = 0;
            for (auto end = text.find("\r\n"); end != std::string::npos;
                 start = end + 2, end = text.find("\r\n", start)) {
                lines.push_back(text.substr(start, end - start));
            }
            return lines;
        };
        // A field's value in a line ("seq=", " a=", ...).
        const auto field = [](const std::string& line, const std::string& key) {
            const auto at = line.find(key);
            require(at != std::string::npos, "a log line lacks a field");
            return std::stoull(line.substr(at + key.size(), 24));
        };

        xrfg::BridgeFlightLogger disabled;
        disabled.initialize(temporary.path / "disabled");
        require(!disabled.enabled(), "missing INI must keep logging disabled");
        require(disabled.begin(
                    xrfg::BridgeFlightOperation::application_wait_frame)
                    .sequence == 0,
            "disabled logger produced a token");

        const fs::path enabled_directory = temporary.path / "enabled";
        fs::create_directories(enabled_directory);
        write(
            enabled_directory / "ofxr_bridge.ini",
            "[diagnostics]\r\n"
            "logging_enabled=1\r\n"
            "max_file_mb=1\r\n"
            "flush_each_event=0\r\n");

        // DCS Control (0051): a terminated process loses at most the writer
        // thread's last 100 ms; with flush_each_event=1 nothing.
        require(child_event_persisted(enabled_directory, false),
            "last recorder event lost after forced termination");
        require(child_event_persisted(
                    logger_directory("sync-child", "flush_each_event=1\r\n"), true),
            "synchronous log: event lost after forced termination");

        xrfg::BridgeFlightLogger enabled;
        enabled.initialize(enabled_directory);
        require(enabled.enabled(), "enabled INI did not start bridge logging");
        // DCS Control (0048): off without frame_records.
        require(!enabled.frame_records(), "frame records on without the key");
        const fs::path log_path = enabled.log_path();
        require(!log_path.empty() && log_path.parent_path() == enabled_directory,
            "bridge log was not created beside the DLL configuration");

        const auto token = enabled.begin(
            xrfg::BridgeFlightOperation::application_wait_frame,
            11,
            22,
            33);
        require(token.sequence != 0, "enabled logger did not produce a token");
        enabled.end(
            token,
            xrfg::BridgeFlightOperation::application_wait_frame,
            7,
            44,
            55,
            66);
        enabled.event(
            xrfg::BridgeFlightOperation::synthesis_pair,
            9,
            77,
            88,
            99);
        enabled.event(
            xrfg::BridgeFlightOperation::runtime_identity,
            1,
            2,
            3,
            4);
        enabled.event(
            xrfg::BridgeFlightOperation::presenter_transition,
            3);
        enabled.event(
            xrfg::BridgeFlightOperation::presenter_submission,
            0);
        enabled.event(
            xrfg::BridgeFlightOperation::nvidia_gpu_stages,
            2,
            101,
            202,
            303);
        enabled.event(
            xrfg::BridgeFlightOperation::nvidia_gpu_total,
            0,
            404,
            1010,
            77);
        // DCS VR Control (0004): the synthesis total in dur_us as well.
        enabled.timed_event(
            xrfg::BridgeFlightOperation::nvidia_gpu_total,
            0,
            3737,
            850,
            3737,
            78);
        enabled.event(
            xrfg::BridgeFlightOperation::adaptive_throughput,
            1,
            15000,
            18000,
            12);
        enabled.event(
            xrfg::BridgeFlightOperation::adaptive_switch,
            1,
            3,
            2,
            15000);
        enabled.event(
            xrfg::BridgeFlightOperation::latency_status,
            13,
            15000,
            30,
            55555);
        enabled.event(
            xrfg::BridgeFlightOperation::display_time_correction,
            -11111,
            55555,
            44444,
            2);
        // DCS VR Control (0006): the per-second submission timing.
        enabled.event(
            xrfg::BridgeFlightOperation::submission_timing,
            1,
            (30ULL << 0) | (30ULL << 16) | (30ULL << 32),
            20ULL << 16,
            8500);
        enabled.event(
            xrfg::BridgeFlightOperation::adaptive_throughput,
            3,
            5850,
            20,
            0);
        // DCS VR Control (0007): the probe and the old figures beside the
        // corrected ones.
        enabled.event(
            xrfg::BridgeFlightOperation::adaptive_probe,
            3,
            2,
            24100,
            40000);
        enabled.event(
            xrfg::BridgeFlightOperation::adaptive_throughput,
            4,
            27000,
            31000,
            600);
        enabled.event(
            xrfg::BridgeFlightOperation::adaptive_throughput,
            5,
            520,
            640,
            900);
        // DCS VR Control (0009): a scene change.
        enabled.event(
            xrfg::BridgeFlightOperation::scene_change,
            33640,
            3,
            2ULL | (1ULL << 16),
            44444);
        // DCS VR Control (0010): the smooth cursor's second.
        enabled.event(
            xrfg::BridgeFlightOperation::smooth_cursor,
            1,
            45ULL | (44ULL << 16),
            1ULL << 16,
            7ULL << 48);
        // DCS VR Control (0011): the weak matches' second and the memory.
        enabled.event(
            xrfg::BridgeFlightOperation::smooth_cursor,
            3,
            612,
            750,
            0xa1be0802ULL);
        // DCS VR Control (0011): a quick swapchain call leaves no line, a
        // failed one its end line.
        const auto quick = enabled.begin(xrfg::BridgeFlightOperation::application_swapchain_acquire, 7, 0, 0);
        enabled.end(quick, xrfg::BridgeFlightOperation::application_swapchain_acquire, 0, 7, 0, 0);
        const auto failed = enabled.begin(xrfg::BridgeFlightOperation::private_swapchain_wait, 8, 0, 0);
        enabled.end(failed, xrfg::BridgeFlightOperation::private_swapchain_wait, -1, 8, 0, 0);
        enabled.event(
            xrfg::BridgeFlightOperation::vram_status,
            1,
            17748ULL | (31419ULL << 32),
            29000ULL | (32607ULL << 32),
            0);
        enabled.shutdown();

        const std::string log = read(log_path);
        require(log.find("phase=B op=app_wait_frame") != std::string::npos,
            "bridge log is missing the wait begin boundary");
        require(log.find("phase=E op=app_wait_frame result=7") !=
                std::string::npos,
            "bridge log is missing the matching wait completion");
        require(log.find("phase=I op=synthesis_pair result=9") !=
                std::string::npos,
            "bridge log is missing a synthesis event");
        require(log.find("a=77 b=88 c=99") != std::string::npos,
            "bridge log lost diagnostic event fields");
        require(log.find("op=runtime_identity result=1") != std::string::npos &&
                log.find("op=presenter_transition result=3") !=
                    std::string::npos &&
                log.find("op=presenter_submission result=0") !=
                    std::string::npos,
            "bridge log is missing V043 presenter event names");
        require(
            log.find(
                "op=nvidia_gpu_stages result=2 dur_us=0 a=101 b=202 c=303") !=
                    std::string::npos &&
                log.find(
                    "op=nvidia_gpu_total result=0 dur_us=0 a=404 b=1010 c=77") !=
                    std::string::npos,
            "bridge log is missing V049 NVIDIA GPU timing fields");
        require(
            log.find("op=adaptive_switch result=1 dur_us=0 a=3 b=2 c=15000") !=
                    std::string::npos &&
                log.find("op=latency_status result=13 dur_us=0 a=15000 b=30 c=55555") !=
                    std::string::npos &&
                log.find("op=display_time_correction result=-11111 dur_us=0 a=55555 b=44444 c=2") !=
                    std::string::npos,
            "bridge log is missing the DCS VR Control latency records");
        require(
            log.find("phase=I op=nvidia_gpu_total result=0 dur_us=3737 a=850 b=3737 c=78") !=
                    std::string::npos &&
                log.find("op=adaptive_throughput result=1 dur_us=0 a=15000 b=18000 c=12") !=
                    std::string::npos,
            "bridge log is missing the 0004 GPU timing records");
        require(
            log.find("op=submission_timing result=1 dur_us=0 a=128850984990 b=1310720 c=8500") !=
                    std::string::npos &&
                log.find("op=adaptive_throughput result=3 dur_us=0 a=5850 b=20 c=0") !=
                    std::string::npos,
            "bridge log is missing the 0006 submission timing records");
        require(
            log.find("op=adaptive_probe result=3 dur_us=0 a=2 b=24100 c=40000") !=
                    std::string::npos &&
                log.find("op=adaptive_throughput result=4 dur_us=0 a=27000 b=31000 c=600") !=
                    std::string::npos &&
                log.find("op=adaptive_throughput result=5 dur_us=0 a=520 b=640 c=900") !=
                    std::string::npos,
            "bridge log is missing the 0007 probe and throughput records");
        require(
            log.find("op=scene_change result=33640 dur_us=0 a=3 b=65538 c=44444") !=
                std::string::npos,
            "bridge log is missing the 0009 scene change record");
        require(
            log.find("op=smooth_cursor result=1 dur_us=0 a=2883629 b=65536 c=1970324836974592") !=
                std::string::npos,
            "bridge log is missing the 0010 smooth cursor record");
        require(
            log.find("op=smooth_cursor result=3 dur_us=0 a=612 b=750 c=2713585666") !=
                std::string::npos,
            "bridge log is missing the 0011 weak-match record");
        require(
            log.find("op=vram_status result=1 dur_us=0 a=134943577490772 b=140045998649672 c=0") !=
                std::string::npos,
            "bridge log is missing the 0011 video memory record");
        require(log.find("op=app_swapchain_acquire") == std::string::npos &&
                    log.find("phase=B op=private_swapchain_wait") == std::string::npos &&
                    log.find("phase=E op=private_swapchain_wait result=-1") != std::string::npos,
            "bridge log: quick swapchain calls must be quiet and failed ones logged");

        // DCS Control (0042): at the cap the file wraps and starts with the
        // header record again; a wrap that cannot cut the file back stops
        // logging with a last line rather than growing past the cap.
        {
            const fs::path wrap_directory = temporary.path / "wrap";
            fs::create_directories(wrap_directory);
            write(
                wrap_directory / "ofxr_bridge.ini",
                "[diagnostics]\r\n"
                "logging_enabled=1\r\n"
                "max_file_mb=1\r\n");
            xrfg::BridgeFlightLogger wrapping;
            wrapping.initialize(wrap_directory);
            require(wrapping.enabled(), "wrap: logging did not start");
            const fs::path wrap_path = wrapping.log_path();
            // DCS Control (0051): the writer thread wraps, so the test waits
            // for it (test_flush) wherever it reads what a wrap did.
            for (int index = 0; index < 20000; ++index) {
                wrapping.event(xrfg::BridgeFlightOperation::synthesis_pair, index, 1, 2, 3);
                if (index % 1000 == 999) wrapping.test_flush();
            }
            wrapping.test_flush();
            require(wrapping.enabled(), "wrap: a wrap that worked stopped logging");
            wrapping.test_fail_wraps();
            for (int index = 0; index < 20000 && wrapping.enabled(); ++index) {
                wrapping.event(xrfg::BridgeFlightOperation::synthesis_pair, index, 4, 5, 6);
                if (index % 1000 == 999) wrapping.test_flush();
            }
            wrapping.test_flush();
            require(!wrapping.enabled(), "wrap: a failed wrap did not stop logging");
            require(wrapping.test_counters().caller_file_writes == 0,
                "wrap: a caller wrote the file");
            wrapping.event(xrfg::BridgeFlightOperation::synthesis_pair, 1, 7, 8, 9);
            wrapping.shutdown();
            const std::string wrapped = read(wrap_path);
            const std::string first_line = wrapped.substr(0, wrapped.find("\r\n"));
            require(first_line.find(" op=logger result=") != std::string::npos &&
                        first_line.find(" dur_us=0 a=1 b=0 c=" + std::to_string(GetCurrentProcessId())) !=
                            std::string::npos,
                "wrap: the wrapped file does not start with the header record");
            require(wrapped.find("op=synthesis_pair result=0 dur_us=0 a=1 b=2 c=3") == std::string::npos,
                "wrap: the file did not wrap");
            require(wrapped.find(" op=logger result=") != wrapped.rfind(" op=logger result=") &&
                        wrapped.rfind("a=0 b=0 c=2\r\n") != std::string::npos &&
                        wrapped.find("a=7 b=8 c=9") == std::string::npos,
                "wrap: the failed wrap's last line is missing, or logging went on");
            require(wrapped.size() <= 1024 * 1024 + 512, "wrap: the file grew past the cap");
        }

        // DCS Control (0046): at the cap the log is rotated to .prev, which
        // keeps the whole first segment, and a new log starts with the header
        // record; with the .prev file held open the wrap cuts the log back as
        // before instead, and logging goes on.
        {
            const fs::path rotate_directory = temporary.path / "rotate";
            fs::create_directories(rotate_directory);
            write(
                rotate_directory / "ofxr_bridge.ini",
                "[diagnostics]\r\n"
                "logging_enabled=1\r\n"
                "max_file_mb=1\r\n");
            xrfg::BridgeFlightLogger rotating;
            rotating.initialize(rotate_directory);
            require(rotating.enabled(), "rotate: logging did not start");
            const fs::path rotate_path = rotating.log_path();
            const fs::path previous_path = rotate_path.parent_path() /
                (rotate_path.stem().wstring() + L".prev" + rotate_path.extension().wstring());
            int written = 0;
            for (; written < 40000 && !fs::exists(previous_path); ++written) {
                rotating.event(xrfg::BridgeFlightOperation::synthesis_pair, written, 1, 2, 3);
                if (written % 100 == 99) rotating.test_flush(); // DCS Control (0051)
            }
            require(fs::exists(previous_path), "rotate: the cap did not rotate the log");
            for (int extra = 0; extra < 100; ++extra, ++written) {
                rotating.event(xrfg::BridgeFlightOperation::synthesis_pair, written, 1, 2, 3);
            }
            rotating.test_flush();
            require(rotating.test_counters().dropped == 0, "rotate: lines were dropped");
            require(rotating.enabled(), "rotate: a rotation stopped logging");
            const std::string header_tail =
                " dur_us=0 a=1 b=0 c=" + std::to_string(GetCurrentProcessId()) + "\r\n";
            const auto starts_with_header = [&header_tail](const std::string& text) {
                const auto end = text.find("\r\n");
                return end != std::string::npos &&
                    text.find(" phase=I op=logger result=") < end &&
                    text.find(header_tail) == end + 2 - header_tail.size();
            };
            // The synthesis_pair results of a file, in file order.
            const auto results = [](const std::string& text) {
                std::vector<int> found;
                const std::string key = " op=synthesis_pair result=";
                for (auto at = text.find(key); at != std::string::npos; at = text.find(key, at + 1)) {
                    found.push_back(std::stoi(text.substr(at + key.size(), 12)));
                }
                return found;
            };
            const std::string previous = read(previous_path);
            const std::string current = read(rotate_path);
            require(previous.find('\0') == std::string::npos && current.find('\0') == std::string::npos,
                "rotate: a segment has zero bytes");
            require(starts_with_header(previous) && starts_with_header(current),
                "rotate: a segment does not start with the header record");
            require(previous.size() <= 1024 * 1024 && previous.size() > 1024 * 1024 - 512,
                "rotate: the previous segment is not the whole first one");
            std::vector<int> all = results(previous);
            require(!all.empty() && all.front() == 0, "rotate: the first segment lost its first event");
            const std::vector<int> later = results(current);
            all.insert(all.end(), later.begin(), later.end());
            bool in_order = static_cast<int>(all.size()) == written;
            for (int index = 0; in_order && index < written; ++index) {
                in_order = all[static_cast<std::size_t>(index)] == index;
            }
            require(in_order, "rotate: events were lost or doubled across the rotation");

            // A reader holding .prev without delete sharing: the rename
            // cannot replace it, so the log is cut back and logging goes on.
            HANDLE holder = CreateFileW(previous_path.c_str(), GENERIC_READ,
                FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                FILE_ATTRIBUTE_NORMAL, nullptr);
            require(holder != INVALID_HANDLE_VALUE, "rotate: could not hold the .prev file");
            for (int index = 0; index < 20000; ++index) {
                rotating.event(xrfg::BridgeFlightOperation::synthesis_pair, index, 4, 5, 6);
                if (index % 1000 == 999) rotating.test_flush(); // DCS Control (0051)
            }
            rotating.test_flush();
            CloseHandle(holder);
            require(rotating.enabled(), "rotate: a held .prev file stopped logging");
            rotating.shutdown();
            require(read(previous_path) == previous, "rotate: the held .prev file changed");
            const std::string cut = read(rotate_path);
            require(cut.find('\0') == std::string::npos && starts_with_header(cut) &&
                        cut.find(" a=1 b=2 c=3\r\n") == std::string::npos &&
                        cut.find(" a=4 b=5 c=6\r\n") != std::string::npos &&
                        cut.size() <= 1024 * 1024 + 512,
                "rotate: with .prev held the log was not cut back");
        }

        // DCS Control (0045): several writers past the cap at a failed wrap:
        // the last line goes in the first reservation's place past the cap,
        // whichever writer writes it, so the file has no run of zero bytes.
        for (int round = 0; round < 4; ++round) {
            const fs::path race_directory = temporary.path / ("wrap-race-" + std::to_string(round));
            fs::create_directories(race_directory);
            write(
                race_directory / "ofxr_bridge.ini",
                "[diagnostics]\r\n"
                "logging_enabled=1\r\n"
                "max_file_mb=1\r\n");
            xrfg::BridgeFlightLogger racing;
            racing.initialize(race_directory);
            require(racing.enabled(), "wrap race: logging did not start");
            const fs::path race_path = racing.log_path();
            racing.test_fail_wraps();
            std::vector<std::thread> writers;
            for (int writer = 0; writer < 8; ++writer) {
                writers.emplace_back([&racing, writer] {
                    for (int index = 0; index < 20000 && racing.enabled(); ++index) {
                        racing.event(xrfg::BridgeFlightOperation::synthesis_pair, index, writer, 5, 6);
                    }
                });
            }
            for (auto& writer : writers) {
                writer.join();
            }
            racing.test_flush(); // DCS Control (0051)
            require(!racing.enabled(), "wrap race: a failed wrap did not stop logging");
            racing.shutdown();
            const std::string raced = read(race_path);
            require(raced.find('\0') == std::string::npos,
                "wrap race: the file has zero bytes");
            require(raced.size() >= 2 && raced.compare(raced.size() - 2, 2, "\r\n") == 0 &&
                        raced.rfind("a=0 b=0 c=2\r\n") == raced.size() - std::string("a=0 b=0 c=2\r\n").size(),
                "wrap race: the failed wrap's last line is not the file's last");
        }

        // DCS Control (0048): `[diagnostics] frame_records` - off unless set,
        // and only with logging on; the three records' names.
        {
            require(!disabled.frame_records(), "frame records: on without logging");
            const fs::path off_directory = temporary.path / "frames-off";
            fs::create_directories(off_directory);
            write(
                off_directory / "ofxr_bridge.ini",
                "[diagnostics]\r\n"
                "logging_enabled=1\r\n"
                "frame_records=0\r\n");
            xrfg::BridgeFlightLogger off;
            off.initialize(off_directory);
            require(off.enabled() && !off.frame_records(),
                "frame records: on with frame_records=0");
            // DCS Control (0053): no hud_capture key, no HUD captures.
            require(off.hud_capture() == 0, "hud capture: on without the key");
            // DCS Control (0150): logging alone does not run the JoinProbe.
            require(!off.join_probe(), "join probe: on with logging alone");
            off.shutdown();
            require(!off.join_probe(), "join probe: on after shutdown");
            {
                // Its own key, without the per-frame records.
                const fs::path probe_directory = temporary.path / "join-probe";
                fs::create_directories(probe_directory);
                write(
                    probe_directory / "ofxr_bridge.ini",
                    "[diagnostics]\r\n"
                    "logging_enabled=1\r\n"
                    "join_probe=1\r\n");
                xrfg::BridgeFlightLogger probe;
                probe.initialize(probe_directory);
                require(probe.enabled() && probe.join_probe() && !probe.frame_records(),
                    "join probe: off with join_probe=1");
                probe.shutdown();
                require(!probe.join_probe(), "join probe: on after shutdown");
            }

            const fs::path no_log_directory = temporary.path / "frames-no-log";
            fs::create_directories(no_log_directory);
            write(
                no_log_directory / "ofxr_bridge.ini",
                "[diagnostics]\r\n"
                "logging_enabled=0\r\n"
                "frame_records=1\r\n"
                "hud_capture=3\r\n"); // DCS Control (0053)
            xrfg::BridgeFlightLogger no_log;
            no_log.initialize(no_log_directory);
            require(!no_log.enabled() && !no_log.frame_records(),
                "frame records: on with logging off");
            require(no_log.hud_capture() == 0, "hud capture: on with logging off");
            require(!no_log.join_probe(), "join probe: on with logging off"); // 0150

            const fs::path on_directory = temporary.path / "frames-on";
            fs::create_directories(on_directory);
            write(
                on_directory / "ofxr_bridge.ini",
                "[diagnostics]\r\n"
                "logging_enabled=1\r\n"
                "frame_records=1\r\n"
                "hud_capture=3\r\n"); // DCS Control (0053)
            xrfg::BridgeFlightLogger on;
            on.initialize(on_directory);
            require(on.enabled() && on.frame_records(),
                "frame records: off with frame_records=1");
            require(on.hud_capture() == 3, "hud capture: not 3 with hud_capture=3");
            require(on.join_probe(), "join probe: off with frame_records=1"); // 0150
            const fs::path on_path = on.log_path();
            on.timed_event(xrfg::BridgeFlightOperation::frame, 7, 9000,
                123456789012345ULL, 22222, 2ULL | (1ULL << 9) | (1ULL << 11));
            on.timed_event(xrfg::BridgeFlightOperation::frame_slot, 7, 300,
                1200ULL | (1ULL << 40), 11111, 123456789099999ULL);
            on.timed_event(xrfg::BridgeFlightOperation::frame_gpu, 7, 15000,
                123456789055555ULL, 2, 0);
            on.timed_event(xrfg::BridgeFlightOperation::frame_hold, 7, 16000,
                123456789177777ULL, 14000ULL | (1500ULL << 32), 500);
            // DCS Control (0050): a timed step.
            on.timed_event(xrfg::BridgeFlightOperation::slow_step, 1, 98765,
                98, 0x303, 2);
            // The fence waits are timed while frame records are on.
            {
                const std::int64_t before = xrfg::t_fence_wait_ns;
                {
                    xrfg::FrameHoldFenceWait waiting;
                    Sleep(2);
                }
                require(xrfg::t_fence_wait_ns - before >= 1000000,
                    "frame records: a fence wait was not timed");
            }
            on.shutdown();
            require(!on.frame_records(), "frame records: still on after shutdown");
            {
                const std::int64_t before = xrfg::t_fence_wait_ns;
                {
                    xrfg::FrameHoldFenceWait waiting;
                    Sleep(2);
                }
                require(xrfg::t_fence_wait_ns == before,
                    "frame records: a fence wait was timed with them off");
            }
            const std::string frames = read(on_path);
            require(frames.find(" op=frame result=7 dur_us=9000 a=123456789012345 b=22222 c=2562\r\n") !=
                        std::string::npos &&
                    frames.find(" op=frame_slot result=7 dur_us=300 a=1099511628976 b=11111 c=123456789099999\r\n") !=
                        std::string::npos &&
                    frames.find(" op=frame_gpu result=7 dur_us=15000 a=123456789055555 b=2 c=0\r\n") !=
                        std::string::npos &&
                    frames.find(" op=frame_hold result=7 dur_us=16000 a=123456789177777 b=6442450958000 c=500\r\n") !=
                        std::string::npos &&
                    frames.find(" op=slow_step result=1 dur_us=98765 a=98 b=771 c=2\r\n") !=
                        std::string::npos,
                "frame records: a record is missing or malformed");
        }

        // DCS Control (0051): max_file_mb is taken up to 2048.
        for (const auto& [asked, kept] : {std::pair{1024, 1024}, std::pair{4096, 2048}}) {
            const fs::path directory = logger_directory(
                asked == 1024 ? "cap-1024" : "cap-4096",
                "max_file_mb=" + std::to_string(asked) + "\r\n");
            xrfg::BridgeFlightLogger capped;
            capped.initialize(directory);
            const fs::path capped_path = capped.log_path();
            capped.shutdown();
            const auto lines = lines_of(read(capped_path));
            require(!lines.empty() && lines.front().find(" op=logger ") != std::string::npos &&
                        field(lines.front(), " a=") == static_cast<unsigned long long>(kept),
                "max_file_mb: the cap was not taken up to 2048");
        }

        // QueryPerformanceCounter ticks to microseconds.
        LARGE_INTEGER frequency{};
        QueryPerformanceFrequency(&frequency);
        const auto now_ticks = [] {
            LARGE_INTEGER now{};
            QueryPerformanceCounter(&now);
            return now.QuadPart;
        };
        const auto microseconds = [&frequency](long long ticks) {
            return static_cast<double>(ticks) * 1e6 / static_cast<double>(frequency.QuadPart);
        };
        const auto percentile = [](std::vector<long long> values, double share) {
            std::sort(values.begin(), values.end());
            return values.empty() ? 0ll
                : values[std::min(values.size() - 1, static_cast<std::size_t>(share * values.size()))];
        };

        // DCS Control (0051): 8 threads x 50,000 lines through the writer
        // thread: every sequence number exactly once, each thread's lines in
        // the order it logged them, no zero bytes.
        {
            const fs::path directory = logger_directory("stress", "max_file_mb=256\r\n");
            xrfg::BridgeFlightLogger stress;
            stress.initialize(directory);
            require(stress.enabled(), "stress: logging did not start");
            const fs::path stress_path = stress.log_path();
            constexpr int kThreads = 8;
            constexpr int kLines = 50000;
            std::vector<std::thread> writers;
            for (int writer = 0; writer < kThreads; ++writer) {
                writers.emplace_back([&stress, writer] {
                    for (int index = 0; index < kLines; ++index) {
                        // Kept below the ring's 16,384 so no line is dropped:
                        // what this checks is that none is lost or doubled.
                        while (stress.test_counters().queued > 8192) {
                            std::this_thread::yield();
                        }
                        stress.event(xrfg::BridgeFlightOperation::synthesis_pair, index, writer, 0, 0);
                    }
                });
            }
            for (auto& writer : writers) {
                writer.join();
            }
            const auto counters = stress.test_counters();
            require(counters.dropped == 0, "stress: lines were dropped");
            require(counters.caller_file_writes == 0, "stress: a caller wrote the file");
            stress.shutdown();
            const std::string text = read(stress_path);
            require(text.find('\0') == std::string::npos, "stress: the file has zero bytes");
            const auto lines = lines_of(text);
            require(lines.size() == static_cast<std::size_t>(kThreads) * kLines + 2,
                "stress: the line count is wrong");
            std::vector<unsigned char> seen(lines.size() + 1);
            std::array<long long, kThreads> last{};
            last.fill(-1);
            for (const auto& line : lines) {
                const auto sequence = field(line, "seq=");
                require(sequence >= 1 && sequence <= lines.size() && seen[sequence] == 0,
                    "stress: a sequence number is missing or doubled");
                seen[sequence] = 1;
                if (line.find(" op=synthesis_pair ") != std::string::npos) {
                    const auto writer = field(line, " a=");
                    const auto index = static_cast<long long>(field(line, " result="));
                    require(writer < kThreads && index == last[writer] + 1,
                        "stress: a thread's lines are out of order");
                    last[writer] = index;
                }
            }
            std::cout << "stress: " << lines.size() << " lines, " << counters.file_writes
                      << " WriteFile calls\n";
        }

        // DCS Control (0051): a writer held up (as by a stalled disk): the
        // callers never wait, a full ring drops lines, and the count is
        // written once the writer catches up.
        {
            const fs::path directory = logger_directory("backpressure", "");
            xrfg::BridgeFlightLogger stalled;
            stalled.initialize(directory);
            const fs::path stalled_path = stalled.log_path();
            stalled.test_flush();
            stalled.test_pause_writer(true);
            constexpr int kLines = 40000;
            std::vector<long long> costs;
            costs.reserve(kLines);
            for (int index = 0; index < kLines; ++index) {
                const long long start = now_ticks();
                stalled.event(xrfg::BridgeFlightOperation::synthesis_pair, index, 1, 2, 3);
                costs.push_back(now_ticks() - start);
            }
            const auto counters = stalled.test_counters();
            const double worst = microseconds(*std::max_element(costs.begin(), costs.end()));
            const double p999 = microseconds(percentile(costs, 0.999));
            std::cout << "backpressure: dropped " << counters.dropped << " of " << kLines
                      << ", caller p99.9 " << p999 << " us, max " << worst << " us\n";
            require(counters.dropped > 0 && counters.dropped + counters.queued == kLines,
                "backpressure: a full ring did not drop and count lines");
            require(p999 < 1000.0, "backpressure: a caller waited on the stalled writer");
            stalled.test_pause_writer(false);
            stalled.test_flush();
            stalled.shutdown();
            const std::string text = read(stalled_path);
            require(text.find('\0') == std::string::npos, "backpressure: the file has zero bytes");
            const std::string record =
                " a=" + std::to_string(counters.dropped) + " b=0 c=3\r\n";
            require(text.find(record) != std::string::npos &&
                        text.find(record) == text.rfind(record) &&
                        text.find(" op=logger result=0 dur_us=0" + record) != std::string::npos,
                "backpressure: the dropped-lines record is missing");
            std::size_t kept = 0;
            for (const auto& line : lines_of(text)) {
                kept += line.find(" op=synthesis_pair ") != std::string::npos ? 1 : 0;
            }
            require(kept == kLines - counters.dropped, "backpressure: kept lines miscounted");
        }

        // DCS Control (0051): what a call costs its caller. No WriteFile on
        // the caller's thread, and p99 under 20 us, with 4 threads logging;
        // flush_each_event=1 writes on the caller's thread, for comparison.
        {
            const fs::path directory = logger_directory("cost", "max_file_mb=256\r\n");
            xrfg::BridgeFlightLogger costly;
            costly.initialize(directory);
            constexpr int kThreads = 4;
            constexpr int kLines = 50000;
            std::vector<std::vector<long long>> costs(kThreads);
            std::vector<std::thread> writers;
            for (int writer = 0; writer < kThreads; ++writer) {
                writers.emplace_back([&, writer] {
                    auto& mine = costs[static_cast<std::size_t>(writer)];
                    mine.reserve(kLines);
                    for (int index = 0; index < kLines; ++index) {
                        while (costly.test_counters().queued > 8192) {
                            std::this_thread::yield();
                        }
                        const long long start = now_ticks();
                        costly.event(xrfg::BridgeFlightOperation::frame, index, writer, 2, 3);
                        mine.push_back(now_ticks() - start);
                    }
                });
            }
            for (auto& writer : writers) {
                writer.join();
            }
            std::vector<long long> all;
            for (const auto& mine : costs) {
                all.insert(all.end(), mine.begin(), mine.end());
            }
            costly.test_flush();
            const auto counters = costly.test_counters();
            costly.shutdown();
            const double p50 = microseconds(percentile(all, 0.5));
            const double p99 = microseconds(percentile(all, 0.99));
            std::cout << "caller cost (async, " << kThreads << " threads): p50 " << p50
                      << " us, p99 " << p99 << " us, max "
                      << microseconds(*std::max_element(all.begin(), all.end()))
                      << " us; WriteFile " << counters.file_writes << " (callers "
                      << counters.caller_file_writes << ") for " << all.size() << " lines\n";
            require(counters.caller_file_writes == 0 && counters.file_writes > 0,
                "caller cost: a caller wrote the file");
            require(p99 < 20.0, "caller cost: p99 over 20 us");

            const fs::path sync_directory =
                logger_directory("cost-sync", "flush_each_event=1\r\n");
            xrfg::BridgeFlightLogger synchronous;
            synchronous.initialize(sync_directory);
            const fs::path sync_path = synchronous.log_path();
            std::vector<long long> sync_costs;
            for (int index = 0; index < 2000; ++index) {
                const long long start = now_ticks();
                synchronous.event(xrfg::BridgeFlightOperation::frame, index, 9, 2, 3);
                sync_costs.push_back(now_ticks() - start);
            }
            const auto sync_counters = synchronous.test_counters();
            require(sync_counters.caller_file_writes >= 2001 &&
                        read(sync_path).find(" op=frame result=1999 dur_us=0 a=9 b=2 c=3\r\n") !=
                            std::string::npos,
                "flush_each_event=1: lines were not written on the caller's thread");
            synchronous.shutdown();
            std::cout << "caller cost (flush_each_event=1): p50 "
                      << microseconds(percentile(sync_costs, 0.5)) << " us, p99 "
                      << microseconds(percentile(sync_costs, 0.99)) << " us\n";
        }

        // DCS Control (0063): shutdown while 4 threads keep logging: no
        // crash (the Impl is not freed under them), the close record is the
        // file's last line, and nothing is written after it.
        {
            const fs::path directory = logger_directory("shutdown-race", "max_file_mb=256\r\n");
            xrfg::BridgeFlightLogger closing;
            closing.initialize(directory);
            require(closing.enabled(), "shutdown race: logging did not start");
            const fs::path closing_path = closing.log_path();
            std::atomic<bool> running{true};
            std::atomic<long long> logged_after{0};
            std::vector<std::thread> writers;
            for (int writer = 0; writer < 4; ++writer) {
                writers.emplace_back([&, writer] {
                    for (int index = 0; running.load(); ++index) {
                        const bool was_on = closing.enabled();
                        closing.event(xrfg::BridgeFlightOperation::synthesis_pair, index, writer, 7, 7);
                        if (!was_on) {
                            logged_after.fetch_add(1);
                        }
                    }
                });
            }
            Sleep(100);
            closing.shutdown();
            require(!closing.enabled(), "shutdown race: still enabled after shutdown");
            const std::string closed = read(closing_path);
            while (logged_after.load() < 10000) {
                Sleep(1);
            }
            running = false;
            for (auto& writer : writers) {
                writer.join();
            }
            require(read(closing_path) == closed, "shutdown race: a line was written after the close");
            const std::string close_tail = " op=logger result=0 dur_us=0 a=0 b=0 c=0\r\n";
            require(closed.find('\0') == std::string::npos &&
                        closed.size() > close_tail.size() &&
                        closed.compare(closed.size() - close_tail.size(), close_tail.size(), close_tail) == 0,
                "shutdown race: the close record is not the file's last line");
        }

        // DCS Control (0063): the explicit teardown (the last
        // xrDestroyInstance) joins the writer thread; logging goes on on the
        // callers' threads, a resume starts the writer again, and the
        // destructor closes the file with no thread to wait for.
        {
            const fs::path directory = logger_directory("teardown", "");
            fs::path teardown_path;
            {
                xrfg::BridgeFlightLogger teardown;
                teardown.initialize(directory);
                teardown_path = teardown.log_path();
                require(teardown.test_writer_running(), "teardown: no writer thread");
                teardown.event(xrfg::BridgeFlightOperation::synthesis_pair, 1, 11, 0, 0);
                teardown.stop_writer();
                require(!teardown.test_writer_running(), "teardown: the writer thread was not joined");
                require(read(teardown_path).find(" a=11 b=0 c=0\r\n") != std::string::npos,
                    "teardown: a line in the ring was lost at the join");
                const auto before = teardown.test_counters().caller_file_writes;
                teardown.event(xrfg::BridgeFlightOperation::synthesis_pair, 2, 12, 0, 0);
                require(teardown.enabled() &&
                            teardown.test_counters().caller_file_writes > before &&
                            read(teardown_path).find(" a=12 b=0 c=0\r\n") != std::string::npos,
                    "teardown: logging did not go on on the caller's thread");
                teardown.resume_writer();
                require(teardown.test_writer_running(), "teardown: resume did not start the writer");
                const auto synchronous_writes = teardown.test_counters().caller_file_writes;
                teardown.event(xrfg::BridgeFlightOperation::synthesis_pair, 3, 13, 0, 0);
                teardown.test_flush();
                require(read(teardown_path).find(" a=13 b=0 c=0\r\n") != std::string::npos &&
                            teardown.test_counters().caller_file_writes == synchronous_writes,
                    "teardown: the resumed writer did not take the lines");
                teardown.stop_writer();
                require(!teardown.test_writer_running(), "teardown: the second join failed");
            }
            const std::string text = read(teardown_path);
            const std::string close_tail = " op=logger result=0 dur_us=0 a=0 b=0 c=0\r\n";
            require(text.size() > close_tail.size() &&
                        text.compare(text.size() - close_tail.size(), close_tail.size(), close_tail) == 0,
                "teardown: the destructor did not close the log");
            const auto a11 = text.find(" a=11 b=0 c=0\r\n");
            const auto a12 = text.find(" a=12 b=0 c=0\r\n");
            const auto a13 = text.find(" a=13 b=0 c=0\r\n");
            require(a11 < a12 && a12 < a13, "teardown: lines out of order across the switches");
        }

        // DCS Control (0065): the close record at the explicit teardown, one
        // per instance lifetime, with a reopen marker between; the
        // destructor adds none after it; a process ended right after the
        // teardown still has it as its last line. Both modes.
        {
            const std::string close_tail = " op=logger result=0 dur_us=0 a=0 b=0 c=0";
            const auto ends_with_close = [&](const std::string& text) {
                const auto lines = lines_of(text);
                return text.find('\0') == std::string::npos && !lines.empty() &&
                    lines.back().size() > close_tail.size() &&
                    lines.back().compare(lines.back().size() - close_tail.size(),
                        close_tail.size(), close_tail) == 0;
            };
            const auto count_of = [](const std::string& text, const std::string& what) {
                std::size_t count = 0;
                for (auto at = text.find(what); at != std::string::npos; at = text.find(what, at + 1)) {
                    ++count;
                }
                return count;
            };
            const std::string reopen_marker = " op=logger result=0 dur_us=0 a=2 b=" +
                std::to_string(GetCurrentProcessId()) + " c=5\r\n";
            for (const bool synchronous : {false, true}) {
                const fs::path directory = logger_directory(
                    synchronous ? "close-teardown-sync" : "close-teardown",
                    synchronous ? "flush_each_event=1\r\n" : "");
                fs::path close_path;
                std::string after_second;
                {
                    xrfg::BridgeFlightLogger lifetimes;
                    lifetimes.initialize(directory);
                    close_path = lifetimes.log_path();
                    lifetimes.event(xrfg::BridgeFlightOperation::instance_destroy, 0, 21, 0, 0);
                    lifetimes.stop_writer();
                    const std::string first = read(close_path);
                    const auto first_lines = lines_of(first);
                    require(ends_with_close(first) && first_lines.size() >= 2 &&
                                first_lines[first_lines.size() - 2].find(" a=21 b=0 c=0") != std::string::npos &&
                                count_of(first, close_tail) == 1,
                        "close at teardown: the close record is not the last line after the teardown");
                    require(lifetimes.enabled(), "close at teardown: logging stopped at the teardown");
                    // A new instance: the reopen marker, its lines, its own close.
                    lifetimes.resume_writer();
                    lifetimes.event(xrfg::BridgeFlightOperation::instance_create, 0, 22, 0, 0);
                    lifetimes.stop_writer();
                    after_second = read(close_path);
                    const auto close1 = after_second.find(close_tail);
                    const auto reopen = after_second.find(reopen_marker);
                    const auto a22 = after_second.find(" a=22 b=0 c=0\r\n");
                    const auto close2 = after_second.find(close_tail, close1 + 1);
                    require(ends_with_close(after_second) &&
                                count_of(after_second, close_tail) == 2 &&
                                count_of(after_second, " c=5\r\n") == 1 &&
                                close1 < reopen && reopen != std::string::npos &&
                                reopen < a22 && a22 < close2 && close2 != std::string::npos,
                        "close at teardown: two lifetimes did not give close, reopen, close");
                    // A shutdown now adds nothing either.
                    lifetimes.shutdown();
                    require(read(close_path) == after_second,
                        "close at teardown: shutdown wrote a second close record");
                }
                require(read(close_path) == after_second,
                    "close at teardown: the destructor wrote after the explicit close");

                // A line after the teardown: the destructor closes again.
                const fs::path later_directory = logger_directory(
                    synchronous ? "close-later-sync" : "close-later",
                    synchronous ? "flush_each_event=1\r\n" : "");
                fs::path later_path;
                {
                    xrfg::BridgeFlightLogger later;
                    later.initialize(later_directory);
                    later_path = later.log_path();
                    later.stop_writer();
                    later.event(xrfg::BridgeFlightOperation::session_destroy, 0, 23, 0, 0);
                }
                const std::string later_text = read(later_path);
                require(ends_with_close(later_text) && count_of(later_text, close_tail) == 2 &&
                            later_text.find(" a=23 b=0 c=0\r\n") < later_text.rfind(close_tail),
                    "close at teardown: a line after the teardown was not followed by a close");
            }
            // Terminated right after the teardown (DCS's exit): still closed.
            const fs::path directory = logger_directory("close-terminated", "");
            wchar_t exe[32768]{};
            GetModuleFileNameW(nullptr, exe, 32768);
            std::wstring command = L"\"" + std::wstring(exe) + L"\" \"" +
                directory.wstring() + L"\" teardown";
            STARTUPINFOW startup{sizeof(startup)};
            PROCESS_INFORMATION process{};
            require(CreateProcessW(nullptr, command.data(), nullptr, nullptr, FALSE, 0,
                nullptr, nullptr, &startup, &process) != FALSE, "close at teardown: child launch failed");
            const DWORD wait = WaitForSingleObject(process.hProcess, 10000);
            if (wait != WAIT_OBJECT_0) TerminateProcess(process.hProcess, 74);
            DWORD code{};
            GetExitCodeProcess(process.hProcess, &code);
            CloseHandle(process.hThread);
            CloseHandle(process.hProcess);
            require(wait == WAIT_OBJECT_0 && code == 73, "close at teardown: child did not terminate as expected");
            std::string terminated;
            for (const auto& item : fs::directory_iterator(directory)) {
                if (item.path().extension() == ".log") {
                    terminated = read(item.path());
                }
            }
            require(ends_with_close(terminated) &&
                        terminated.find("op=app_wait_frame result=6 dur_us=0 a=11 b=22 c=33") !=
                            std::string::npos,
                "close at teardown: a process terminated after the teardown lost its close record");
        }

        // DCS Control (0063): a wrap whose fresh file cannot be made (here a
        // directory holds its .next name) keeps the older .prev and cuts the
        // log back instead.
        {
            const fs::path directory = logger_directory("rotate-next", "max_file_mb=1\r\n");
            xrfg::BridgeFlightLogger rotating;
            rotating.initialize(directory);
            const fs::path rotate_path = rotating.log_path();
            const fs::path previous_path = rotate_path.parent_path() /
                (rotate_path.stem().wstring() + L".prev" + rotate_path.extension().wstring());
            const fs::path next_path = rotate_path.parent_path() /
                (rotate_path.stem().wstring() + L".next" + rotate_path.extension().wstring());
            for (int written = 0; written < 40000 && !fs::exists(previous_path); ++written) {
                rotating.event(xrfg::BridgeFlightOperation::synthesis_pair, written, 1, 2, 3);
                if (written % 100 == 99) rotating.test_flush();
            }
            rotating.test_flush();
            require(fs::exists(previous_path) && !fs::exists(next_path),
                "rotate next: the first rotation did not happen or left a .next file");
            const std::string kept = read(previous_path);
            fs::create_directory(next_path);
            for (int index = 0; index < 20000; ++index) {
                rotating.event(xrfg::BridgeFlightOperation::synthesis_pair, index, 4, 5, 6);
                if (index % 1000 == 999) rotating.test_flush();
            }
            rotating.test_flush();
            require(rotating.enabled(), "rotate next: logging stopped");
            rotating.shutdown();
            require(read(previous_path) == kept, "rotate next: the older .prev was lost");
            const std::string cut = read(rotate_path);
            require(cut.find(" a=4 b=5 c=6\r\n") != std::string::npos &&
                        cut.find(" a=1 b=2 c=3\r\n") == std::string::npos &&
                        cut.size() <= 1024 * 1024 + 512,
                "rotate next: the log was not cut back");
        }

        // DCS Control (0152): the ring holds a line's fields and the writer
        // thread formats them. Every line must be the text the caller's own
        // thread formatted before 0152, byte for byte, in each thread's order:
        // the reference here is that format, applied on the logging thread to
        // the token begin() returns (sequence, counter) and the thread's own
        // id, with values at the edges of their range. Then a negative result
        // and the synchronous mode (flush_each_event=1), still formatted on
        // the caller.
        {
            const fs::path directory = logger_directory("deferred-format", "max_file_mb=256\r\n");
            xrfg::BridgeFlightLogger deferred;
            deferred.initialize(directory);
            require(deferred.enabled() && deferred.test_writer_running(), "0152: no writer thread");
            const fs::path deferred_path = deferred.log_path();
            LARGE_INTEGER ticks_per_second{};
            QueryPerformanceFrequency(&ticks_per_second);
            const long long origin = deferred.test_origin_counter();
            require(origin != 0, "0152: no origin");
            // The pre-0152 format_line, as it ran on the caller's thread.
            const auto reference = [&](std::uint64_t sequence, long long counter, char phase,
                                       const char* operation, long long result,
                                       unsigned long long duration, unsigned long long a,
                                       unsigned long long b, unsigned long long c) {
                std::array<char, 384> text{};
                const double elapsed_ms = static_cast<double>(counter - origin) * 1000.0 /
                    static_cast<double>(ticks_per_second.QuadPart);
                const int length = std::snprintf(text.data(), text.size(),
                    "seq=%llu ms=%.3f tid=%lu phase=%c op=%s result=%lld dur_us=%llu "
                    "a=%llu b=%llu c=%llu\r\n",
                    static_cast<unsigned long long>(sequence), elapsed_ms,
                    static_cast<unsigned long>(GetCurrentThreadId()), phase, operation,
                    result, duration, a, b, c);
                return length > 2 ? std::string(text.data(), static_cast<std::size_t>(length) - 2)
                                  : std::string("0152: reference format failed");
            };
            constexpr int kThreads = 4;
            constexpr int kLines = 20000;
            std::vector<std::vector<std::string>> expected(kThreads);
            std::vector<DWORD> thread_ids(kThreads);
            std::vector<std::thread> writers;
            for (int writer = 0; writer < kThreads; ++writer) {
                writers.emplace_back([&, writer] {
                    auto& mine = expected[static_cast<std::size_t>(writer)];
                    mine.reserve(kLines);
                    thread_ids[static_cast<std::size_t>(writer)] = GetCurrentThreadId();
                    for (int index = 0; index < kLines; ++index) {
                        while (deferred.test_counters().queued > 8192) {
                            std::this_thread::yield();
                        }
                        const unsigned long long a = ~0ull - static_cast<unsigned long long>(index);
                        const unsigned long long b = static_cast<unsigned long long>(writer);
                        const unsigned long long c = static_cast<unsigned long long>(index) * 0x9E3779B97F4A7C15ull;
                        const auto token = deferred.begin(
                            xrfg::BridgeFlightOperation::synthesis_frame_start_wait, a, b, c);
                        mine.push_back(reference(token.sequence, token.start_counter, 'B',
                            "synthesis_frame_start_wait", 0, 0, a, b, c));
                    }
                });
            }
            for (auto& writer : writers) {
                writer.join();
            }
            deferred.event(xrfg::BridgeFlightOperation::frame, -5, 7, 8, 9);
            const auto counters = deferred.test_counters();
            require(counters.dropped == 0 && counters.oversized == 0 && counters.caller_file_writes == 0,
                "0152: lines dropped, oversized or written by a caller");
            deferred.shutdown();
            const auto lines = lines_of(read(deferred_path));
            require(lines.size() == static_cast<std::size_t>(kThreads) * kLines + 3,
                "0152: the line count is wrong");
            std::unordered_map<std::string, std::size_t> at;
            at.reserve(lines.size());
            for (std::size_t index = 0; index < lines.size(); ++index) {
                require(at.emplace(lines[index], index).second, "0152: a line is doubled");
            }
            for (int writer = 0; writer < kThreads; ++writer) {
                std::size_t previous = 0;
                bool first = true;
                for (const auto& line : expected[static_cast<std::size_t>(writer)]) {
                    const auto found = at.find(line);
                    require(found != at.end(), "0152: a line differs from the caller's own formatting");
                    require(first || found->second > previous, "0152: a thread's lines are out of order");
                    previous = found->second;
                    first = false;
                }
            }
            bool negative = false;
            for (const auto& line : lines) {
                const auto tid = static_cast<DWORD>(field(line, " tid="));
                if (line.find(" op=synthesis_frame_start_wait ") != std::string::npos) {
                    require(std::find(thread_ids.begin(), thread_ids.end(), tid) != thread_ids.end(),
                        "0152: a caller's line carries another thread's id");
                }
                if (line.find(" op=frame result=-5 dur_us=0 a=7 b=8 c=9") != std::string::npos) {
                    negative = tid == GetCurrentThreadId();
                }
            }
            require(negative, "0152: the negative result or its thread id is wrong");

            // The synchronous mode formats on the caller, as before.
            const fs::path sync_directory =
                logger_directory("deferred-format-sync", "flush_each_event=1\r\n");
            xrfg::BridgeFlightLogger synchronous;
            synchronous.initialize(sync_directory);
            const long long sync_origin = synchronous.test_origin_counter();
            const auto sync_token = synchronous.begin(
                xrfg::BridgeFlightOperation::synthesis_pair, ~0ull, 0, 1);
            std::array<char, 384> text{};
            std::snprintf(text.data(), text.size(),
                "seq=%llu ms=%.3f tid=%lu phase=B op=synthesis_pair result=0 dur_us=0 "
                "a=18446744073709551615 b=0 c=1\r\n",
                static_cast<unsigned long long>(sync_token.sequence),
                static_cast<double>(sync_token.start_counter - sync_origin) * 1000.0 /
                    static_cast<double>(ticks_per_second.QuadPart),
                static_cast<unsigned long>(GetCurrentThreadId()));
            const fs::path sync_path = synchronous.log_path();
            require(synchronous.test_counters().caller_file_writes >= 2 &&
                        read(sync_path).find(text.data()) != std::string::npos,
                "0152: the synchronous line differs");
            synchronous.shutdown();
            std::cout << "0152: " << lines.size()
                      << " lines formatted by the writer thread, identical to the callers' own formatting\n";
        }

        // DCS Control (0154): the writer thread sleeps until a drain is due
        // instead of waking every 10 ms. Idle: about one wake-up per 100 ms
        // (the 10 ms poll made ~200 in 2 s). A line still reaches the file
        // within the flush interval with nobody asking. A burst of 512 lines
        // (kFlushSlots) wakes it at once, as the poll found it within 10 ms:
        // drained well before the 100 ms interval would have (best of three,
        // each right after a drain). Every line in the file, in order, is
        // checked by the stress, backpressure and 0152 tests above.
        {
            const fs::path directory = logger_directory("writer-wakes", "");
            xrfg::BridgeFlightLogger sleeper;
            sleeper.initialize(directory);
            require(sleeper.test_writer_running(), "0154: no writer thread");
            const fs::path sleeper_path = sleeper.log_path();
            sleeper.test_flush();
            const auto wakes_before = sleeper.test_counters().writer_wakes;
            Sleep(2000);
            const auto idle_wakes = sleeper.test_counters().writer_wakes - wakes_before;
            require(idle_wakes >= 5 && idle_wakes <= 40,
                ("0154: idle writer wake-ups in 2 s: " + std::to_string(idle_wakes)).c_str());
            sleeper.event(xrfg::BridgeFlightOperation::frame, 41, 1, 2, 3);
            const auto line_at = now_ticks();
            bool landed = false;
            while (!landed && microseconds(now_ticks() - line_at) < 2'000'000.0) {
                landed = read(sleeper_path).find(" op=frame result=41 dur_us=0 a=1 b=2 c=3\r\n") !=
                    std::string::npos;
                if (!landed) Sleep(5);
            }
            const double landed_ms = microseconds(now_ticks() - line_at) / 1000.0;
            require(landed, "0154: a line never reached the file without a flush request");
            double best_burst_ms = 1e9;
            for (int attempt = 0; attempt < 3 && best_burst_ms >= 50.0; ++attempt) {
                sleeper.test_flush();
                const auto burst_at = now_ticks();
                for (int index = 0; index < 512; ++index) {
                    sleeper.event(xrfg::BridgeFlightOperation::synthesis_pair, index, 5, 6, 7);
                }
                while (sleeper.test_counters().queued != 0 &&
                       microseconds(now_ticks() - burst_at) < 2'000'000.0) {
                    std::this_thread::yield();
                }
                best_burst_ms = std::min(best_burst_ms, microseconds(now_ticks() - burst_at) / 1000.0);
            }
            require(best_burst_ms < 50.0,
                ("0154: a 512-line burst waited for the interval: " + std::to_string(best_burst_ms) + " ms").c_str());
            sleeper.shutdown();
            std::cout << "0154: idle writer " << idle_wakes << " wake-ups in 2 s; a lone line in the file after "
                      << landed_ms << " ms; a 512-line burst drained in " << best_burst_ms << " ms\n";
        }

        std::cout << "Bridge flight logger tests passed.\n";
        return 0;
    } catch (const std::exception& exception) {
        std::cerr << "Test failure: " << exception.what() << '\n';
        return 1;
    }
}
