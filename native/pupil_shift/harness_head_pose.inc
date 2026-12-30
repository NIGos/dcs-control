// The head pose feed under a fake runtime, end to end. Included by pupil_shift_harness.cpp.
void head_pose_scenarios(const fs::path& dll, const fs::path& out) {
    const XrTime frame_ns = 11'111'111;
    const std::uint32_t pid = GetCurrentProcessId();
    std::array<XrView, 4> views{};
    std::uint32_t n{};

    // Off (no [HeadPose] key, the default): no mapping, no VIEW space, no runtime call, no extension added.
    if (mine("head_pose_off")) {
        fake = Fake{};
        fake.pose = pose_slow;
        fake.time_offered = true;
        HpRun r;
        if (hp_start(dll, out, "head_pose_off", -1, r)) {
            for (int i = 1; i <= 200; ++i) hp_locate(r, t0 + i * frame_ns, views, n);
            HpView v;
            CHECK(!v.open(r.suffix), "off: no shared memory exists", 0, 0, -1);
            CHECK(fake.view_spaces_created == 0 && fake.view_locates == 0, "off: no VIEW space, no locate", fake.view_spaces_created, fake.view_locates, -1);
            CHECK(!time_enabled(), "off: the time extension is not added", 0, 0, -1);
            const std::string log = hp_finish(r);
            CHECK(contains(log, "head pose: off (PupilShift.ini [HeadPose] Publish=0)") && !contains(log, "head pose: publishing"), "off: log line", 0, 0, -1);
        }
    }

    // A runtime that lists the eye gaze but refuses it at instance creation, with the time extension offered and
    // asked for: the refusal does not say which extension it was; only the eye gaze is dropped, the head pose keeps its
    // display time in QPC.
    if (mine("head_pose_gaze_refused")) {
        fake = Fake{};
        fake.pose = pose_slow;
        fake.time_offered = true;
        fake.xr_offered = true;
        fake.xr_refused = true;
        hp_eye_gaze = true;
        HpRun r;
        if (hp_start(dll, out, "head_pose_gaze_refused", 1, r)) {
            CHECK(time_enabled() && !gaze_enabled(), "gaze refused: the instance keeps the time extension, without the eye gaze",
                time_enabled(), gaze_enabled(), -1);
            for (int i = 1; i <= 3; ++i) hp_locate(r, t0 + i * frame_ns, views, n);
            const std::string log = hp_finish(r);
            CHECK(contains(log, "head pose: publishing (display time in QPC: yes, extension added by the layer)"),
                "gaze refused: the head pose publishes with the display time in QPC", 0, 0, -1);
        }
        hp_eye_gaze = false;
    }

    // On: one entry per new display time (a repeated or older time adds none), the VIEW space's pose for it and the head
    // at the call, through the extension the layer added; the views DCS gets are the runtime's. A runtime that knows the
    // head for the display time alone, or tells no clock: that pose, its velocities and its time.
    struct OnCase { const char* name; bool clock; Fake::Times times; };
    for (const auto& [case_name, clock, times] : {OnCase{"head_pose_on", true, Fake::Times::every}, OnCase{"head_pose_no_qpc", false, Fake::Times::every},
             OnCase{"head_pose_call_unknown", true, Fake::Times::refuses_others}, OnCase{"head_pose_call_clamped", true, Fake::Times::clamps_others}}) {
        if (!mine(case_name)) continue;
        fake = Fake{};
        fake.pose = pose_slow;
        fake.time_offered = clock;
        fake.times = times;
        const bool at_call = clock && times == Fake::Times::every;
        HpRun r;
        if (!hp_start(dll, out, case_name, 1, r)) continue;
        HpView v;
        std::uint64_t expected = 0;
        unsigned mismatches = 0, count_errors = 0, view_changes = 0, qpc_errors = 0;
        XrTime newest = 0;
        for (int i = 1; i <= 300; ++i) {
            XrTime t = t0 + i * frame_ns;
            int repeats = 1;
            if (i % 3 == 0) repeats = 2;        // DCS locates the same display time again
            if (i % 50 == 0) t -= 3 * frame_ns;  // an older display time after a newer one
            for (int k = 0; k < repeats; ++k) {
                const std::int64_t before = hp_qpc();
                CHECK(XR_SUCCEEDED(hp_locate(r, t, views, n)) && n == 2, "on: xrLocateViews", 0, 0, -1);
                const std::int64_t after = hp_qpc();
                if (!v.block && !v.open(r.suffix)) { fail("on: the layer created the shared memory"); break; }
                const bool fresh = t > newest;
                if (fresh) { ++expected; newest = t; }
                if (v.block->writeCount != expected) ++count_errors;
                hp::Entry e{};
                if (fresh) {
                    if (!hp::ReadLatest(v.block, e) || e.displayTime != t || e.frame != expected ||
                        !(at_call ? hp_matches_call(e, pose_slow) && (e.flags | kVelocities) == kAllFlags : hp_matches(e, pose_slow, clock) && e.flags == kAllFlags))
                        ++mismatches;
                    if (e.qpcLocate < before || e.qpcLocate > after) ++qpc_errors;
                }
                // Publishing reads the views only: DCS gets exactly the runtime's.
                std::array<XrView, 4> truth{};
                XrViewState st{XR_TYPE_VIEW_STATE};
                XrViewLocateInfo li{XR_TYPE_VIEW_LOCATE_INFO};
                li.displayTime = t;
                std::uint32_t tn{};
                head_views(&li, &st, 4, &tn, truth.data());
                for (int eye = 0; eye < 2; ++eye)
                    if (!bitwise_equal(views[eye].pose, truth[eye].pose) || !bitwise_equal(views[eye].fov, truth[eye].fov)) ++view_changes;
            }
        }
        CHECK(count_errors == 0, "on: exactly one entry per new display time", count_errors, 0, -1);
        CHECK(mismatches == 0, "on: each entry is the VIEW pose of its display time, with the head at the call or the runtime's velocities", mismatches, 0, -1);
        CHECK(qpc_errors == 0, "on: qpcLocate is taken during the call", qpc_errors, 0, -1);
        CHECK(view_changes == 0, "on: the views DCS gets are the runtime's, bit for bit", view_changes, 0, -1);
        if (v.block) {
            CHECK(v.block->magic == hp::kMagic && v.block->version == hp::kVersion && v.block->writerPid == pid && v.block->qpcFrequency == fake.qpc_frequency,
                "on: block header", v.block->writerPid, pid, -1);
            CHECK(v.block->writerFlags == (clock ? hp::writer_flags::qpc_display : 0u), "on: writer flags say whether qpcDisplay is known",
                v.block->writerFlags, clock, -1);
            // The audio module's path: the newest pose predicted 20 ms ahead.
            hp::ReaderLimits limits;
            limits.expectedPid = pid;
            hp::PredictedPose p;
            CHECK(hp::ReadPredicted(v.block, hp_qpc(), hp_qpc() + fake.qpc_frequency / 50, limits, p) == hp::PoseStatus::kOk && p.rotated && p.translated,
                "on: the reader predicts from the newest entry", 0, 0, -1);
            hp::Entry used{};
            CHECK(hp::ReadUsed(v.block, newest - frame_ns, limits, used) == hp::PoseStatus::kOk && used.displayTime == newest - frame_ns, "on: the reader finds a used display time", 0, 0, -1);
        }
        const auto time_count = std::count(fake.enabled.begin(), fake.enabled.end(), std::string(XR_KHR_WIN32_CONVERT_PERFORMANCE_COUNTER_TIME_EXTENSION_NAME));
        CHECK(time_count == (clock ? 1 : 0), "on: the time extension added once when offered, else not", static_cast<double>(time_count), clock, -1);
        CHECK(fake.view_spaces_created == 1 && fake.view_wrong == 0, "on: one VIEW space, located in DCS's base space", fake.view_spaces_created, fake.view_wrong, -1);
        CHECK(fake.locate_space_calls == 0, "on: no other space located (no eye gaze here)", fake.locate_space_calls, 0, -1);
        const std::string log = hp_finish(r);
        CHECK(fake.view_spaces_destroyed == 1 && fake.view_space == XR_NULL_HANDLE, "on: the VIEW space is destroyed with the session", fake.view_spaces_destroyed, 1, -1);
        CHECK(contains(log, "head pose: VIEW space created") && contains(log, "head pose: shared memory"), "on: log VIEW space and shared memory", 0, 0, -1);
        CHECK(contains(log, clock ? "head pose: publishing (display time in QPC: yes, extension added by the layer)"
                                          : "head pose: publishing (display time in QPC: no, the runtime does not offer the extension)"), "on: log publishing", 0, 0, -1);
        // The once-a-second stats line counts gaze samples "refused as implausible": a slow run (a loaded machine) writes
        // one, and its counter is not a refusal of the head pose.
        std::string refusals = log;
        for (const char* counter : {"refused as implausible", "last refused"})
            for (std::size_t at; (at = refusals.find(counter)) != std::string::npos;) refusals.erase(at, std::strlen(counter));
        CHECK(!contains(refusals, "refused") && !contains(refusals, "FAILED"), "on: nothing refused or failed in the log", 0, 0, -1);
    }

    // The VIEW space never locates: the head from the eye views (from_views), velocity derived from the previous entry.
    if (mine("head_pose_from_views")) {
        fake = Fake{};
        fake.pose = pose_slow;
        fake.time_offered = true;
        fake.view_fails = true;
        HpRun r;
        if (hp_start(dll, out, "head_pose_from_views", 1, r)) {
            HpView v;
            unsigned bad = 0, bad_velocity = 0;
            double worst_deg = 0, worst_mm = 0;
            for (int i = 1; i <= 120; ++i) {
                const XrTime t = t0 + i * frame_ns;
                hp_locate(r, t, views, n);
                if (!v.block && !v.open(r.suffix)) { fail("from views: shared memory"); break; }
                hp::Entry e{};
                if (!hp::ReadLatest(v.block, e) || e.displayTime != t) { ++bad; continue; }
                hp::Quat q; hp::Vec3 p, w, lv;
                pose_slow(t, q, p, w, lv);
                namespace ef = hp::entry_flags;
                const std::uint32_t want = ef::orientation_valid | ef::position_valid | ef::orientation_tracked | ef::position_tracked | ef::from_views |
                    (i > 1 ? ef::angular_velocity_valid | ef::linear_velocity_valid : 0u);
                if (e.flags != want || e.qpcDisplay != qpc_of(t)) ++bad;
                worst_deg = std::max(worst_deg, quat_angle(hp::OrientationOf(e), q) * 57.29578);
                worst_mm = std::max(worst_mm, 1000.0 * std::sqrt((e.position[0] - p.x) * (e.position[0] - p.x) + (e.position[1] - p.y) * (e.position[1] - p.y) +
                    (e.position[2] - p.z) * (e.position[2] - p.z)));
                if (i > 1 && (std::fabs(e.angularVelocity[1] - w.y) > 0.01 || std::fabs(e.linearVelocity[0] - lv.x) > 0.005)) ++bad_velocity;
            }
            std::printf("head_pose_from_views: worst orientation error %.6f deg, position %.4f mm\n", worst_deg, worst_mm);
            CHECK(bad == 0, "from views: one entry per display time, from_views and the view state's flags", bad, 0, -1);
            CHECK(worst_deg < 1e-3 && worst_mm < 1e-3, "from views: the head between the canted eye views", worst_deg, worst_mm, -1);
            CHECK(bad_velocity == 0, "from views: velocities derived from the previous entry", bad_velocity, 0, -1);
            const std::string log = hp_finish(r);
            CHECK(contains(log, "head pose: VIEW space not located") && contains(log, "head pose: from the eye views"), "from views: log", 0, 0, -1);
        }
    }

    // The Pimax: the head 17 ms after the call, whatever is asked, for a display time 85 ms (45 pictures per second) or 105 ms
    // (30) on. A head at 90 deg/s is read for 10 to 40 ms after the call, as audio blocks do. The layer below amplifies the
    // turns and leaves the velocities as they were.
    struct FarCase { const char* name; DWORD frame_ms; XrDuration ahead, horizon; };
    for (const auto& [case_name, frame_ms, ahead, horizon] : {FarCase{"head_pose_pimax_45", 22, 85'000'000, 17'000'000}, FarCase{"head_pose_pimax_30", 33, 105'000'000, 17'000'000},
             FarCase{"head_pose_far_predicted", 33, 105'000'000, 1'000'000'000}, FarCase{"head_pose_not_predicted", 22, 85'000'000, 0}}) {
        if (!mine(case_name)) continue;
        fake = Fake{};
        fake.pose = pose_yaw90;
        fake.time_offered = true;
        fake.times = Fake::Times::horizon;
        fake.horizon_ns = horizon;
        fake.velocity_scale = 0.5f;
        HpRun r;
        if (!hp_start(dll, out, case_name, 1, r)) continue;
        HpView v;
        double worst = 0;
        unsigned reads = 0;
        std::int64_t last_locate = 0;
        for (int i = 0; i < 40; ++i) {
            hp_locate(r, xrtime_of(hp_qpc()) + ahead, views, n);
            Sleep(frame_ms);
            hp::Entry e{};
            if ((!v.block && !v.open(r.suffix)) || !hp::ReadLatest(v.block, e) || !(e.flags & hp::entry_flags::angular_velocity_valid)) continue;
            // The first picture, and one after a pause (a busy PC): nothing before it, so the runtime's velocity, half the head's here.
            const std::int64_t before = std::exchange(last_locate, e.qpcLocate);
            if (before == 0 || e.qpcLocate - before > static_cast<std::int64_t>(head_pose::kDeriveMaxS * static_cast<double>(fake.qpc_frequency))) continue;
            for (const int ms : {10, 25, 40}) {
                const std::int64_t target = e.qpcLocate + fake.qpc_frequency * ms / 1000;
                hp::PredictedPose p;
                if (hp::ReadPredicted(v.block, e.qpcLocate, target, {}, p) != hp::PoseStatus::kOk) continue;
                ++reads;
                worst = std::max(worst, quat_angle(p.orientation, hp_yaw(kYawRate * hp_seconds(xrtime_of(target)))) * 57.29578);
            }
        }
        std::printf("%s: %u reads, worst error %.4f deg\n", case_name, reads, worst);
        CHECK(reads >= 30 && worst < 0.05, "a far display time: the head is read where it is", worst, 0.05, -1);
        hp_finish(r);
    }

    // Live: Publish=0 at instance creation, 1 from frame 100, 0 again from frame 400. Every 0.5 s of the layer's clock (here
    // the display time, 11.1 ms a frame: frames 46, 92, 138, ...) xrLocateViews asks the I/O worker to check the ini; the
    // next xrLocateViews takes the result, publishing before it: entries for frames 140..415, then none (blind-spot audit
    // B1: no file call on the frame thread). No time extension.
    if (mine("head_pose_live")) {
        fake = Fake{};
        fake.pose = pose_slow;
        fake.time_offered = true;
        HpRun r;
        if (hp_start(dll, out, "head_pose_live", 0, r)) {
            HpView v;
            bool early = false;
            int first = -1, last = -1;
            std::uint64_t seen = 0;
            for (int i = 0; i < 600; ++i) {
                if (i == 100) hp_rewrite_ini(r, 1);
                if (i == 400) hp_rewrite_ini(r, 0);
                hp_locate(r, t0 + (i + 1) * frame_ns, views, n);
                if (!v.block) {
                    if (v.open(r.suffix) && i < 140) early = true;
                    if (!v.block) continue;
                }
                if (v.block->writeCount != seen) {
                    seen = v.block->writeCount;
                    if (first < 0) first = i;
                    last = i;
                }
            }
            std::printf("head_pose_live: published at frames %d..%d (%llu entries)\n", first, last, static_cast<unsigned long long>(seen));
            CHECK(!early && first == 140 && last == 415 && seen == 276, "live: publishing follows the ini on the frame after the worker's check (frames 140..415)", first, last, -1);
            if (v.block) CHECK(v.block->ring[(seen - 1) % hp::kRing].qpcDisplay == 0, "live: no display time in QPC (Publish was 0 at creation)", 0, 0, -1);
            CHECK(!time_enabled(), "live: no time extension added", 0, 0, -1);
            const std::string log = hp_finish(r);
            CHECK(contains(log, "head pose: off (PupilShift.ini [HeadPose] Publish=0)") &&
                contains(log, "head pose: publishing (PupilShift.ini [HeadPose] Publish=1, Live)") &&
                contains(log, "head pose: off (PupilShift.ini [HeadPose] Publish=0, Live)") &&
                contains(log, "display time in QPC: no, Publish was 0 at instance creation"), "live: log lines", 0, 0, -1);
        }
    }

    // Real time: a 90 deg/s yaw located at 90 Hz, 25 ms before each display time; a reader at 100 Hz predicts the head for
    // now + 20 ms. Then DCS stops for 500 ms: the reader must call it stale, never extrapolate past the horizon.
    if (mine("head_pose_yaw_realtime", true)) {
        const Stopwatch watch{"head_pose_yaw_realtime"};
        fake = Fake{};
        fake.pose = pose_yaw90;
        fake.time_offered = true;
        HpRun r;
        if (hp_start(dll, out, "head_pose_yaw_realtime", 1, r)) {
            struct Read { std::int64_t qpc; hp::PoseStatus status; double err_deg, age_s; };
            std::vector<Read> reads;
            reads.reserve(2000);
            std::atomic<bool> stop{false};
            const std::int64_t f = fake.qpc_frequency;
            const std::wstring suffix = r.suffix;
            std::thread reader([&] {
                HpView v;
                hp::ReaderLimits limits;
                limits.expectedPid = pid;
                while (!stop.load()) {
                    if (!v.block) v.open(suffix);
                    const std::int64_t now = hp_qpc(), target = now + f / 50;
                    hp::PredictedPose p;
                    const hp::PoseStatus s = v.block ? hp::ReadPredicted(v.block, now, target, limits, p) : hp::PoseStatus::kNoBlock;
                    double err = -1;
                    if (s == hp::PoseStatus::kOk) err = quat_angle(p.orientation, hp_yaw(kYawRate * hp_seconds(xrtime_of(target)))) * 57.29578;
                    reads.push_back({now, s, err, p.ageS});
                    Sleep(10);
                }
            });
            const auto run_for = [&](double seconds) {
                const std::int64_t end = hp_qpc() + static_cast<std::int64_t>(seconds * f);
                std::int64_t next = hp_qpc();
                while (hp_qpc() < end) {
                    hp_locate(r, xrtime_of(hp_qpc()) + 25'000'000, views, n);
                    next += f / 90;
                    while (hp_qpc() < next) Sleep(hp_qpc() + f / 500 < next ? 1 : 0);
                }
            };
            run_for(3.0);
            const std::int64_t pause_start = hp_qpc();
            Sleep(500);
            const std::int64_t pause_end = hp_qpc();
            run_for(0.3);
            stop = true;
            reader.join();
            unsigned ok = 0, timely = 0, late = 0, over = 0, paused = 0, paused_ok = 0;
            double worst = 0;
            for (const Read& x : reads) {
                const bool in_pause = x.qpc > pause_start + f * 16 / 100 && x.qpc < pause_end;
                if (in_pause) { ++paused; if (x.status != hp::PoseStatus::kStale) ++paused_ok; continue; }
                if (x.status != hp::PoseStatus::kOk) continue;
                ++ok;
                if (x.age_s > 0.040) { ++late; continue; }  // the harness's own frame came late (the scheduler), not the layer
                ++timely;
                worst = std::max(worst, x.err_deg);
                if (x.err_deg > 0.5) ++over;
            }
            std::printf("head_pose_yaw_realtime: %zu reads, %u ok (%u with a frame <= 40 ms old: worst error %.4f deg; %u late frames), %u in the pause, %u not stale\n",
                reads.size(), ok, timely, worst, late, paused, paused_ok);
            CHECK(timely >= 150 && over == 0, "realtime: predicted head within 0.5 deg of the scripted yaw (now + 20 ms)", worst, 0.5, -1);
            CHECK(late * 10 <= ok, "realtime: at most 10% of reads behind a late harness frame", late, ok, -1);
            CHECK(paused >= 10 && paused_ok == 0, "realtime: DCS paused: every read stale after 160 ms", paused, paused_ok, -1);
            const std::string log = hp_finish(r);
            CHECK(contains(log, "head pose: publishing (display time in QPC: yes"), "realtime: log", 0, 0, -1);
        }
    }

    // Stress: xrLocateViews as fast as the layer takes them (a new display time every 1 ms of XrTime) against three
    // readers; every accepted read is checked whole (truth of its display time, unit orientation). It runs 10 s, and on a
    // busy PC until the traffic is enough (60 s at most): other load only mixes the threads more, so not in the clock part.
    // No frame waits for the ini's check: nobody edits it here, and the worker comes late beside the readers.
    if (mine("head_pose_stress")) {
        const Stopwatch watch{"head_pose_stress"};
        fake = Fake{};
        fake.pose = pose_stress;
        fake.time_offered = true;
        fake.times = Fake::Times::refuses_others;  // every field of the entry is then the runtime's own for the display time
        HpRun r;
        if (hp_start(dll, out, "head_pose_stress", 1, r)) {
            std::atomic<bool> stop{false};
            std::atomic<std::uint64_t> accepted{0}, used{0}, torn{0}, order{0};
            const std::wstring suffix = r.suffix;
            hp_locate(r, t0 + 1'000'000, views, n);  // creates the block
            std::vector<std::thread> readers;
            for (int k = 0; k < 3; ++k)
                readers.emplace_back([&, k] {
                    HpView v;
                    if (!v.open(suffix)) { torn.fetch_add(1000000); return; }
                    hp::ReaderLimits limits;
                    limits.expectedPid = pid;
                    std::uint64_t last_index = 0;
                    std::int64_t last_time = 0;
                    unsigned x = 7u + k;
                    while (!stop.load(std::memory_order_relaxed)) {
                        hp::Entry e{};
                        if (hp::ReadNewest(v.block, limits, e) != hp::PoseStatus::kOk) continue;
                        accepted.fetch_add(1, std::memory_order_relaxed);
                        if (!hp_matches(e, pose_stress, true) || e.flags != kAllFlags) torn.fetch_add(1);
                        if (e.index < last_index || (e.index > last_index && e.displayTime <= last_time)) order.fetch_add(1);
                        last_index = e.index;
                        last_time = e.displayTime;
                        x = x * 1664525u + 1013904223u;
                        const XrTime want = e.displayTime - static_cast<XrTime>((x >> 16) % 12) * 1'000'000;
                        hp::Entry u{};
                        if (hp::ReadUsed(v.block, want, limits, u) == hp::PoseStatus::kOk) {
                            used.fetch_add(1, std::memory_order_relaxed);
                            if (u.displayTime != want || !hp_matches(u, pose_stress, true)) torn.fetch_add(1);
                        }
                    }
                });
            const std::int64_t f = fake.qpc_frequency, begin = hp_qpc();
            std::uint64_t frames = 1;
            const auto enough = [&] { return frames > 10000 && accepted.load() > 10000 && used.load() > 1000; };
            for (std::int64_t now = begin; now < begin + 10 * f || (!enough() && now < begin + 60 * f); now = hp_qpc())
                hp_locate(r, t0 + static_cast<XrTime>(++frames) * 1'000'000, views, n, false);
            const double seconds = static_cast<double>(hp_qpc() - begin) / static_cast<double>(f);
            stop = true;
            for (auto& t : readers) t.join();
            std::printf("head_pose_stress: %llu display times in %.0f s, %llu newest reads, %llu reads by display time, %llu torn, %llu out of order\n",
                static_cast<unsigned long long>(frames), seconds, static_cast<unsigned long long>(accepted.load()), static_cast<unsigned long long>(used.load()),
                static_cast<unsigned long long>(torn.load()), static_cast<unsigned long long>(order.load()));
            CHECK(enough(), "stress: enough traffic", static_cast<double>(frames), static_cast<double>(accepted.load()), -1);
            CHECK(torn.load() == 0, "stress: no torn read accepted", static_cast<double>(torn.load()), 0, -1);
            CHECK(order.load() == 0, "stress: entries only go forward", static_cast<double>(order.load()), 0, -1);
            hp_finish(r);
        }
    }

    // Cost: the time of xrLocateViews through the layer with Publish=1 against Publish=0 (the same fake runtime), in
    // alternating rounds; the added p99 must stay below 20 us.
    if (mine("head_pose_cost", true)) {
        const Stopwatch watch{"head_pose_cost"};
        std::vector<double> on, off;
        for (int round = 0; round < 4; ++round) {
            const bool publish = round % 2 == 1;
            fake = Fake{};
            fake.pose = pose_slow;
            fake.time_offered = true;
            HpRun r;
            if (!hp_start(dll, out, publish ? "head_pose_cost_on" : "head_pose_cost_off", publish ? 1 : 0, r)) continue;
            const double us = 1e6 / static_cast<double>(fake.qpc_frequency);
            for (int i = 1; i <= 3000; ++i) {
                const std::int64_t a = hp_qpc();
                hp_locate(r, t0 + i * frame_ns, views, n, false);
                const double dt = static_cast<double>(hp_qpc() - a) * us;
                wait_settings_check(r.layer.module); // the harness's own wait, 20 ms in 1 call of 100: not the layer's time
                if (i > 100) (publish ? on : off).push_back(dt);  // after the first frames (space and block creation)
            }
            hp_finish(r);
        }
        scenario_name = "head_pose_cost";
        if (!on.empty() && !off.empty()) {
            const auto pct = [](std::vector<double> v, double q) { std::sort(v.begin(), v.end()); return v[static_cast<std::size_t>(q * (v.size() - 1))]; };
            const double on50 = pct(on, 0.5), off50 = pct(off, 0.5), on99 = pct(on, 0.99), off99 = pct(off, 0.99);
            std::printf("head_pose_cost: xrLocateViews median %.2f us off, %.2f us on; p99 %.2f us off, %.2f us on (added p99 %.2f us)\n", off50, on50, off99, on99, on99 - off99);
            CHECK(on99 - off99 < 20.0, "cost: added time per xrLocateViews < 20 us (p99)", on99 - off99, 20, -1);
        } else {
            fail("cost: both rounds ran");
        }
    }
}
