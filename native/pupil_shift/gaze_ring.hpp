// The high-rate gaze sampler's ring (pupil_shift_layer.cpp, pvr_hook): one writer thread (poll_main) that never
// blocks, one reader at a time (drain, under the caller's lock). Kept free of Windows calls so gaze_ring_tests can run
// it offline, also under ThreadSanitizer.
//
// Every slot has its own sequence counter (a seqlock, as head_pose_shm.h). Entry h (0-based) is written into slot
// h % N: seq = 2h + 1 (odd, being written), the fields, seq = 2h + 2 (even, complete), then head = h + 1. The fields are
// atomic words, so a slot the writer reuses while the reader copies it is a race-free read whose result the sequence
// check then rejects: the reader keeps entry i only when seq read 2i + 2 before and after the copy. The fields are
// stored with release and loaded with acquire instead of standalone fences: a reader that loads any field of a newer
// entry then also sees that entry's odd seq on its second load (and ThreadSanitizer, which does not model fences, can
// check it). A rejected entry is lost with every older one (the reader fell a whole ring behind), so what drain returns
// is always the newest contiguous run, oldest first, every entry intact. On x64 every access here is a plain load or
// store; the reader adds two loads of seq per entry.
#pragma once

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

namespace pupil_shift::gaze_ring {

struct Sample { double time{}; float tan[2][2]{}; bool valid{}; };

template <std::uint64_t N>
class Ring {
    static_assert(N >= 2, "ring size");
    static_assert(std::atomic<std::uint64_t>::is_always_lock_free, "atomics");

public:
    // The writer (one thread at a time; a new writer starts only after the previous one has ended). Never blocks.
    void push(const Sample& s) noexcept {
        const std::uint64_t h = head_.load(std::memory_order_relaxed);
        Slot& slot = slots_[h % N];
        slot.seq.store(2 * h + 1, std::memory_order_relaxed);
        std::uint64_t w[kWords];
        pack(s, w);
        // Release: a reader that sees any of the new fields also sees the odd seq stored before them.
        for (std::size_t k = 0; k < kWords; ++k) slot.word[k].store(w[k], std::memory_order_release);
        slot.seq.store(2 * h + 2, std::memory_order_release);
        head_.store(h + 1, std::memory_order_release);
    }

    // The reader's side; the caller serializes these (pvr_hook takes sample_mutex).
    // Skips everything written so far (a new sampler starts from now).
    void skip_to_head() noexcept { tail_ = head_.load(std::memory_order_acquire); }

    // The entries since the last call, oldest first. A reader that fell more than the ring behind loses the oldest:
    // those already overwritten before the copy, any the writer reuses during the copy (the sequence check), and, as
    // before the seqlock, those whose slots the writer may have reached by the end of the copy. Returns how many were
    // lost. `out` keeps its capacity: no allocation once it has held N entries.
    std::uint64_t drain(std::vector<Sample>& out) {
        out.clear();
        const std::uint64_t head = head_.load(std::memory_order_acquire);
        std::uint64_t lost = 0;
        if (head - tail_ > N) { lost = head - tail_ - N; tail_ = head - N; }
        std::uint64_t first = tail_;  // the index of out[0]
        for (std::uint64_t i = tail_; i < head; ++i) {
            Sample s;
            if (read(i, s)) {
                out.push_back(s);
            } else {
                ++rejected_;
                lost += out.size() + 1;
                out.clear();
                first = i + 1;
            }
        }
        // Entries whose slots the writer may have reached meanwhile, including the slot it may be writing now (it writes
        // entry `after` before publishing after + 1, and that slot aliases entry after - N): dropped too, as before.
        const std::uint64_t after = head_.load(std::memory_order_acquire);
        if (after + 1 - first > N) {
            const std::uint64_t drop = std::min<std::uint64_t>(out.size(), after + 1 - first - N);
            out.erase(out.begin(), out.begin() + static_cast<std::ptrdiff_t>(drop));
            lost += drop;
        }
        tail_ = head;
        return lost;
    }

    std::uint64_t head() const noexcept { return head_.load(std::memory_order_acquire); }
    // Entries the sequence check rejected so far (reader's count, for the tests).
    std::uint64_t rejected() const noexcept { return rejected_; }

private:
    static constexpr std::size_t kWords = 4;
    struct Slot {
        std::atomic<std::uint64_t> seq{0};  // 0: never written; 2h + 1 while entry h is written, 2h + 2 once complete
        std::atomic<std::uint64_t> word[kWords]{};
    };

    static void pack(const Sample& s, std::uint64_t (&w)[kWords]) noexcept {
        std::memcpy(&w[0], &s.time, 8);
        std::memcpy(&w[1], &s.tan[0][0], 8);
        std::memcpy(&w[2], &s.tan[1][0], 8);
        w[3] = s.valid ? 1u : 0u;
    }
    static void unpack(const std::uint64_t (&w)[kWords], Sample& s) noexcept {
        std::memcpy(&s.time, &w[0], 8);
        std::memcpy(&s.tan[0][0], &w[1], 8);
        std::memcpy(&s.tan[1][0], &w[2], 8);
        s.valid = w[3] != 0;
    }

    // Entry i, if its slot still holds it complete and was not rewritten during the copy.
    bool read(std::uint64_t i, Sample& s) const noexcept {
        const Slot& slot = slots_[i % N];
        const std::uint64_t want = 2 * i + 2;
        if (slot.seq.load(std::memory_order_acquire) != want) return false;
        std::uint64_t w[kWords];
        // Acquire: the second load of seq stays after the copy, and sees the odd seq of any newer entry copied from.
        for (std::size_t k = 0; k < kWords; ++k) w[k] = slot.word[k].load(std::memory_order_acquire);
        if (slot.seq.load(std::memory_order_relaxed) != want) return false;
        unpack(w, s);
        return true;
    }

    Slot slots_[N]{};
    std::atomic<std::uint64_t> head_{0};
    std::uint64_t tail_{0};       // the reader's
    std::uint64_t rejected_{0};   // the reader's
};

}  // namespace pupil_shift::gaze_ring
