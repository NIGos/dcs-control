// Offline tests of the high-rate gaze sampler's ring (gaze_ring.hpp; code review 2026-12-11, 01). Portable C++17 with
// no Windows calls, so it also builds with -fsanitize=thread where ThreadSanitizer exists.
//   - single thread: order, the partial and full-ring cases, the loss count, no allocation once the vector is sized;
//   - stress: one writer at varying rates (flat out, bursts, about 500 Hz) and a reader that drains continuously and now
//     and then stalls until the writer is more than a whole ring ahead, for rings of 4, 8, 64 and 1024 entries. Every
//     entry carries its number in each field, so a torn copy shows; every drain must return a contiguous run, oldest
//     first, newer than the last drain, and the reported loss must account exactly for the gap.
// Exit 0: every check passed. Not a timing test: no verdict depends on wall-clock time.
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <thread>
#include <vector>

#include "gaze_ring.hpp"

namespace gr = pupil_shift::gaze_ring;

static int failures = 0;
static long long checks = 0;
static void check(bool ok, const char* what, double a = 0, double b = 0) {
    ++checks;
    if (!ok && ++failures <= 40) std::printf("FAIL %s (%.17g vs %.17g)\n", what, a, b);
}

// Entry k: every field derived from k (exact in float up to 2^24, in double up to 2^53).
static gr::Sample make(std::uint64_t k) {
    gr::Sample s;
    const std::uint64_t m = k & 0xFFFFFF;
    s.time = static_cast<double>(k) + 1.0;
    s.tan[0][0] = static_cast<float>(m);
    s.tan[0][1] = -static_cast<float>(m);
    s.tan[1][0] = static_cast<float>((m * 7) & 0xFFFFFF);
    s.tan[1][1] = static_cast<float>(0xFFFFFF - m);
    s.valid = (k % 3) != 0;
    return s;
}
static bool intact(const gr::Sample& s, std::uint64_t& k) {
    if (!(s.time >= 1.0)) return false;
    k = static_cast<std::uint64_t>(s.time - 1.0);
    const gr::Sample e = make(k);
    return e.time == s.time && e.tan[0][0] == s.tan[0][0] && e.tan[0][1] == s.tan[0][1] && e.tan[1][0] == s.tan[1][0] &&
           e.tan[1][1] == s.tan[1][1] && e.valid == s.valid;
}

template <std::uint64_t N>
static void single_thread_tests() {
    auto ring = std::make_unique<gr::Ring<N>>();
    std::vector<gr::Sample> out;
    std::uint64_t k = 0;
    // Empty.
    check(ring->drain(out) == 0 && out.empty(), "empty drain");
    // A few, then up to one less than the ring: all of them, in order.
    for (int i = 0; i < 3; ++i) ring->push(make(k++));
    check(ring->drain(out) == 0 && out.size() == 3, "three entries", static_cast<double>(out.size()), 3);
    for (std::uint64_t i = 0; i < N - 1; ++i) ring->push(make(k++));
    check(ring->drain(out) == 0 && out.size() == N - 1, "N-1 entries", static_cast<double>(out.size()), static_cast<double>(N - 1));
    std::uint64_t got = 0;
    check(!out.empty() && intact(out.front(), got) && got == 3, "N-1 first", static_cast<double>(got), 3);
    // Exactly a ring behind: the oldest is dropped (its slot is the one the writer would take next), as before the seqlock.
    for (std::uint64_t i = 0; i < N; ++i) ring->push(make(k++));
    std::uint64_t lost = ring->drain(out);
    check(lost == 1 && out.size() == N - 1, "a full ring: N-1 kept", static_cast<double>(out.size()), static_cast<double>(N - 1));
    check(!out.empty() && intact(out.back(), got) && got == k - 1, "a full ring: newest last", static_cast<double>(got), static_cast<double>(k - 1));
    // Three rings behind: the newest N-1, the rest counted lost.
    for (std::uint64_t i = 0; i < 3 * N + 5; ++i) ring->push(make(k++));
    lost = ring->drain(out);
    check(lost == 2 * N + 6 && out.size() == N - 1, "three rings: loss", static_cast<double>(lost), static_cast<double>(2 * N + 6));
    bool order = true;
    for (std::size_t i = 0; i < out.size(); ++i) {
        std::uint64_t x = 0;
        order = order && intact(out[i], x) && x == k - (N - 1) + i;
    }
    check(order, "three rings: intact and in order");
    // skip_to_head: nothing older comes back.
    for (int i = 0; i < 7; ++i) ring->push(make(k++));
    ring->skip_to_head();
    ring->push(make(k++));
    check(ring->drain(out) == 0 && out.size() == 1 && intact(out[0], got) && got == k - 1, "skip_to_head");
    check(ring->rejected() == 0, "no rejection without a concurrent writer", static_cast<double>(ring->rejected()), 0);
    // No allocation once the vector has held N entries (the render thread's thread_local vector).
    out.reserve(N);
    const auto* data = out.data();
    for (int r = 0; r < 5; ++r) {
        for (std::uint64_t i = 0; i < 2 * N; ++i) ring->push(make(k++));
        ring->drain(out);
    }
    check(out.data() == data && out.capacity() >= N, "no reallocation");
}

enum class Rate { flat_out, bursts, about_500hz, mixed };
static const char* rate_name(Rate r) {
    switch (r) {
        case Rate::flat_out: return "flat out";
        case Rate::bursts: return "bursts";
        case Rate::about_500hz: return "~500 Hz";
        default: return "mixed";
    }
}

struct StressResult { std::uint64_t written{}, drained{}, lost{}, drains{}, stalls{}, rejected{}; };

template <std::uint64_t N>
static StressResult stress(Rate rate, int stalls, std::uint64_t seed) {
    auto ring = std::make_unique<gr::Ring<N>>();
    std::atomic<bool> run{true};
    std::atomic<std::uint64_t> written{0};
    std::thread writer([&] {
        std::uint64_t k = 0, x = seed | 1;
        // Paced by spinning on the clock (with yields): a sleep is 15.6 ms at the default Windows timer resolution.
        const auto pace = [](std::chrono::microseconds us) {
            const auto until = std::chrono::steady_clock::now() + us;
            while (std::chrono::steady_clock::now() < until) std::this_thread::yield();
        };
        while (run.load(std::memory_order_relaxed)) {
            ring->push(make(k++));
            written.store(k, std::memory_order_relaxed);
            x ^= x << 13; x ^= x >> 7; x ^= x << 17;
            Rate r = rate;
            if (r == Rate::mixed) {
                // Phases of 256 entries: flat out, bursts, then 100 us apart.
                r = static_cast<Rate>((k >> 8) % 3);
                if (r == Rate::about_500hz) { pace(std::chrono::microseconds(100)); continue; }
            }
            if (r == Rate::bursts && (x & 63) == 0) std::this_thread::yield();
            if (r == Rate::about_500hz) pace(std::chrono::microseconds(2000));
        }
    });
    StressResult res;
    std::vector<gr::Sample> out;
    out.reserve(N);
    std::uint64_t expected_next = 0;  // the reader's tail: the number of the next entry it should see
    std::uint64_t x = seed * 0x9E3779B97F4A7C15ull + 1;
    int stalled = 0;
    const auto drain_and_check = [&] {
        const std::uint64_t lost = ring->drain(out);
        ++res.drains;
        res.lost += lost;
        res.drained += out.size();
        bool ok = true;
        std::uint64_t prev = 0;
        for (std::size_t i = 0; i < out.size(); ++i) {
            std::uint64_t k = 0;
            if (!intact(out[i], k)) { ok = false; check(false, "torn entry", out[i].time, out[i].tan[1][1]); break; }
            if (i == 0) check(k == expected_next + lost, "first entry follows the loss", static_cast<double>(k), static_cast<double>(expected_next + lost));
            else if (k != prev + 1) { ok = false; check(false, "entries contiguous and in order", static_cast<double>(k), static_cast<double>(prev + 1)); break; }
            prev = k;
        }
        if (ok) ++checks;
        expected_next += lost + out.size();
    };
    while (stalled < stalls) {
        x ^= x << 13; x ^= x >> 7; x ^= x << 17;
        if ((x & 7) == 0) {
            // Stall until the writer is more than a whole ring (plus a random part of one) ahead.
            const std::uint64_t target = expected_next + N + 1 + (x >> 8) % (N + 1);
            while (written.load(std::memory_order_relaxed) < target) std::this_thread::yield();
            ++stalled;
            ++res.stalls;
            const std::uint64_t before = res.lost;
            drain_and_check();
            check(res.lost > before, "a stall of more than a ring loses entries", static_cast<double>(res.lost - before), 1);
            check(out.size() <= N - 1, "at most N-1 after a stall", static_cast<double>(out.size()), static_cast<double>(N - 1));
        } else {
            drain_and_check();
            if ((x & 0x30) == 0) std::this_thread::yield();
        }
    }
    run.store(false);
    writer.join();
    res.written = written.load();
    drain_and_check();
    check(expected_next == res.written, "every entry drained or counted lost", static_cast<double>(expected_next), static_cast<double>(res.written));
    check(res.drained + res.lost == res.written, "drained + lost = written", static_cast<double>(res.drained + res.lost), static_cast<double>(res.written));
    res.rejected = ring->rejected();
    return res;
}

template <std::uint64_t N>
static std::uint64_t stress_all(int rounds, int stalls) {
    std::uint64_t rejected = 0;
    for (Rate rate : {Rate::flat_out, Rate::bursts, Rate::mixed, Rate::about_500hz}) {
        StressResult total;
        const int r_count = rate == Rate::about_500hz ? 1 : rounds;
        const int s_count = rate == Rate::about_500hz ? (N <= 64 ? 3 : 1) : stalls;
        for (int r = 0; r < r_count; ++r) {
            const StressResult s = stress<N>(rate, s_count, 0x1234567ull * (r + 1) + N);
            total.written += s.written; total.drained += s.drained; total.lost += s.lost; total.drains += s.drains;
            total.stalls += s.stalls; total.rejected += s.rejected;
        }
        rejected += total.rejected;
        std::printf("ring %4llu %-8s: %d round(s), %llu written, %llu drained, %llu lost, %llu drains, %llu stalls, %llu rejected by seq\n",
                    static_cast<unsigned long long>(N), rate_name(rate), r_count, static_cast<unsigned long long>(total.written),
                    static_cast<unsigned long long>(total.drained), static_cast<unsigned long long>(total.lost),
                    static_cast<unsigned long long>(total.drains), static_cast<unsigned long long>(total.stalls),
                    static_cast<unsigned long long>(total.rejected));
    }
    return rejected;
}

// The reader's cost per drained entry, one thread (informational; no verdict).
static void drain_cost() {
    auto ring = std::make_unique<gr::Ring<1024>>();
    std::vector<gr::Sample> out;
    out.reserve(1024);
    std::uint64_t k = 0, n = 0;
    const auto t0 = std::chrono::steady_clock::now();
    for (int r = 0; r < 2000; ++r) {
        for (int i = 0; i < 10; ++i) ring->push(make(k++));  // about one frame at 500 Hz and 45 fps
        ring->drain(out);
        n += out.size();
    }
    const double ns = std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - t0).count();
    std::printf("cost: %.1f ns per pushed and drained entry (%llu entries, 10 per drain)\n", ns / static_cast<double>(n),
                static_cast<unsigned long long>(n));
}

int main(int argc, char** argv) {
    const int rounds = argc > 1 ? std::atoi(argv[1]) : 20;
    const int stalls = argc > 2 ? std::atoi(argv[2]) : 50;
    single_thread_tests<4>();
    single_thread_tests<8>();
    single_thread_tests<1024>();
    std::uint64_t small_rejected = stress_all<4>(rounds, stalls);
    small_rejected += stress_all<8>(rounds, stalls);
    stress_all<64>(rounds, stalls);
    stress_all<1024>(rounds / 4 > 0 ? rounds / 4 : 1, stalls / 5 > 0 ? stalls / 5 : 1);
    // With 4- and 8-entry rings and a writer flat out, the writer reuses slots during the reader's copy: the sequence check
    // must have rejected some (else the stress did not reach the race it is there for).
    check(small_rejected > 0, "the sequence check rejected reused slots", static_cast<double>(small_rejected), 1);
    drain_cost();
    std::printf("%lld checks, %d failure(s)\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
