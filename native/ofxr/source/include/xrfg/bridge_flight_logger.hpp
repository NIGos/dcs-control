#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <memory>

namespace xrfg {

enum class BridgeFlightOperation : std::uint32_t {
    // DCS Control (0051): besides the header (result= the version, a= the
    // cap in MB, b= flush_each_event, c= the process id), the close record
    // (result 0) and a failed wrap's last line (result= the error, c=2):
    // result 0, a= lines dropped because the writer thread's buffer was
    // full (the disk held it up), b 0, c=3, written once it caught up.
    // DCS Control (0063): c=3's b= lines too long for a buffer slot (none
    // today; before 0063 they were counted in a). c=4: a= lines found
    // claimed but never finished in the buffer at the DLL's unload or the
    // process's exit (their thread was gone), skipped.
    // DCS Control (0065): one close record per instance lifetime. The last
    // xrDestroyInstance writes it (stop_writer), after the ring's lines and
    // any c=3/c=4 counts, and flushes it to the disk: DCS's exit never
    // reaches the static destructor, so a log closed only there had no
    // close record. The file stays open: lines logged after it (DCS logging
    // after the destroy) follow it, and the destructor or shutdown then
    // writes another close record; when the teardown's is still the last
    // line they add none. A new instance in the same process (resume_writer)
    // first writes the reopen marker: result 0, a= the lifetime (2 for the
    // second instance, and so on), b= the process id, c=5 (never a header's
    // c: process ids are multiples of 4). So a log can hold several close
    // records, each followed by a reopen marker but the last; the header
    // is still the file's first line (and the first after a wrap).
    logger,
    negotiation,
    instance_create,
    instance_destroy,
    session_create,
    session_destroy,
    session_begin,
    session_end,
    application_wait_frame,
    application_begin_frame,
    application_end_frame,
    application_swapchain_acquire,
    application_swapchain_wait,
    application_swapchain_release,
    private_swapchain_acquire,
    private_swapchain_wait,
    private_swapchain_release,
    synthesis_initialize,
    synthesis_prime,
    synthesis_pair,
    downstream_first_end_frame,
    internal_wait_frame,
    internal_begin_frame,
    internal_end_frame,
    continuity_reset,
    gpu_drain,
    swapchain_create,
    swapchain_eligibility,
    projection_mapping,
    generation_prepare,
    session_binding,
    swapchain_image,
    d3d11_capture,
    d3d11_publish,
    runtime_identity,
    presenter_submission,
    // The presenter's holds and slots (openxr_layer.cpp). result=400 a 2X
    // synthetic held for the deeper pipeline's depth (younger than a display
    // period); 401 one held because its output was not written yet; 402 a
    // synthetic too young to go that was handed over anyway, there being no
    // previous frame to repeat (DCS: its pipelined presenter never keeps
    // one) - written or not, the depth hold was not available; 405 (DCS
    // Control 0038) one a period old or more and still not written at its
    // hand-over, handed over anyway for the same reason (before 0038 this
    // was counted in 402): the runtime waits for it on the GPU, and it is
    // late only if it is still unwritten at the next slot. For 400-402 and
    // 405, a is its age in microseconds, b the display period in
    // microseconds, c its sequence. 403 and 404: the 3X deeper pipeline's
    // re-presented and given-back slots (a the slots in force, b the period
    // in microseconds, c the session's count).
    // DCS Control (0050): 406, a 2X synthetic held (as 400 or 401) with the
    // previous real frame re-presented from the late-frame skip's copy
    // (`[ofxr] pipelined_deep_hold`): a pipelined presenter keeps no other,
    // so without it the hold was 402/405. a its age in microseconds, b the
    // display period in microseconds in bits 0-31 and, in bit 32, 1 when it
    // was held because its output was not written yet (401's case), c its
    // sequence.
    // DCS Control (0059): 407, a slot of adaptive cadence's 1X whose
    // application frame had not come by its deadline (half a period after
    // the slot's wait; xrfg::latency::cadence_one_deadline), re-presenting
    // the last real frame from the late-frame skip's copy (`[ofxr]
    // pipelined_deep_hold`); the frame takes the next slot. A missed slot at
    // 1X. a how long after the slot's wait it went (us), b the display
    // period (us), c the capture epoch of the frame re-presented.
    // DCS Control (0060): no 407 once the application has gone idle - no
    // xrEndFrame in progress and none entered or returned for over two
    // periods, or the runtime's STOPPING, LOSS_PENDING or EXITING seen for
    // the session (xrfg::latency::cadence_application_idle): R112 counted
    // ~240 in the last 3 s of every DCS session. 408, the 1X deadline stood
    // down for it, once until the deadline arms again (recorded when the
    // presenter's wait returns: a frame or the teardown): a how long since
    // the application's last xrEndFrame activity (us), b the display period
    // (us), c 1 the session was stopping, else 0.
    // DCS Control (0061): idle is past max(two periods, 150 ms) (R113: a
    // 95 ms stall outside xrEndFrame stood the deadline down at two periods
    // and 1X was left); STOPPING, LOSS_PENDING and EXITING still at once. The
    // record re-arms on every entry to 1X and whenever the deadline arms
    // (0060's never re-armed: one 408 a session, none at its close). And 408
    // with c=2 when the session's teardown comes at 1X before the
    // application counted idle (it closed within the limit), once as well.
    // DCS Control (0062): c=0 is the normal DCS exit. DCS takes ~3 s between
    // its last frame and destroying the session, so the 150 ms rule stands
    // the deadline down first (408 c=0, a ~150 ms or more) and the teardown
    // finds it already recorded. c=1 when the runtime's STOPPING (or
    // LOSS_PENDING, EXITING) came before that; c=2 only when the teardown
    // wakes a 1X wait whose deadline was still armed (the application closed
    // within the idle limit of its last frame).
    // DCS Control (0063): 409, the display period the presenter paces on
    // replaced by a longer one: the runtime reported it (and SteamVR's
    // scanout measurement, where there is one, agreed) for 90 waits in a row,
    // more than 5% above the old (the headset's refresh rate lowered
    // mid-session; xrfg::latency::DisplayPeriodRise). Adaptive cadence's
    // told time and resync start over on it. a the old period (us), b the
    // new (us), c 1 when the scanout measurement was there, else 0.
    // DCS Control (0078): 410, the runtime's xrEndFrame found to wait for a
    // first synthetic's output and lose the slot after it (b=1), or to
    // return before the output is written after all (b=0): a the detector's
    // score, c the call that decided it (us); xrfg::latency::HandOverBlock.
    // 411, a window of thirty first synthetics judged for the lead of the
    // application's release (xrfg::latency::LeaderLead), only while 410
    // b=1 stands: a the lead now in force (us), b the window's
    // second-highest lateness, written less handed over (us, signed: two's
    // complement), c 0 held, 1 raised, 2 lowered, 3 a raise taken back, 4
    // disarmed. `[ofxr] leader_lead=0` turns both off.
    // DCS Control (0138): 412, a slot of a steady 2X that found nothing
    // queued re-presented at its deadline, three quarters of a period after
    // its wait (`[ofxr] steady_2x_deadline`): a, b, c as 407's.
    // DCS Control (0079): 802, the application's hold waited one presenter
    // frame less than its frame's cadence, once, to put the release a slot
    // earlier (xrfg::latency::ReleaseRephase; adaptive cadence at the
    // shallow depth): a the first synthetics handed over late in a row
    // before it, b the frame's cadence, c the release offset in force (us).
    // 803, the same hold where it was not waiting for a presenter frame
    // any more (the application was behind its count): nothing moved.
    // With it, adaptive_switch 16 (cadence 3 left for 2: it missed as many
    // slots as 2 had; c their episodes at 3) and 17 (2 left for 3 on the
    // work, which ends 16's hold on missed slots; c the p90 work, us).
    // `[ofxr] cadence_accountable=0` turns all three off.
    // DCS Control (0081): 804, the 2X release offset dropped to zero: it
    // kept a frame that fits the slots of its cadence behind its count
    // (xrfg::latency::ReleaseOffsetGuard). a the offset it had, b the
    // application's own time before this release (its work and its
    // xrEndFrame), c the slots of its cadence, all in microseconds.
    // 805, steps of the steering not taken since the last 805 because they
    // would have put such a frame past its slots (at most one record a
    // second): a their number, b the longest own time of the last eight
    // frames, c the offset the last of them would have set, in
    // microseconds. `[ofxr] release_offset_guard=0` turns both off.
    // DCS Control (0237): 806, the application does not make its cadence even
    // without the release offset: it is kept, not slept, and takes no step
    // (xrfg::latency::ReleaseOffsetUnfit). a that offset (us, 0 = none was in
    // force), b the releases of the last 64 that were behind with a frame
    // over its slots, c the application's own time before this one (us).
    // 807, slept again: a the offset (us), b 1 the releases it asks for went
    // by, 0 the cadence changed or the lead took over, 2 the key was switched
    // live. None is written when a new presenter starts (open then).
    // Only with `[ofxr] release_offset_unfit=1`.
    // DCS Control (0257): 808, a fixed 3X release came late and the slots it
    // came late by stay owed (xrfg::latency::triple_hold_owed), at most one
    // record a second: a the slots owed, b the slots of depth taken, c the
    // releases with any owed since the last record. Only with `[ofxr]
    // triple_depth_keep=1`.
    // DCS Control (0042): 960, the presenter thread started: a its OS thread
    // id (GetCurrentThreadId; its start address is in ucrtbase, so tooling
    // finds the thread by this id).
    // DCS Control (0262): 961, that thread's Windows priority was set
    // (`[ofxr] presenter_priority`; never written at the default): a the key's
    // value, b the priority in force after it (0 normal, 1 above normal, 2
    // highest), c the error of a refused call, else 0.
    // DCS Control (0263): 962, the runtime refused a submission for what was
    // in it and the presenter goes on (before 0263 the session ended here): a
    // the refused ones in a row so far, b what it was (0 a repeat, 1 a real
    // frame, 2 a 3X's first synthetic, 3 any other synthetic), c the
    // runtime's error code without its sign.
    presenter_transition,
    // A finished pair's GPU stages, result= its eyes: a= pack, b= the queue's
    // wait for the optical flow of every eye, c= 0 (DCS Control 0235; before
    // it b and c were the first and the second eye's wait: read b + c), all in
    // microseconds. DCS Control (0275): with FidelityFX result= 0 and b= its
    // optical flow, shader work on the queue (all 0 before); once per pair, no
    // longer an older pair's again for every frame at 1X.
    nvidia_gpu_stages,
    nvidia_gpu_total,
    // How long the presenter held itself back before starting a runtime frame
    // cycle, and how far it was from its own schedule when it did. Without
    // this the pace and the loop's other costs are indistinguishable inside
    // one gap between records.
    presenter_pace,
    synthesis_frame_start_wait,
    embedded_configuration,
    // When the GPU actually began and finished a pair's synthesis, on the
    // same timeline as every other record. Duration alone cannot say whether
    // the pixels existed when the presenter handed the frame over; only the
    // finish time against that submission can.
    synthesis_gpu_span,
    // The application asked for more frames than the presenter produced and
    // the virtual clock was held to the runtime's timeline instead of
    // stepping past it. a is how far the step overshot, in nanoseconds.
    virtual_clock_clamp,
    // A runtime session state transition, exactly as the application receives
    // it. result is the new XrSessionState; a is the session, b the event's
    // own time. A runtime that stops asking for frames says so here and
    // nowhere else the layer can see.
    session_state,
    // The once-per-pair hold releasing the application. result is the serial
    // surplus the release discarded - the presenter had run that many frames
    // beyond the two this hold is for, so the application had already missed
    // its slot and the hold throttled nothing. a is how long it waited in
    // microseconds, b the presenter's frame serial, c the serial the
    // application had been served to. Zero surplus is the hold working; a
    // surplus is the application running free, gated only by whatever it
    // blocks on next.
    presenter_pair_release,
    // How hard the runtime-entry gate is actually working on a D3D11 session.
    // result is the number of entries in this window that had to wait, a the
    // mean wait and b the longest, both nanoseconds, c the longest any single
    // entry held the gate. Zero contention across a session means the two
    // threads were never inside the runtime together, so the gate is not what
    // is protecting it - the earlier device-section attempt reported exactly
    // that and it was read as a clean result rather than as a refutation.
    runtime_entry_section,
    // Once per session: how the compositor interface was obtained, or why
    // it was not. result 0 with a=1 borrowed the process's existing OpenVR
    // context, a=2 opened a background one of its own; negative results are
    // the step that refused.
    steamvr_delivery_attach,
    // Once per closed window: a= distinct frames the headset received per
    // second x1000, b= the share of counted frames that carried nothing new
    // x1000, c= how many distinct compositor frames the window counted.
    steamvr_delivery,
    // Six times a second while a pair is being submitted: result 300, a= the
    // pair bias in ns, b= the synthetic's downstream call mean, c= the arrival
    // gap mean. The bias is judged by b falling toward the real frame's own
    // call cost - not by c, which shrinks by construction when the bias works.
    //
    // The vsync phase lock, once every few submissions while the rate is
    // right. result= the signed error against the held offset in ns, a= the
    // correction applied in ns (it always opposes the error, so its sign is
    // known), b= the offset being held, c= what the vsync read cost in
    // microseconds - it runs on the paced thread, so that is the number that
    // says whether it belongs there. An error that does not settle toward
    // zero means the grid is being dragged rather than held.
    presenter_vsync_lock,
    // Per submission: did the compositor put a settled frame on the vsync it
    // was predicted for, and what did it say it was doing. result= mispresented,
    // a= our submission serial. This is the attribution no submission count can
    // give. Read a frame that has actually been presented - frames-ago zero is
    // still in flight and reports zero for everything.
    //
    //   b  bits  0-31  the compositor's frame index
    //         bits 32-47  that frame's m_nReprojectionFlags
    //         bits 48-63  the OR of the flags across the whole window
    //   c  bits  0-7   presents
    //         bits  8-15  frames skipped since the record above it
    //         bits 16-39  m_flTotalRenderGpuMs in microseconds
    //         bits 40-63  m_flCompositorRenderGpuMs in microseconds
    //
    // Flags are 0x001 reprojected for a CPU reason, 0x002 for a GPU reason,
    // 0x004 async, 0x008 motion, 0xF0 frames predicted ahead. The windowed OR
    // is there because this is read once per submission while the window holds
    // several frames, so a reason raised on a frame we did not land on would
    // otherwise go unseen.
    presenter_frame_presented,
    // How the application negotiates Vulkan with the runtime, recorded before
    // the layer supports Vulkan so the interop can be designed against what
    // real titles do. result is a selector:
    //   1  xrCreateInstance: a= graphics extensions enabled, bit 0
    //      XR_KHR_vulkan_enable, 1 XR_KHR_vulkan_enable2, 2 D3D11, 3 D3D12,
    //      4 OpenGL
    //   2  xrGetVulkanInstanceExtensionsKHR returned its list: a= names,
    //      b= interop extension bits (below), c= string length
    //   3  xrGetVulkanDeviceExtensionsKHR, the same fields
    //   4  xrCreateVulkanInstanceKHR: a= extensions enabled, b= bits,
    //      c= XrResult in the high half, VkResult in the low
    //   5  xrCreateVulkanDeviceKHR: a= extensions enabled, b= bits,
    //      c= XrResult in the high half, VkResult in the low
    //   6  one queue family that device created: a= family, b= queue count
    //   7  xrGetVulkanGraphicsDevice(2)KHR: a= 1 or 2
    //   8  xrGetVulkanGraphicsRequirements(2)KHR: a= 1 or 2, b= minimum and
    //      c= maximum Vulkan version supported
    //   9  a Vulkan session: a= the VkDevice, b= queue family, c= queue index
    //  10  the layer appended to a list: a= 2 instance or 3 device list,
    //      b= the interop extension bits it added
    //  11  the session's device, asked which interop commands it exposes
    //  12  what the physical device supports; see
    //      probe_vulkan_interop_support for both
    // Interop extension bits: 0 VK_KHR_external_memory_win32,
    // 1 VK_KHR_external_semaphore_win32, 2 VK_KHR_external_memory,
    // 3 VK_KHR_external_semaphore, 4 VK_KHR_timeline_semaphore,
    // 5 VK_KHR_dedicated_allocation, 6 VK_KHR_get_memory_requirements2,
    // 7 VK_KHR_win32_keyed_mutex, 8 VK_KHR_external_memory_capabilities,
    // 9 VK_KHR_external_semaphore_capabilities,
    // 10 VK_KHR_get_physical_device_properties2.
    vulkan_negotiation,
    // The Vulkan interop's fence traffic, one record per step, so the two
    // APIs' progress can be read against each other. a= the shared fence's
    // completed value when the step ran, b= the value the step signals,
    // c= the value it waits for (0: none). result: 1 capture submitted on
    // the Vulkan queue, 2 the D3D12 history copy signalled, 3 the D3D12
    // queue told to wait for the last publish, 4 publish submitted on the
    // Vulkan queue. result 5, every 90th capture: a= checksum of a strip of
    // the application's image as captured, b= checksum of the same strip of
    // the shared current output as Vulkan reads it, c= sample serial - a
    // moving a with a still b says the D3D12 leg is stale from Vulkan's
    // side; both moving says the runtime is not showing what it was given.
    vulkan_interop,
    // A D3D11 session bridged to a D3D12 runtime session: result is a stage
    // or a failure code (see the layer's D3D11 bridge).
    d3d11_bridge,
    // DCS VR Control. Adaptive 2X/3X: the frame multiplier changed or the
    // adaptive mode was turned on or off. result is why: 1 the application
    // had headroom for 2X, 2 its p90 work was over two display periods in
    // 2X, 3 2X missed slots, 4 the ini's triple_frame_gen changed, 5 adaptive
    // turned on (a=0) or off (b=0). a= the multiplier before, b= after, c= the
    // p90 in microseconds that decided it (0004: of max(CPU, GPU) per
    // application frame, see adaptive_throughput; 0 when not measured).
    // 6 (0007) a probe of 2X, 7 (0007) the probe failed.
    // DCS Control (0032), adaptive cadence (`[ofxr] adaptive_cadence`), where
    // a and b are cadence levels (1 = 1X, 2 = the 2/3 cadence; 0061: 14's
    // and 15's a, 1, 2 or 3):
    //   8  2 -> 1X: a=2 b=1, c= the p90 GPU time at 1X (GPU less synthesis)
    //      that let it in, us
    //   9  1X -> 2 on missed slots: a=1 b=2, c= the missed-slot episodes in
    //      the last second
    //   10 1X -> 2 on work: a=1 b=2, c= the p90 of max(CPU, GPU) over the
    //      last half second, us (over 95% of the period)
    //   11 1X -> 2 on a scene change: a=1 b=2 c=0
    //   12 1X -> 2 because adaptive cadence stopped: a=1 b=2 c=0
    //   13 adaptive cadence turned on (a=0, b= the multiplier, 2) or off
    //      (a= the multiplier, b=0); or, a=3 b=2, the switch into its 2X
    //      shape from 3X.
    //   14 (DCS Control 0059) the told time of a level resynchronised on
    //      where its real frames were shown (xrfg::latency::
    //      CadenceTimeResync): a= the level (1 1X, 2 the 2/3 cadence), b= the
    //      periods it moved, c= the whole offset the level's frames are told
    //      now, in periods, bits 0-31, and the session's moves, bits 32-47
    //      (1X's offset is 2's plus a part of its own); b and c's offset are
    //      signed 32-bit (two's complement): later is positive.
    //      DCS Control (0060): the 2/3 cadence confirms over ten real
    //      frames (1X three) and holds a move against its last one 2 s,
    //      doubled per back-off level up to 16 s; c's bits 48-55 are that
    //      back-off level, bits 56-63 the 2/3 runs its hold has dropped this
    //      session (both at most 255).
    //      DCS Control (0061): one offset per cadence level, none on top of
    //      another: a= the level the frame was told at, 1 1X, 2 or 3 (each
    //      with its own offset, confirmation, hysteresis and back-off; 1X
    //      has no hold), c's offset that level's own, bits 48-55 its own
    //      back-off level. R113: 2 and 3 land a different number of periods
    //      from their told time, and the offset 0059 shared between them
    //      moved 3 <-> 6 periods on every change of cadence.
    //      DCS Control (0062): c's bits 32-47 are the moves of the record's
    //      level (a) this session, not the session's (at most 65535; each
    //      level counts its own). The hold at 2 and 3 is 30 s, doubled per
    //      back-off level up to 120 s (back-off 2 at most, a level off per
    //      240 s), counted from the level's last move or its last frame on
    //      time in a run of ten, whichever is later: a reversal has to
    //      persist the whole hold (R114: 3's offset moved +1, -1, +1, -2 with
    //      a load swapped every 20 s).
    //      DCS Control (0063): bits 32-47 stay at 65535 past it (they
    //      wrapped). A shift every judged frame of the level since the
    //      hold's start agrees on (the same whole periods off, none on time)
    //      is held 30 s at most, whatever the back-off level. A level's first
    //      judged frame learns, and every move is judged from, the offset
    //      the frame was told with at its xrWaitFrame.
    //   15 (DCS Control 0061) a resync move the level's hysteresis blocked
    //      (CadenceTimeResync::observe: a run against the level's last move
    //      inside its hold), at most one record per level per second of told
    //      time: a= the level (2 or 3), b= the periods of the blocked move
    //      (signed 32-bit, two's complement: later is positive - its
    //      direction and size), c= the level's back-off level bits 0-7, the
    //      moves its hold blocked since its last record (this one included)
    //      bits 8-23, the hold in force in ms bits 24-39.
    //      DCS Control (0062): the hold in ms is bits 24-47 (up to 120000).
    //   40 (DCS Control 0160) free cadence (`[ofxr] free_cadence`; see
    //      xrfg::latency::free_cadence): a= the event, 0 configured (once, at
    //      the session's start), 1 active (enough samples: its frames are
    //      planned from here on and not held for their cadence), 2 fell back
    //      (too many late frames: adaptive cadence's own hold for 30 s), 3
    //      resumed, 4 reset (a scene change, adaptive cadence stopped, 1X),
    //      5 capped (`[ofxr] max_extra_latency_ms` exceeded: adaptive
    //      cadence's level and hold from this frame), 6 uncapped;
    //      b= the frame's cadence (0 when not active; at 0, configured, the
    //      latency cap in ms, 0 none; there c's lead is the GPU-queue guard's
    //      synthesis in us and its samples the most periods a frame gets, 3); c= the lead in us
    //      (bits 0-31, signed 32-bit), the samples in the window (32-47), the
    //      late frames in the late window (48-63). Its frames' cadences are in
    //      result=6 of adaptive_throughput, as adaptive cadence's.
    //      DCS Control (0219): a=7 the planner's second (once a second while
    //      it plans frames; timed: dur_us= the second's span): b= the planned
    //      frames of N 1, 2 and 3 (bits 0-15, 16-31, 32-47) and the frames
    //      the downward pull took N - 1 for (48-63); c= in tenths of a ms, the
    //      need (the samples' quantile: the game's own time, bits 0-15), the
    //      lead (16-31, signed 16-bit), the worst gap of a ready frame against
    //      its deadline - the first synthetic after the frame before - on the
    //      display timeline (32-47, signed 16-bit, negative: late, -32768:
    //      none), the layer's time per frame over its cycle (48-63, 65535:
    //      none).
    //   41 (DCS Control 0190) the frame contract's reader (`[ofxr]
    //      frame_contract`; xrfg/frame_contract_reader.hpp): a= 0 configured
    //      (at the session's start), 1 a window (once a second); b= the
    //      application frames (bits 0-15), those found in the contract by
    //      display time (16-31), of them with DCS's own content time (32-47),
    //      |d(display) - d(content)| over 50 ms (48-55), scene generation
    //      changes (56-63); c= sd of d(display) - d(content) between
    //      consecutive found frames of one scene in us (bits 0-31), the p95 of
    //      its absolute value in us (32-63).
    //      DCS Control (0210): with `[ofxr] free_cadence_slots`, a=2 its
    //      refreshes once a second: b= the pairs (bits 0-15), the slots that
    //      are synthetics (16-31), real frames (32-47), the slots the last
    //      image was shown again before a pair (48-63); c= sd and p95 of
    //      |d(display) - d(content)| between consecutive refreshes, content by
    //      the frames' releases (the controller's own), in us as above. a=3
    //      the same with DCS's content times (pairs whose two frames the
    //      contract tags): b= the refreshes (0-15), over 50 ms (48-55).
    //      a=2 and a=3: dur_us= the window's span, from its first pair to
    //      its close: a second, or less where it closed at its last pair -
    //      after a gap of over 2 s without a pair, or at free cadence's reset
    //      (a scene change, a stop): a window never spans either.
    //   42 (DCS Control 0210) free cadence's slots (xrfg/free_slots.hpp):
    //      a= 0 configured (at the session's start: b= eps us, bits 0-31, cap
    //      us 32-63, 0 none; c= tail us 0-23, rate us 24-43, margin us 44-63),
    //      1 a pair queued, 2 a free frame of 1 placed without the controller
    //      (its synthetic at 1); b= each slot's fraction x 65535 (slot i bits
    //      16i, up to 3 slots), each slot's kind (1 synthetic, 3 the real frame;
    //      2 bits each from bit 48), the slots (54-55), the slots repeated
    //      before them (56-63); c= the controller's latency in us (bits 0-31,
    //      signed), the largest |content step error| of the pair's refreshes
    //      in us (32-63).
    //      DCS Control (0219): c's latency is L above the pair's band bottom
    //      (t_k - u_k: the latency the slots add to the real frame's own; 0
    //      for a=2); L itself mixes the display and content timelines.
    //   43 (DCS Control 0220) free cadence switched live (`[ofxr] free_cadence`
    //      and `free_cadence_slots`, taken by the wait thread at an xrWaitFrame
    //      from the live ini watcher's reading): a= the new mode (bit 0 free
    //      cadence, bit 1 its slots), b= the old, c= the raw
    //      QueryPerformanceCounter at the switch (the frame contract's
    //      qpcFrequency clock). The planner and the slots' controller start
    //      over; the 40 a=0 (and 42 a=0) of the new mode follow it. A frame
    //      waited before the switch keeps its own mode through its xrEndFrame.
    //   44 (DCS Control 0220) a request that cannot be taken (adaptive cadence
    //      was off at the session's start), once per distinct request: a= the
    //      mode asked for, b= the one running, c= QPC.
    //      The watcher itself writes live_settings result=147 when it reads
    //      the two keys changed: a= new bits, b= old.
    // DCS Control (0047): for results 1-7, c's p90 is bits 0-31; bits 32-39
    // are the back-off level the switch left (3X holds 5 s doubled per
    // level, at most 40 s, before it may leave; see AdaptiveConfig::
    // reversal_window).
    adaptive_switch,
    // DCS VR Control. Once a second while the presenter runs: result= the
    // frame multiplier, plus 10 under adaptive control; a= the p90 over that
    // second of the value adaptive control judges, max(CPU, GPU) per
    // application frame (see adaptive_throughput), in microseconds, 0
    // without samples; b= judged frames in bits 0-15, missed slots in bits
    // 16-31; c= the display time correction in microseconds.
    // DCS Control (0032): under adaptive cadence the multiplier is 2 (its
    // shape; the frames' own cadences are in adaptive_throughput result=6),
    // and 1 at 1X: result 11.
    latency_status,
    // DCS VR Control. The display time the application is told moved: result=
    // the median residual that moved it, real presentation minus told, in
    // microseconds (signed); a= the correction before, b= after, both in
    // microseconds; c= the shape (0 2X, 1 2X deep, 2 3X; 3-6 3X with 1-4
    // deeper-pipeline slots; DCS Control 0032: 7 adaptive cadence's 1X).
    display_time_correction,
    // DCS VR Control (0004). Once a second under adaptive control, beside
    // latency_status, over the same second; all times p90s in microseconds,
    // 0 without samples.
    //   result=1: a= CPU per application frame (its interval less what it
    //     spent blocked in the layer), b= GPU per application frame (the
    //     application's frame on its own context or queue plus the layer's
    //     synthesis and copies), c= the limiter (1 CPU, 2 GPU, 0 neither
    //     measured) plus 10 x the GPU source (0 none, 1 D3D11 context
    //     bracket, 2 D3D12 queue bracket).
    //   result=2: a= the application's own GPU bracket, b= the layer's GPU
    //     time per application frame (synthesis and bridge copies), c= the
    //     pipeline latency, release to first synthetic written (what the
    //     first version of adaptive control judged; diagnostic now).
    //     DCS VR Control (0006): b counts synthesis shader work only (the
    //     pack and the final draw), not the NVIDIA optical-flow engine waits.
    //   result=3 (0006): a= the layer queue's wait for the NVIDIA
    //     optical-flow engine per application frame, b= first synthetics
    //     handed over late in the second (3X), c= 0.
    // latency_status's b carries the same late first synthetics in bits
    // 32-47 (0006).
    //   DCS VR Control (0007): result=1's figures are the corrected ones
    //     (see xrfg::latency::BlockedIntervalLog and GpuBusyMeter): CPU less
    //     the layer's holds on every application thread that delayed the
    //     frame, GPU the busy time the OS scheduler measured for the process
    //     per application frame (GPU source 3), the 0004 bracket where that
    //     is not available.
    //   result=4 (0007): the 0004 figures beside them, for comparison: a=
    //     CPU less the xrEndFrame thread's own holds only, b= the GPU bracket
    //     span plus the layer's synthesis, c= the holds on other threads
    //     before the frame's xrBeginFrame that result=1 subtracts as well.
    //   result=5 (0007): the GPU's load, in permille of wall time over the
    //     latest scheduler sample: a= this process's busiest engine, b= the
    //     adapter's busiest engine (every process), c= the adapter's load
    //     projected to 2X (see projected_gpu_load_at_double_rate).
    //   result=6 (DCS Control 0032), once a second under adaptive cadence
    //     (xrfg::latency::CadenceController), over that second: a=
    //     application frames queued by their own cadence, 16 bits each: 1X
    //     (bits 0-15), 2 (16-31), 3 (32-47), and late - told more periods
    //     after the frame before than its cadence, a slot the presenter lost
    //     carried (48-63); b= the controller's prediction at the last frame,
    //     p90 of max(CPU, GPU) in us (bits 0-31), and the p90 GPU time at 1X
    //     (GPU less synthesis), us (32-63); c= changes of the controller's
    //     cadence (bits 0-15), the 1X backoff in force in seconds (16-31),
    //     seconds until 1X may next be entered (32-47), and slots missed at
    //     1X - scanouts the runtime skipped and late hand-overs (48-63).
    //     DCS Control (0059): a 1X hand-over is late from half a period
    //     after its slot's wait (it was 2 ms), and a 1X slot re-presented at
    //     that deadline (presenter_transition 407) is one missed as well.
    adaptive_throughput,
    // DCS VR Control (0006). The presenter's submissions timed from the
    // return of the runtime's xrWaitFrame for their slot to the call into the
    // runtime's xrEndFrame; late past 2 ms (kLateSubmissionThreshold). Kinds:
    // real (an application frame), gen1 (the first synthetic after a real
    // frame), gen2 (3X's second synthetic), repeat (nothing new: the previous
    // frame again, including a slot the late-frame skip re-presents).
    //   result=1, once a second while the presenter runs: a= submissions by
    //     kind, 16 bits each: real 0-15, gen1 16-31, gen2 32-47, repeat
    //     48-63; b= the late ones, packed the same; c= the latest gen1 in
    //     microseconds (bits 0-31) and the latest of any kind (bits 32-63).
    //   result=2, once a second in 3X: the late-frame skip. a= 1 while on;
    //     b= slots it re-presented in the second (bits 0-15) and slots it
    //     wanted to but could not, for want of a frame safe to re-present
    //     (bits 16-31); c= skipped slots whose first synthetic would have
    //     been ready (the exit test).
    //   result=3: the skip turned on (a=1) or off (a=2); b= the window's
    //     late first synthetics (bits 0-15) and its ready skipped slots
    //     (bits 16-31); c= the dwell in force, in milliseconds.
    //   result=4: a first synthetic arrived for a slot the skip had already
    //     re-presented and was dropped; a= its sequence, b= 0, c= 0.
    submission_timing,
    // DCS VR Control (0007). Adaptive 2X/3X's probe of 2X from a stable 3X
    // (see xrfg::latency::AdaptiveConfig::probe). result=1 started (a= the
    // median judged work in 3X, us; b= the projected GPU load at 2X in
    // permille, 0 unknown; c= the interval it waited, ms); 2 kept, 2X stays
    // (a= missed-slot episodes in its window, b= its p90 work in 2X, us; c=
    // the interval now in force, ms); 3 failed, back to 3X (a= episodes, b=
    // p90 work, us; c= the next interval, ms); 4 skipped as impossible (a=
    // the median judged work, us; b= the projected GPU load, permille; c=
    // the interval to the next look, ms).
    adaptive_probe,
    // DCS VR Control (0008). The runtime's visibility mask
    // (XR_KHR_visibility_mask), which the generated frames' final draw keeps
    // to. result=1 at instance creation: a= 1 the layer enabled the
    // extension, 2 the application had, 0 neither (the runtime does not list
    // it, or the ini turned it off). result=2 per view of a session: a= the
    // view, b= the triangles of its visible mesh (0: none, the whole image
    // is drawn), c= its area as a share of its bounding rectangle, in
    // permille. result=3: the runtime said the mask changed (a= the view).
    // DCS Control (0269): result=4, the masks given to one swapchain's
    // synthesizer (a new or rebuilt one, or a changed mask): a= the
    // application swapchain, b= the masks' version.
    visibility_mask,
    // DCS VR Control (0009). A scene change: the application's xrEndFrame
    // calls were result milliseconds apart (a mission load), and every
    // adaptive state started over (xrfg::latency::SceneChange). a= the frame
    // multiplier; b= 3X deeper-pipeline slots given back (bits 0-15), the
    // late-frame skip was on (bit 16), a probe of 2X was under way (bit 17);
    // c= the display time correction in force, in microseconds.
    scene_change,
    // DCS VR Control (0010). The smooth mouse cursor (`[ofxr] smooth_cursor`).
    //   result=1, once a second while it is on and anything happened, counts
    //     over that second, 16 bits each: a= pairs the gate judged (0-15),
    //     drawn (16-31), frame-views searched by acquisition (32-47) and by
    //     tracking (48-63); b= rejected: not found (0-15), score too low
    //     (16-31), a look-alike too close (32-47), the views disagree
    //     (48-63); c= rejected for an impossible jump (0-15), too much
    //     motion to search (16-31), pairs with the mouse idle (32-47), the
    //     mean GPU time of the detection in microseconds (48-63, 0 untimed).
    //   result=2, once per synthesizer the layer turns it on for: a= the
    //     templates loaded, b= where from (1 DCS's Visualizer.dll in the
    //     process, 2 Visualizer.dll in cursor_templates, 3 the built-in
    //     arrow), c= the HRESULT of turning it on.
    //   result=3 (0011), once a second when matches were too weak: a= their
    //     mean score x1000, b= their mean scale step x100 (the steps run 0.4,
    //     0.5, 0.63, 0.79, 1, 1.26, 1.59, 2, 2.52, 3.17 times the image), c=
    //     the latest one too weak or too close to a look-alike: template
    //     (bits 0-7), scale step (8-15), score x255 (16-23), look-alike x255
    //     (24-31).
    //   result=4 (0011), per diagnostic capture written next to the log
    //     (cursor-capture-<pid>-<a>-*.bmp/-info.txt): a= its number, b= the
    //     current frame's detection status, c= the previous frame's.
    //   result=7 (DCS Control 0082, `[ofxr] cursor_follow_mouse`), once a
    //     second while it acts: a= the frame-views where the candidate taken
    //     for the cursor (the one that moves with the mouse) was not the one
    //     with the best score, b= pairs judged | drawn << 16 that second.
    //   result=6 (foveated frame generation, round 8), once a second and per
    //     swapchain while two layers are linked and something was judged:
    //     a= 1 the periphery layer's swapchain (its detection decides for
    //     both layers), 2 the focus layer's (it follows that decision), the
    //     image's width in bits 16-31 and height in bits 32-47; b= pairs this
    //     swapchain's own gate judged | accepted << 16; c= on a focus
    //     swapchain, the views of the pairs it redrew by how: from its own
    //     detection (the cursor wholly inside the focus image and found
    //     there too) | from the periphery's record with the cursor's box
    //     inside the focus image << 16 | cut by the focus image's border <<
    //     32 | with no pixel in the focus image (the periphery layer alone
    //     shows it) << 48.
    smooth_cursor,
    // DCS VR Control (0011). Video memory once a second with `[ofxr]
    // diag_vram` (what the panel shows), in MiB: a= this process's resident
    // use (bits 0-31) and the budget DXGI gives it (32-63); b= every
    // process's use of the adapter's dedicated memory (0-31) and its size
    // (32-63), 0 where not known; c= 1 while the application owns the
    // foreground window (Windows budgets a background process lower).
    vram_status,
    // DCS Control (0031). The cockpit mask from DCS Control's engine module
    // (`[ofxr] cockpit_mask`, xrfg::CockpitMaskConsumer).
    //   result=1, when whether masks arrive changes (at most once a second):
    //     a= now 0 no block (the export is off, or not DCS), 1 a block that
    //     is not usable (inactive, stale heartbeat, other adapter or
    //     process), 2 usable but frames find no slot of their own
    //     (displayTime does not pair), 3 frames get their masks; b= the last
    //     lookup's reason (xrfg::CockpitMaskLookup); c= the generation.
    //   result=2, the producer's textures opened (a new generation): a= the
    //     generation, b= the atlas width (0-31) and height (32-63), c= the
    //     header flags (0-7), 0x100 when the release fence is signalled.
    //   result=3, every 10 s while a block exists: a= frames with a mask, b=
    //     lookups, c= misses: no slot (0-15), stale (16-31), other (32-47),
    //     the last lookup's reason (48-63).
    //   result=4, a handle did not open (once per generation): a= the
    //     HRESULT, b= which (0-2 a slot's texture, 3 the fence), c= the
    //     generation.
    //   result=5, a copy of a mask never completed and masks are off for the
    //     session: a= the copy, b= the completed value, c= how long it waited
    //     in ms. DCS Control (0040): off until result=15 unless c= 0 (the
    //     device removed, or a fence signal failed: for the session).
    //   result=6, the consumer could not be made (once): a= the HRESULT.
    //   result=7 (DCS Control 0034), with result=3: what the synthesis did
    //     with the masks over those 10 s, per eye of each pair that bound one.
    //     a= eyes, b= of them with the same-pixel cockpit rule off for head
    //     translation (the cockpit's parallax at 0.6 m over 0.5 px), c= of
    //     them with the moving focus edge's band (0-15), the largest
    //     parallax judged in 1/100 px (32-63).
    //   result=8 (DCS Control 0035), with result=7 under [ofxr]
    //     cockpit_depth: the cockpit depth over those 10 s. a= masked
    //     pixels both real frames' depth reprojects (a solution on a cockpit
    //     surface in each: the 6DoF reprojection composes them unless the two
    //     frames disagree there), b= masked pixels without (0034's
    //     composition: edges, moving parts, no depth), both counted per cell
    //     of the target-view mask on the GPU; c= pairs that bound depth (0-23),
    //     frames the consumer gave depth (24-47), the last frame's depth
    //     lookup (48-55, xrfg::CockpitDepthLookup).
    //   result=9 (0035), a depth handle did not open (once per generation):
    //     a= the HRESULT, b= which slot, c= the generation.
    //   result=10 (0035), the depth textures opened: a= the generation, b=
    //     the atlas width (0-31) and height (32-63), c= the header flags.
    //   result=11 (DCS Control 0036), with result=7 under [ofxr] dcs_motion:
    //     DCS's motion vectors over those 10 s. a= pixels composed along an
    //     MV, b= pixels whose MV failed the colour check and took the optical
    //     flow (both sampled on the GPU at one pixel in 256 and scaled back);
    //     c= pairs that bound MVs (0-23), frames the consumer gave MVs
    //     (24-47), the last frame's motion lookup (48-55,
    //     xrfg::CockpitMotionLookup).
    //   result=12 (0036), with result=11: what had no MVs, by reason. a=
    //     frames with slot_flags::reset or no previous frame (0-15), pairs
    //     whose previous capture is not the frame the MVs point to
    //     (prevDisplayTime, 16-31), late commits (32-47), frames with no
    //     usable view (48-63); b= frames with unproven MVs (neither
    //     jitter_free nor includes_jitter, or not sky_is_infinity, 0-15),
    //     frames with one eye's MVs only (partial, 16-31), frames with no
    //     motion slot of their own (F10, 32-47), other misses (48-63); c=
    //     pairs whose MVs were held off because over a fifth of the pixels
    //     had fallen back to the flow just before (0-15), the motion
    //     generations opened (32-63).
    //   result=13 (0036), the motion textures opened: a= the generation, b=
    //     the MV atlas width (0-31) and height (32-63), c= the header flags.
    //   result=14 (0036), a motion handle did not open (once per
    //     generation): a= the HRESULT, b= which slot, c= the generation.
    //   result=15 (DCS Control 0040), masks back on after a result=5 stall:
    //     the copy queue ran everything queued before it and the stall's
    //     hold passed (1 s, doubled for each stall after the first, at most
    //     60 s). a= the last copy, b= stalls this session, c= how long the
    //     stall lasted in ms.
    //   result=16 (DCS Control 0042), once after each generation latch
    //     re-arm (presenter_transition 951) or mask stall recovery
    //     (result=15): the first frame that paired a mask since. a= the time
    //     from the re-arm or recovery to that frame in ms, b= which (951 or
    //     15).
    //   result=17 (DCS Control 0049), the HUD symbology's textures opened
    //     (`[ofxr] hud_symbology`, Local\DcsVrSymbology_v1): a= the
    //     generation, b= the atlas width (0-31) and height (32-63), c= the
    //     header flags (0-31) and the emission flags (32-63, 8 = coverage
    //     alpha valid).
    //   result=18 (0049), a symbology handle did not open (once per
    //     generation): a= the HRESULT, b= which (0-2 a slot's emission atlas,
    //     3-5 its class atlas), c= the generation.
    //   result=19 (0049), with result=3 under hud_symbology: what the frames
    //     carried over those 10 s. a= frames given symbology (0-23), frames
    //     without it (24-47), the last frame's lookup (48-55,
    //     xrfg::CockpitHudLookup); b= frames with each view present: view 0
    //     left periphery (0-15), 1 right periphery (16-31), 2 left focus
    //     (32-47), 3 right focus (48-63); c= views that overflowed their
    //     capacity (0-15, left alone), frames without a focus layout (16-31),
    //     the symbology generations opened (32-63).
    //   result=20 (0049), with result=19: what the synthesis did with it. a=
    //     views taken out of both real frames and put back; b= views left as
    //     before (one frame of the pair without symbology there, or the
    //     reason below); c= synthetic views given the previous frame's
    //     symbology (0-23), the current frame's (24-47), the last fallback
    //     reason (48-55: 0 none, 1 no sRGB view of the images, 2 the passes
    //     or a clean copy could not be made, 3 the DLSS motion-vector path).
    //     DCS Control (0054): views in b with reason 0 are fallbacks too:
    //     reason 0 means one frame of the pair had no symbology for that view
    //     (not present, overflowed, no layout or not paired), so the pair was
    //     composed as before; b is 0 only when every pair was cleaned.
    //   result=22 (DCS Control 0054), a HUD symbology GPU allocation, logged
    //     once when it is made (xrfg::HudAllocationRecord): a= the kind
    //     (0-7: 1 a synthesizer's clean copy of a real frame, 2 the
    //     consumer's private copy of a frame's emission atlas, 3 of its class
    //     atlas, 4 a producer emission atlas opened, 5 a producer class atlas
    //     opened (imports: their size counts in the process's dedicated
    //     usage), 6 0053's capture read-back (a readback heap)), the DXGI
    //     format (8-15), how many of the kind the owner holds with it
    //     (16-31), the array size (32-47), the owner (48-55: 0 the consumer,
    //     n the n-th synthesizer); b= width (0-31), height (32-63); c= its
    //     size in bytes (0-39, GetResourceAllocationInfo) and the owner's
    //     HUD bytes with it in MiB (40-63).
    //     DCS Control (0055): kind 7, a synthesizer's window-sized backup of
    //     a real frame's pixels under its pass rectangles (the removal in
    //     place: count 1 the previous frame's, 2 the current one's; array
    //     size the views), logged again, larger, when the windows outgrow
    //     it (the owner's total then counts the new one instead). Kind 1
    //     appears only where the history cannot be drawn into.
    //   result=23 (DCS Control 0054), a view's coverage alpha latched off
    //     (xrfg::HudAlphaLatch): its alpha_valid went from valid to invalid
    //     within a symbology generation, so its re-adds stay additive until
    //     the generation changes. a= the generation; b= the eye (0-7) and
    //     the owner synthesizer (8-15); c= the current frame's mask seq.
    //   result=21 (DCS Control 0053), developer only (`[diagnostics]
    //     hud_capture=N`): one HUD capture set read back, its files
    //     hud-<pid>-<eye>-<a>-k<k>of<N>-sym<s>-{synth,prev,cur}.bmp and
    //     -info.txt next to this log (pid: the logger record's). a= the
    //     current real frame's display time (XrTime ns, 0 unknown); b= the
    //     eye (0-7), k (8-23), N (24-39), s = hud_symbology (40), the
    //     region's source (41-43: 0 the pair's own symbology, 1 the block's
    //     slot of this frame, 2 its newest slot, 3 the centred 1024 square),
    //     0049 cleaned and re-added this pair (44), the synthetic's k of the
    //     cadence (48-51) and the cadence (52-55); c= the region in eye
    //     pixels: x (0-15), y (16-31), width (32-47), height (48-63).
    //   result=24 (DCS Control 0056), the HUD removal in place's restores
    //     (0055: the symbology taken out of the history itself, the original
    //     pixels put back from the window backups), per synthesizer
    //     (xrfg::HudRestoreRecord). a= the record (0-7, below), the owner
    //     synthesizer (8-15, as result=22's).
    //     Record 1, every 10 s while any pair cleaned the HUD, and when the
    //     synthesizer goes idle (torn down): b= pairs with the removal in
    //     place that reached the GPU (0-23), restored after the pair (24-47),
    //     restored by the NVIDIA restore list after a pair that failed after
    //     its pack (48-63); c= restores lost (0-15, each logged at once as
    //     record 2), pairs cleaned with 0049's full-size copies instead
    //     (16-39), the seconds counted (40-55).
    //     Record 2, at once, every time: a removal in place reached the GPU
    //     and its restore could not be recorded or executed, so the history
    //     may keep frames without their HUD (the displayed copies and later
    //     pairs can show it missing). b= why (0-7: 1 the pair's list holds no
    //     copy-back for a cleaned frame (its frame or backup missing), 2 the
    //     NVIDIA pair failed after its pack and its restore list was gone, 3
    //     the pair failed after its pack with no restore list recorded), the
    //     losses this session (8-39); c= the work slot (0-7), the views
    //     cleaned in the previous frame (8-15) and in the current (16-23).
    //     Record 3, once per path and reason: the clean path a pair took. b=
    //     1 in place, 2 0049/0054's full-size clean copies; c= why the copies
    //     (0 in place; 1 [ofxr] hud_full_clean_copies, 2 the previous frame's
    //     history cannot be drawn into (no render-target flag), 3 the
    //     current one's).
    //   result=26 (DCS Control 0230), with result=20 while `[ofxr]
    //     hud_helmet_head_lock` is on (never with it off: no new record), when
    //     any synthetic view was re-added: the helmet symbology head-locked on
    //     the headset (xrfg/helmet_head_lock.hpp, GitHub #64). a= views whose
    //     re-add drew the rotation to the eye's predicted orientation at the
    //     synthetic's display time (0-23), views re-added where they were as
    //     before (24-47: no pose for the output, free cadence's slots, a
    //     rotation the pass refused, or a pass with nothing to draw); b= the
    //     correction's mean angle (0-31) and largest (32-63) over the first,
    //     in milli-degrees; c= 0. Counted per view whatever symbol classes it
    //     holds: the classes are known only on the GPU (the class atlas).
    //   result=25 (DCS Control 0143), a frame whose lookup found no slot
    //     (no_slot) while frames pair (one paired within the last second),
    //     at most every 100 ms (xrfg::describe_cockpit_mask_miss): what the
    //     three slots held. a= the display time looked for; b= per slot i
    //     (16 bits at 16i, i = 0-2) its displayTime minus a in 0.1 ms (int16,
    //     -32768 = not pairable), why (48-51: 1 every slot newer, the slot
    //     was reused; 2 the time between the slots' and in none, never
    //     written; 3 every slot older, not committed yet; 4 a slot has the
    //     time but is not pairable; 5 no display time; 6 no pairable slot),
    //     the newest slot (52-53), misses since the previous record that were
    //     not logged (54-63); c= per slot (8 bits at 8i) newestMaskSeq minus
    //     its maskSeq (255: never written), per slot (8 bits at 24 + 8i) its
    //     engineFrame minus the newest slot's (int8), the newest slot's
    //     commit age at the lookup in 0.1 ms (48-63).
    //   result=27 (DCS Control 0272), DCS's motion vectors held off from here
    //     on: over a fifth of the pixels of the last pairs had fallen back to
    //     the flow, and the pairs to come take the flow for the whole image
    //     (xrfg::DcsMotionBackoff). Once per hold, when it begins (result=12's
    //     c 0-15 counts the eyes' pairs held). a= the window's pixels along
    //     their vectors, b= those back to the flow; c= pairs held (0-15),
    //     pairs judged (16-31), the share back to the flow in permille
    //     (32-47).
    //   result=28 (DCS Control 0282), with result=8 while `[ofxr]
    //     cockpit_head_mesh` finds something: cockpit geometry that moves with
    //     the head (the AH-64D's monocle rim). a= its pixels, b= cockpit pixels
    //     between its depth limit (0.12 m) and twice that, both counted per
    //     cell on the GPU over those 10 s; c= generated views the head-mesh
    //     pass drew.
    cockpit_mask,
    // DCS Control (0034): the second synthetic slot of a session that made
    // its ring with one (adaptive 2X/3X at the shallow depth: 3X's second
    // slot only once 3X, or adaptive cadence's frame of three, first needs
    // it). a= the application swapchain, b and c as below.
    //   result=1, wanted: its creation started on a thread of its own; b= why
    //     (1 a switch to 3X, 2 adaptive cadence's frame of three, 3 a scene
    //     change that looked heavy enough for 3X, 4 armed while wanted).
    //   result=2, ready and taken into the ring, before any frame of three
    //     uses it; b= the creation's time in us, c= the bytes its images take
    //     (width x height x layers x 4 x images).
    //   result=3, failed (the session stays at 2X shapes): b= the XrResult
    //     or HRESULT, c= 1 creation refused, 2 an image count unlike the first
    //     slot's, 3 the synthesizer refused the images.
    //   result=4, a switch to 3X (or a frame of three) held at 2X for now:
    //     the slot is not ready yet; b= the target. Once per wait.
    //   result=5 (DCS Control 0270), `[ofxr] private_ring_textures`: the
    //     slot's texture could not be made (video memory full): given back,
    //     the session stays at 2X shapes and tries again; b= failures so far,
    //     c= the time to the next try in ms (5 s, doubling up to 60 s).
    //   result=6 (DCS Control 0281), an image count unlike the first slot's:
    //     given back and tried again, as result=5; b= its images, c= the time
    //     to the next try in ms. After four of them, result=3 with c= 2.
    //   result=7, the same as a ring is made: that slot is made again at
    //     once, up to four times a ring; b= its images, c= the slot.
    synthetic_slot,
    // DCS Control (0039): where synthetics were placed in time, with `[ofxr]
    // slot_content_time`. DCS Control (0057): no longer written (the key is
    // gone); kept so the operations after it keep their numbers.
    content_time,
    // DCS Control (0048): per-real-frame records, only with `[diagnostics]
    // frame_records=1` (see BridgeFlightLogger::frame_records), to line DCS's
    // own hitches up with the layer's hand-overs. All four carry the frame
    // index in result: one count per session, from 1, taken at the
    // application's xrEndFrame; frame_slot, frame_gpu and frame_hold name
    // the frame record they belong to. QPC values are raw QueryPerformanceCounter
    // counts, the clock DCS Control's engine module stamps its frames with
    // (SlotTime poseQpc), so the two logs join on them directly.
    //   frame, at the application's xrEndFrame entry (its thread):
    //     dur_us= its xrWaitFrame's return (as the layer returned it, matched
    //     by the display time it submits) to this entry, the application's
    //     CPU frame as the layer sees it; 0 when that wait is not known.
    //     a= the QPC at the entry.
    //     b= the time since the previous xrEndFrame entry, us (0 the first).
    //     c= the frame's cadence, presenter slots per application frame, in
    //     bits 0-7: adaptive cadence's own (1X 1, 2, 3) where bit 8 is set,
    //     else the frame multiplier (2 for 2X, 3 for 3X); bit 9 adaptive
    //     2X/3X on; bit 10 generation off (menu or hotkey: the frame goes out
    //     as it is, 1X); bit 11 its xrWaitFrame was found (dur_us is real).
    //   frame_slot, when the presenter takes the frame for its slot (the
    //     presenter thread; continuous presenter only, and so only real
    //     frames the presenter hands over):
    //     dur_us= how long after that slot's xrWaitFrame returned it was
    //     taken (late past 2 ms, see submission_timing), 0 not timed.
    //     a= the slot's predicted display time less the display time the
    //     frame was told, the residual display_time_correction measures:
    //     its size in us in bits 0-31, bit 32 set when negative (early);
    //     bits 40-47 the periods late, that residual in whole display
    //     periods rounded (0 on time or early): 1 or more is a frame that
    //     landed that many refreshes after the time it was rendered for.
    //     DCS Control (0059): rounded half down from 0.75 of a period
    //     (xrfg::latency::residual_periods): under 0.75 is 0, 0.75 to 1.5
    //     is 1, and so on; 0048 rounded half up, so a residual of exactly
    //     half a period (5.6 ms at 90 Hz: a frame in its own slot, the grid
    //     half a period off) read 1.
    //     b= the display period, us.
    //     c= the QPC when it was taken.
    //   frame_gpu, when the frame's pair is written on the GPU (the fence the
    //     presenter polls before it hands a first synthetic over, which
    //     follows the copy of the application's frame), stamped by the thread
    //     that already waits on it (the readiness probe: adaptive 2X/3X, or
    //     3X off SteamVR; no wait is added, and frames without a pair have
    //     no record):
    //     dur_us= the frame's xrEndFrame entry to that completion, us.
    //     a= the QPC at the completion (or when the wait gave up).
    //     b= the fences waited (one per generated swapchain).
    //     c= 0 complete, 1 not complete within the probe's 1 s or the device
    //     removed (dur_us is then how long it was waited for).
    //   frame_hold, when the application's xrEndFrame returns (its thread):
    //     how long the layer held the application inside that call, split.
    //     dur_us= the whole hold, exit less entry (the frame record's a).
    //     a= the QPC at the exit.
    //     b= pacing in bits 0-31, us: the presenter's holds on the
    //     application (the once-per-frame hold with its release delay, the
    //     capacity bound, waits for the presenter to drain or to take a
    //     submission; the ApplicationBlockedScope holds); GPU in bits
    //     32-63, us: CPU waits on fences (the layer's copies and synthesis,
    //     the D3D11 bridge; see FrameHoldFenceWait).
    //     c= the rest, us: the layer's own work, its locks, and the
    //     runtime's xrEndFrame where the layer calls it on this thread
    //     (inline, or a submission it waits for).
    frame,
    frame_slot,
    frame_gpu,
    frame_hold,
    // DCS Control (0050): a step of the layer's own that can hold a frame
    // call for a long time, timed (the holds of 55-136 ms in xrEndFrame seen
    // right after DCS leaves its F10 map). dur_us= the step's time, us; a=
    // the same in whole ms; b= the swapchain (results 1, 2, 5, 7) or the
    // session (3, 4, 6); c= as below.
    //   result=1, frame generation armed for a swapchain on the frame path
    //     (ensure_frame_generation: private swapchains, synthesizer,
    //     optical flow), every time it runs; c= 0 armed, 1 declined, 2
    //     handed to a thread of its own (`[ofxr] async_arm`, result=5).
    //   result=2, a lazy swapchain's runtime swapchain made
    //     (create_lazy_runtime_locked), every time; c= 0 made, 1 failed.
    //   result=3, the drain and content lock before a frame passes through
    //     (enter_presenter_exclusive), when it took 1 ms or more; c= 0
    //     drained, 1 the bound ran out, 2 failed.
    //   result=4, the presenter drain before a swapchain or space is made,
    //     enumerated or destroyed (PresenterResourceLifetimeGuard), when it
    //     took 1 ms or more; c= 0.
    //   result=5, frame generation armed on a thread of its own
    //     (`[ofxr] async_arm`) and taken in by a later frame: dur_us and a
    //     the thread's time; c= 0 taken in, 1 the thread failed, 2 what it
    //     made could not be taken in (the optical flow changed meanwhile and
    //     the synthesizer could not follow): both then armed on the frame
    //     path at once, as before (result=1), and so for the rest of that
    //     swapchain's life.
    //   result=6, an application frame's capture waited for a slot the
    //     2X hold was re-presenting from the private image it is about to
    //     write (`[ofxr] pipelined_deep_hold`); c= 0 it went out, 1 the
    //     50 ms bound ran out.
    //     DCS Control (0063): c=2 instead of 1: the bound ran out and the
    //     frame passed through, with no capture into the image the slot
    //     re-presents (before 0063 the capture went ahead and wrote it).
    //   result=7 (DCS Control 0059), an application frame's synthesis
    //     submission (synthesis_pair or synthesis_prime) that took 20 ms or
    //     more, split in whole ms, 16 bits each: c= waiting for the session's
    //     GPU lock (bits 0-15), the D3D11 interop's preparation (16-31), the
    //     synthesizer's submission (32-47), the interop's publish (48-63).
    //     R110 held one prime 210 ms at 1X with no layer wait in it (frame_hold
    //     pacing 1 us, fence waits 0).
    //   Foveated prototype (round 2): result=8, swapchains armed side by
    //     side, the wait on the frame path.
    //   Start-up stall (round 5):
    //   result=9, `[ofxr] warm_private_images`: a frame took private images
    //     to the runtime ahead of their use (add_private_warm_layers); b= the
    //     projection layers added under the frame's own, c= the images
    //     released.
    //   result=10, a runtime xrEndFrame of 4 ms or more: dur_us and a (ms)
    //     the call; b= the thread (0 the presenter's, 1 the application's)
    //     in bits 0-7, the frame's layers in bits 8-15, the views its
    //     projection layers name in bits 16-31, those on private swapchains
    //     in bits 32-47; c= the private swapchains named whose image no frame
    //     had named before.
    //   result=11, one per private swapchain that call named: b= the
    //     swapchain; c= the image's index in bits 0-15, the frames that had
    //     named this image before in bits 16-31 (0: first use), the views
    //     naming the swapchain in this frame in bits 32-39.
    //   result=12, a step of a synthesizer's initialisation
    //     (D3D12FrameSynthesizer::initialize): b= the step (1 root signature
    //     and pipelines, 2 optical-flow resources, 3 GPU timing and cursor
    //     buffers, 4 cockpit mask, 5 DCS motion, 6 work slots, 7
    //     render-target views); c= the image's width in bits 32-63 and
    //     height in bits 0-31.
    slow_step,
    // DCS Control (0066): ofxr_bridge.ini changed while a session runs
    // (embedded::LiveIniWatcher, its own thread, every 250 ms by the file's
    // time and size). One record per change:
    //   result=1, optical flow keys taken in live: a= the new values, b= the
    //     old (embedded::live_flow_code: preset 0 slow, 1 medium, 2 fast in
    //     bits 0-7; nvidia_input_scale in percent, 100, 75 or 50, in bits
    //     8-15; nvidia_bidirectional bit 16; nvidia_occlusion_aware bits
    //     24-31); c= the keys that changed in bits 0-7 (1 nvidia_preset, 2
    //     nvidia_input_scale, 4 nvidia_bidirectional, 8
    //     nvidia_occlusion_aware; DCS Control (0104): 16 the quality keys,
    //     implicit_layer::kFgQualityKeys, whose bits a= and b= carry in bits
    //     32-47) and the control revision from bit 32.
    //     Each session then applies it on its next xrEndFrame (a rebuild
    //     for the flow keys; DCS Control (0123): the quality keys are set
    //     live, result=5) (apply_embedded_control): an embedded_configuration
    //     record with a= that revision follows, its result the
    //     configuration's.
    //   result=2, start-only keys differ from what the session started with
    //     (or are back to it, c=0): c= implicit_layer::kOfxrStartOnlyKeys,
    //     bit i (1 enabled, 2 backend, 4 motion_vectors, 8 d3d11_bridge, 16
    //     deep_pipeline, 32 pipelined_deep_hold, 64 async_arm, 128
    //     adaptive_cadence, 256 hud_symbology, 512 cockpit_mask, 1024
    //     cockpit_depth, 2048 dcs_motion, 4096 smooth_cursor, 8192
    //     cursor_templates, 16384 diag_vram, 32768 visibility_mask, 65536
    //     parallel_eye_synthesis). Not applied: they wait for the next launch.
    //     Since 0095 bit 16384 (diag_vram) is never set here: see result=3.
    //   result=3 (0095), `[ofxr] diag_vram` changed and taken in live: a= the
    //     new value (0 or 1), b= the old. Each session's panel shows or drops
    //     its VRAM line, and its sampler reads memory or stops, from its next
    //     xrEndFrame (apply_live_diag_vram).
    //   result=262 (DCS Control 0262), `[ofxr] presenter_priority` changed and
    //     taken in live: a= the new value (0-2), b= the old. The presenter's
    //     thread follows it at its next slot (presenter_transition 961).
    //   result=4 (0099), `[ofxr] foveated_single_layer` changed and taken in
    //     live: a= the new value (0 or 1), b= the old. Each session's presenter
    //     follows it from its next fresh submission.
    //   result=237 (DCS Control 0237), `[ofxr] release_offset_unfit` changed
    //     and taken in live: a= the new value (0 or 1), b= the old. Each
    //     session follows it at its next 2X release; switched off, the
    //     offset it kept is slept again (presenter_transition 807, b 2).
    //   result=1257 (DCS Control 0257), `[ofxr] triple_depth_keep` changed and
    //     taken in live: a= the new value (0 or 1), b= the old. Each session
    //     follows it at its next release.
    //   result=5 (DCS Control 0123), what one synthesizer composes with, each
    //     time that is set: a= the quality keys it holds (bits 0-15 since
    //     0282, before 0-7, kFgQuality*), why (16-23: 1 made, 2 a quality key set live without
    //     a rebuild, 3 rebuilt), the composition's quality bits those keys
    //     give it (32-63, 0 off the NVIDIA backend; bits 24-31 are
    //     0); b= the application's
    //     swapchain; c= 1 a foveated periphery layer's swapchain, else 0.
    //   result=6, the picture at nvidia_input_scale is larger than the card's
    //     optical flow takes (RTX 20 cards): a= the scale asked for in percent
    //     (bits 0-7) and the smaller one used instead (8-15; 0 none fits, and
    //     FidelityFX takes over); b= the size asked for, c= the largest the
    //     card takes, width in bits 32-63 and height in 0-31. Once per process
    //     for each pair of scales.
    //   result=1278 (HUD fix), a synthesizer's still mask, once: a= 1 made,
    //     b= its width in bits 32-63 and height, c= its views; or a= 0 it
    //     could not be, b= the HRESULT (`[ofxr] hud_fix` does nothing there).
    //   result=1280 (HUD fix), a session's start: a= bits 1 NVIDIA's flow (the
    //     fix can run), 2 foveated layers, 4 hud_symbology; b= 1 on, 0 off.
    //   result=1281 (HUD fix), it runs, once a session: a= the generated images
    //     drawn with it so far, b= the pairs of frames whose still mask was made.
    //   result=1282 (HUD fix), what it did since the last such record, 5 s
    //     after 1281, then every 30 s while it runs and when it is turned off:
    //     a= generated images drawn with it, b= pairs of frames.
    //   result=1283 (HUD fix), after a 1282, one per picture size: a= width in
    //     bits 32-63 and height, b= the eyes' pictures looked at, c= in tenths
    //     of a percent: of them with something kept still (bits 0-15), before
    //     the eye (16-31), in the cockpit (32-47); of their area (48-63).
    live_settings,
    // Foveated frame generation (`[ofxr] foveated_layers`): the session's
    // state, one record each time it changes (the application's xrEndFrame).
    //   result=1, "foveated mode active": a frame with two projection layers
    //     or more went through frame generation, one synthesizer per layer.
    //     a= the frame's projection layers in bits 0-7, its swapchains in
    //     bits 8-15, the largest array size among them in bits 16-23, the
    //     optical-flow backend in bits 24-31 (1 NVIDIA, 0 FidelityFX), and
    //     the keys from bit 32: 1 foveated_uncovered_alpha, 2
    //     foveated_uncovered_exact, 4 foveated_uncovered_fill at 1 or 2, 8
    //     at 2, 16 warm_private_images, the ramp's width in bits 40-47.
    //     b= a periphery swapchain's width in bits 32-63 and height in bits
    //     0-31; c= the same of a focus swapchain.
    //   result=2, "foveated mode not applied" although the key is on: a= the
    //     reason, 1 the frame has a single projection layer (the application
    //     submits the composed image: generation runs as without the key),
    //     2 frame generation could not be armed for the frame's swapchains
    //     (the runtime refused a private swapchain, or the session's budget:
    //     the frame passes through); b= the frame's projection layers; c= its
    //     swapchains.
    //   result=3 (DCS Control 0089), the role a swapchain is about to be armed
    //     with, once per swapchain and role: a= the application's swapchain,
    //     b= 1 the periphery layer's (the optical flow at
    //     `foveated_periphery_flow_scale`, the small-sprite cursor detection),
    //     0 the focus layer's, plus 256 when the widest field of view alone
    //     would have named another layer in that frame (the focus views came
    //     unfilled: a headset not tracked at the session's first frame), plus
    //     512 (0094) when every projection layer was opaque and the layer
    //     order named the periphery (Quad Views' opaque focus);
    //     c= the swapchain's width << 32 | height.
    //   result=4 (DCS Control 0099), the foveated single layer's state, on the
    //     presenter thread, each time it changes: a= 1 composing (the frame
    //     went down as one opaque projection layer), 0 the two layers as
    //     before (the key off, live or at the start), 2 not possible for this
    //     frame (b says why: 1 not a D3D12 session, 2 an image the layer does
    //     not hold, 3 the composition could not be prepared (composer,
    //     swapchain or its image), 4 the views do not pair up, 5 (0101) a
    //     refusal that passes, 6 (0279) the runtime has not given the composed
    //     image back in time: waited for again at the next frame, c= the waits
    //     that ran out so far; the tenth image so late: 3 (0286)); b= the reason
    //     (0 none); c= the composed swapchain's width << 32 | height (0 none
    //     yet), for b=2 instead the images the frame still held << 32 | 1
    //     with a binding queue of the layer's own.
    //   result=5 (0099), the composed swapchain made: a= its format, b= width
    //     << 32 | height, c= array size << 32 | image count; or refused (a= 0,
    //     b= the runtime's result).
    //   result=6 (0099), every 900 compositions: a= how many so far, b= the
    //     mean GPU time of the last ones in microseconds, c= the largest.
    //   results 7-10 (DCS Control 0258), `[ofxr] private_ring_textures`:
    //     result=7 a ring slot is a texture of the layer's: a= the swapchain,
    //     b= its bytes, c= the images of the runtime swapchain beside it;
    //     result=8 a texture copied to a runtime swapchain for a frame that
    //     was not composed (the first copy, and whenever that swapchain had to
    //     be made again: b= 1), c= copies so far; result=9 one that could not
    //     be: a= 1 no runtime swapchain (c= the ms until one is asked for
    //     again, 0280), 2 its image, 3 the copy; result=10 a
    //     runtime swapchain given back, unused for 3 s: a= it, b= its images,
    //     c= copies so far.
    //   result=11 (DCS Control 0277), `[ofxr] composed_ring_textures`: the one
    //     runtime swapchain a swapchain's texture slots are shown through: a=
    //     it, b= an image's bytes, c= its images; results 7 to 10 as above
    //     (7 with c= 0).
    //   result=12 (DCS Control 0278), `[ofxr] current_in_place`: a= 1 the
    //     swapchain b's real frames are shown from the history's c textures
    //     (its 7s then have b= 0); a= 2 the application wanted a texture a
    //     frame not yet handed over holds: b= the texture, c= the wait in
    //     microseconds, plus 1 << 32 when the frame lost it (it then shows
    //     what was shown last); a= 3 a frame that had lost it; a= 0 the key
    //     does not apply to swapchain b: c= 1 no texture slots (0258), 2 free
    //     cadence, 3 hud_symbology, 4 textures one queue at a time may use.
    foveated_mode,
    // DCS Control (0145): a pair synthesis (0255: or a prime, flag 8, with
    // checks 1 and 4 only) refused as busy (ERROR_BUSY from
    // submit_pair's nonblocking checks; generation_prepare result=19 follows
    // for the frame), and `[ofxr] busy_wait_us`, the bounded wait on that
    // one fence. a= the application's swapchain; b= the check in bits 0-7
    // (xrfg::PairBusyCheck: 1 the current destination, 2 the synthetic
    // destination, 3 3X's second synthetic destination, 4 every work slot, 5
    // (0264) the last read of the history slot the frame reads from, asked only
    // while a wait bound applies to the frame and then with c on that read's
    // fence; 0 none any more when asked again, or, with no bound, possibly
    // that read), flags in bits 8-15 (1 a focus
    // layer's swapchain under foveated_layers, 2 an earlier swapchain of the
    // same frame had paired, 4 the pair asked for 3X's second synthetic, 8 a
    // prime: the real frame of adaptive cadence's 1X, or after a reset; 0256:
    // 16 a pass-through would have a runtime swapchain made again), the
    // frame's wait bound in us in bits 32-47 (one bound for all the frame's
    // swapchains); c= the fence distance (submissions
    // the GPU was short of the value that check waits for) when first seen.
    //   Check 5 only of a history that copies (a D3D12 application's, or
    //   where a swapchain cannot be read in place).
    //   result=1, refused: the pair is given up (dur_us= how long the bounded
    //     wait ran before it was, 0 without one).
    //   result=2, the bounded wait kept it: the fence came within the bound
    //     and the pair went on as usual (dur_us= the wait, the time the
    //     application's thread was held for it).
    //   result=3, diagnostic, with logging only: when the fence of a refused
    //     check came after all (dur_us= microseconds from the refusal,
    //     measured on a thread-pool wait: nothing waits for it), i.e. the
    //     wait a bound that large would have needed. One at a time per
    //     session; a pending one is given up for a new refusal when its fence
    //     changed or it is a second old; none when the fence never comes.
    //   result=4, not refused, with logging only: of one swapchain's history
    //     read in place, a= the reads queued while the texture's last read was
    //     still on the GPU (the GPU orders them), b= all its reads, c= the
    //     window in ms. The first at once, then every 10 s with any: a window
    //     without a queued read writes nothing, so the records of a flight
    //     added up do not give the share of all its reads.
    synthesis_busy,
    // DCS Control (0156): the GPU time of the layer's copies, with
    // `[diagnostics] copy_timers=1` (a developer key; the app never writes
    // it) and logging on. Once per application frame, at its xrEndFrame
    // (its thread), one record per kind of copy that finished on the GPU
    // since the previous frame's (xrfg/copy_gpu_timer.hpp): result= the kind
    // (0 bridge: the shared texture into a runtime image; 1 history capture;
    // 2 current: the real frame into its private output after a pair; 3 a
    // repeated pair's copy; 4 a prime; 5 the HUD symbology's clean copy,
    // backups and restore; 6 the cockpit mask's rectangles, copy queue);
    // dur_us= their summed GPU time, us (timestamps around each copy and its
    // barriers); a= how many; b= the bytes they moved; c= the application
    // frame's number (from 1, the session's xrEndFrame calls) in bits 0-39
    // and, in bits 40-55, copies of that kind that went untimed (every
    // timestamp pair in flight). Nothing for a frame with no finished copy.
    copy_gpu,
    // DCS Control (0224): the pose drift diagnostic (GitHub #64), with
    // `[diagnostics] pose_drift=1` (a developer key; the app never writes
    // it) and logging on (xrfg/pose_drift.hpp). For every image handed to
    // the runtime, the angle between its submitted pose and the runtime's
    // predicted pose at its display time, by its place in the pair; one
    // record per place and one for the head speed per 10 s of display time,
    // from the thread that submits:
    //   result=0-3 (0 real, 1 first synthetic, 2 second synthetic, 3
    //     repeat): dur_us= samples; a= mean | p90 << 32, b= max | expected
    //     mean (head speed x |rendered - shown display time|) << 32, angles
    //     in micro-degrees; c= the mean rendered - shown display time in us
    //     (int32) | window number << 32. None for a place without samples.
    //   result=8: dur_us= the window's span (display time, us); a= mean |
    //     p90 << 32, b= max | samples << 32 (head speed, milli-degrees per
    //     second); c= failed locates | window number << 32.
    //   result=9, once per session at its first sample: a= the view
    //     configuration, b= views located, c= the projection's views.
    //   result=10 (DCS Control 0230), not the diagnostic: every 10 s while
    //     `[ofxr] hud_helmet_head_lock` plans the synthetics' display poses
    //     (xrfg/helmet_head_lock.hpp), with logging on. Counted when planned
    //     (the application's xrEndFrame of a pairable frame), not when the
    //     frame became a pair: a frame that then primes or passes through
    //     counts too. a= frames planned, one synthetic posed or both (0-23),
    //     frames with none (24-47), the last reason for an output without a
    //     pose (48-55: 1 no locate or it failed, 2 no display time, 3
    //     projection layers in different spaces, 4 free cadence's slots);
    //     b= the last planned frame's display time minus its real frame's, us
    //     (int32), 0 for an output without a pose: the first synthetic
    //     (0-31), the second (32-63); c= bit 0 / bit 1: that synthetic's time
    //     from the measured offsets (else the plan), frames posed in part
    //     (8-23: the 3X second synthetic without a pose, say), the shown
    //     offsets' restarts since the last record (24-39: stalls, refresh
    //     rate changes, session state changes, recentres).
    pose_drift,
    // DCS Control (0284, GitHub #86): how the application's frame thread spent
    // a frame whose own part (xrBeginFrame returned, xrEndFrame not yet
    // called) went over 1.5 times the median of the 21 before it and over 5 ms
    // more (xrfg/stall_note.hpp). `[diagnostics] stall_note`, default 1, with
    // logging only. A session writes 4000 lines of 1 and 2 at most.
    //   result=1, the frame, at its xrEndFrame: dur_us= the part; a= the time
    //     its thread ran, us (0-31; the rest it was ready or waiting), the
    //     median, us (32-63); b= the processor at the start (0-15) and the end
    //     (16-31), their classes (32-39, 40-47: EfficiencyClass in the low
    //     four bits, higher is faster, SchedulingClass in the high four), the
    //     samples taken (48-55), bit 56 the running time could not be read,
    //     GPU waits this layer queued on the application's context in this
    //     frame whose fence had not completed (57-63, the D3D11 bridge);
    //     c= the time inside this layer's swapchain calls, us (0-31), the
    //     frame's number (32-63).
    //   result=2, a sample while the frame was still open, two at most, 3 ms
    //     apart, four frames a second at most: dur_us= the time since the
    //     part began; a= the thread's KTHREAD_STATE (0-7: 1 ready, 2 running,
    //     3 standby, 5 waiting, 7 deferred ready), its KWAIT_REASON (8-15,
    //     while waiting: 4 or 11 Sleep, 6 or 13 a kernel object, 37 a lock or
    //     WaitOnAddress), priority (16-23), the layer's call it is in (24-31:
    //     1 acquire, 2 wait, 3 release), the presenter's state (32-39, 0 no
    //     presenter) and reason (40-47), logical processors (48-63); b= the
    //     thread's context switches (0-31: the same in both samples is one
    //     single wait), threads running (32-47) and ready (48-63) in the whole
    //     system; c= the same in this process (0-15, 16-31), the frame's
    //     number (32-63).
    //   result=9, totals each 30 s and at the end, never capped: a= frames
    //     (0-31), stalled ones (32-63); b= the stalled parts together, us
    //     (0-31), of it running (32-63); c= samples that saw the thread
    //     running, ready, waiting, other (16 bits each).
    //   result=8, beside each 9: a= frames with such a pending GPU wait, b=
    //     stalled frames with one.
    stall_note,
    // "Fast head-turn compensation" (docs/EDGE_LEAD.md, xrfg/edge_lead_layer.hpp), nothing while it is off. Results 2 to 8 and 10 are written every
    // 10 s and before each new 1, and count from the last 1. "x, y" is x in bits 0-31, y in bits 32-63.
    //   result=1, the keys as followed from here on: a= edge_lead (0-15), edge_lead_light_ms (16-31, signed), edge_rim
    //     (32-39); b= the display time they count from; c= 1 the runtime tells its clock (else it is estimated), 2 the block
    //     for the other layers is there, 4 the runtime gave no spaces to ask the head in: nothing is done, 8 the runtime
    //     leaves no room for a rim.
    //   result=2, the forecast: a= display times answered, of them turned; b= the turn's mean, its most (1/1000 degree);
    //     c= the head's noise at rest (1/1000000 degree), how far ahead the runtime predicts itself (us; 4294967295: as far
    //     as DCS asks, or not known yet: move the head).
    //   result=3, the lead: a= real pictures with an expected hand-over, of them handed over within 11 ms of it; b= the
    //     distance's mean, its most (us); c= its signed mean (us, int32; positive: later than forecast).
    //   result=4, the layer's own questions for the head: a= how many, of them without an answer; b= mean, most (ns).
    //   result=5, DCS's views as they came back in xrEndFrame against what it was given: a= compared, no match (another
    //     space or display time); b= eye places changed, directions changed; c= the most, 1/1000000 m, 1/1000 degree.
    //   results 6, 7, 8, the strip without a picture at the worse side of the view, at 20-60, 60-100 and over 100 deg/s of
    //     head speed (missing_strip, xrfg/edge_lead_stats.hpp), 1/1000 degree: dur_us= pictures, repeats included; a= as
    //     without the option, median, worst tenth; b= with the forecast, the same; c= the widest, without and with. A rim
    //     covers its width of it.
    //   result=9, the composed images were made with a rim: a= pixels left, right of the left eye's picture; b= the picture's
    //     own width, height.
    //   result=10, the strip as in results 6 to 8 of the pictures shown at under 20 deg/s that DCS asked for at 60 deg/s or
    //     more: the head stopped or turned back meanwhile.
    edge_lead,
};

struct BridgeFlightToken {
    std::uint64_t sequence{};
    std::int64_t start_counter{};
};

class BridgeFlightLogger final {
public:
    BridgeFlightLogger() noexcept;
    ~BridgeFlightLogger();

    BridgeFlightLogger(const BridgeFlightLogger&) = delete;
    BridgeFlightLogger& operator=(const BridgeFlightLogger&) = delete;

    void initialize(const std::filesystem::path& module_directory) noexcept;
    // DCS Control (0063): the explicit end of the log, never under the
    // loader lock: the writer thread joined, the file closed. The Impl
    // stays allocated until the destructor, so a caller still logging is
    // safe; nothing is written after the close.
    void shutdown() noexcept;
    // DCS Control (0063): the layer's last xrDestroyInstance: the writer
    // thread stopped and joined (by its handle, at most 2 s) before the
    // loader unloads the layer; logging goes on on the callers' threads,
    // and the destructor closes the file without waiting on any thread.
    // DCS Control (0065): then the close record (op=logger, see logger),
    // flushed, with the file left open; in the synchronous mode too.
    void stop_writer() noexcept;
    // DCS Control (0063): an xrCreateInstance after stop_writer, the layer
    // still loaded: the writer thread again.
    // DCS Control (0065): first the reopen marker (c=5), when stop_writer
    // wrote a close record; in the synchronous mode too.
    void resume_writer() noexcept;
    // DCS Control (0063): tests only. The writer thread exists and runs.
    [[nodiscard]] bool test_writer_running() const noexcept;

    [[nodiscard]] bool enabled() const noexcept;
    [[nodiscard]] std::filesystem::path log_path() const;
    // DCS Control (0042): tests only. Every later wrap fails as a file that
    // cannot be cut back would: logging stops at the cap with a last line.
    // DCS Control (0046): a wrap is a rotation to <name>.prev<ext> first,
    // with a truncate as its fallback; this fails both.
    void test_fail_wraps() noexcept;

    // DCS Control (0051): tests only. The writer thread's counters: lines
    // dropped by a full buffer, lines in the buffer, WriteFile calls, and
    // those made on a thread other than the writer (all of them with
    // flush_each_event=1, none otherwise).
    // DCS Control (0063): `dropped` counts only the full buffer's drops;
    // `oversized` the lines too long for a buffer slot (none today).
    // DCS Control (0154): `writer_wakes` the writer thread's wake-ups.
    struct TestCounters {
        std::uint64_t dropped{};
        std::uint64_t oversized{};
        std::uint64_t queued{};
        std::uint64_t file_writes{};
        std::uint64_t caller_file_writes{};
        std::uint64_t writer_wakes{};
    };
    [[nodiscard]] TestCounters test_counters() const noexcept;
    // Holds the writer thread as a stalled disk would (until false).
    void test_pause_writer(bool paused) noexcept;
    // Waits until every line logged before the call is in the file.
    void test_flush() noexcept;
    // DCS Control (0152): tests only. The counter the lines' ms= field
    // counts from (0 before initialize).
    [[nodiscard]] std::int64_t test_origin_counter() const noexcept;

    // DCS Control (0048): `[diagnostics] frame_records=1` with logging on:
    // write the per-real-frame records (BridgeFlightOperation::frame). One
    // relaxed load, so a caller can test it on every frame for nothing.
    [[nodiscard]] bool frame_records() const noexcept {
        return frame_records_.load(std::memory_order_relaxed);
    }
    // DCS Control (0053): `[diagnostics] hud_capture=N` with logging on, a
    // developer key (the app never writes it): how many HUD capture sets
    // per eye to write next to the log (D3D12HudCaptureOptions); 0 none.
    [[nodiscard]] std::uint32_t hud_capture() const noexcept {
        return hud_capture_.load(std::memory_order_relaxed);
    }
    // DCS Control (0150): the JoinProbe in the layer (records 913, 914, 916:
    // when the runtime's queue got past a hand-over's join), with logging on
    // and `[diagnostics] join_probe=1` (a developer key, the app never writes
    // it) or frame_records=1. Off: no probe fence Signals on the runtime's
    // queue and no probe thread. One relaxed load.
    [[nodiscard]] bool join_probe() const noexcept {
        return join_probe_.load(std::memory_order_relaxed);
    }

    // Places a QueryPerformanceCounter value on this log's own timeline,
    // so a GPU timestamp calibrated to QPC can be compared directly with
    // the ms column of every other record.
    [[nodiscard]] std::int64_t microseconds_for_counter(
        std::int64_t counter) const noexcept;

    [[nodiscard]] BridgeFlightToken begin(
        BridgeFlightOperation operation,
        std::uint64_t a = 0,
        std::uint64_t b = 0,
        std::uint64_t c = 0) noexcept;

    void end(
        BridgeFlightToken token,
        BridgeFlightOperation operation,
        std::int64_t result,
        std::uint64_t a = 0,
        std::uint64_t b = 0,
        std::uint64_t c = 0) noexcept;

    void event(
        BridgeFlightOperation operation,
        std::int64_t result = 0,
        std::uint64_t a = 0,
        std::uint64_t b = 0,
        std::uint64_t c = 0) noexcept;

    // DCS VR Control (0004): an instant record that carries a duration
    // measured elsewhere (a GPU span) in its dur_us column.
    void timed_event(
        BridgeFlightOperation operation,
        std::int64_t result,
        std::uint64_t duration_us,
        std::uint64_t a = 0,
        std::uint64_t b = 0,
        std::uint64_t c = 0) noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
    std::atomic<bool> frame_records_{false}; // DCS Control (0048)
    std::atomic<std::uint32_t> hud_capture_{0}; // DCS Control (0053)
    std::atomic<bool> join_probe_{false}; // DCS Control (0150)
};

// DCS Control (0048): how long the calling thread has waited on the CPU for a
// GPU fence (the layer's copies and synthesis, the D3D11 bridge), in ns,
// summed for good; the frame_hold record takes an xrEndFrame's share as the
// difference across the call. Header-only, so every library in the layer
// adds to the one count. Timed only with frame_records on (set by the
// logger's initialize): otherwise a wait costs one relaxed load more.
inline std::atomic<bool> g_frame_hold_timing{false};
inline thread_local std::int64_t t_fence_wait_ns = 0;

struct FrameHoldFenceWait {
    bool timed{g_frame_hold_timing.load(std::memory_order_relaxed)};
    std::chrono::steady_clock::time_point started{
        timed ? std::chrono::steady_clock::now()
              : std::chrono::steady_clock::time_point{}};
    FrameHoldFenceWait() = default;
    FrameHoldFenceWait(const FrameHoldFenceWait&) = delete;
    FrameHoldFenceWait& operator=(const FrameHoldFenceWait&) = delete;
    ~FrameHoldFenceWait() {
        if (timed) {
            t_fence_wait_ns += std::chrono::duration_cast<std::chrono::nanoseconds>(
                std::chrono::steady_clock::now() - started).count();
        }
    }
};

[[nodiscard]] BridgeFlightLogger& bridge_flight_logger() noexcept;
void initialize_bridge_flight_logger() noexcept;

} // namespace xrfg
