#pragma once

#include <cstdint>
#include <memory>
#include <span>

#include <d3d11_4.h>
#include <d3d12.h>
#include <windows.h>

namespace xrfg {

// How the application's image reaches the runtime's for one bridged
// swapchain. Logged in the swapchain's d3d11_bridge record.
enum class D3D11BridgePath : std::uint32_t {
    // The application renders straight into the shared texture.
    direct = 0,
    // The application renders into a depth texture of its own; at release
    // it is copied into a shared texture of the typeless family, because
    // the driver refused to share a depth texture.
    depth_copy = 1,
    // The application renders into a multisampled texture of its own; at
    // release it is resolved into the single-sample shared texture. The
    // runtime's swapchain is single-sample.
    resolve = 2,
    // The application renders into a mipmapped texture of its own; at
    // release mip 0 of each slice is copied into a single-mip shared texture
    // and from there into mip 0 of the runtime's image. D3D11 will not open
    // a shared D3D12 texture with more than one mip in any combination of
    // format, flags or array size (measured with Cyberpunk 2077's four-mip
    // swapchains). The runtime's lower mips are not written, as on the
    // direct D3D11 path, where the synthesis also carries mip 0 only.
    mip_copy = 3,
    // Depth the driver will share in no form: the packed depth-stencil
    // families, where D3D11 opens neither a depth-flagged nor a bare
    // typeless shared texture (measured with Ready or Not's
    // D32_FLOAT_S8X24_UINT and with D24_UNORM_S8_UINT on the same GPU).
    // The application renders into a depth texture of the layer's and
    // nothing reaches the runtime's image; the layer strips
    // the depth information naming this swapchain from every submission, so
    // the runtime composes without depth, as it does for the many titles
    // that never submit any. The alternative was failing the creation, which
    // a title may not survive.
    depth_private = 4,
};

struct D3D11BridgeSwapchainDescription {
    // The format and sample count the application asked for.
    DXGI_FORMAT requested_format{DXGI_FORMAT_UNKNOWN};
    std::uint32_t requested_sample_count{1};
    bool unordered_access{};
    bool depth_stencil{};
};

// One application swapchain of a bridged D3D11 session: the runtime owns
// D3D12 images, the layer owns D3D12 shared textures of the same shape, and
// the application renders into those textures through D3D11 views - or,
// for depth the driver will not share and for multisampling, into a D3D11
// texture of its own that the release step copies or resolves into the
// shared one. See SessionState::d3d11_bridge in the layer for why the
// runtime is handed a D3D12 session at all.
//
// The two sides are ordered on shared fences. The CPU waits are
// wait_for_idle at teardown and, in the copy paths, a wait of at most 2 s
// for a copy list whose previous use the layer's queue has not finished
// (which fails as "no copy" if it is still unfinished). DCS VR Control
// (0006): two fences, one per direction - the application's context signals
// the hand-over on one, the layer's queue its reads on the other - so that
// neither fence ever has two signallers racing it backwards.
class D3D11BridgeSwapchain final {
public:
    D3D11BridgeSwapchain();
    ~D3D11BridgeSwapchain();
    D3D11BridgeSwapchain(const D3D11BridgeSwapchain&) = delete;
    D3D11BridgeSwapchain& operator=(const D3D11BridgeSwapchain&) = delete;

    // Creates one shared texture per runtime image, in the runtime image's
    // own format and shape, and whatever application-side texture the path
    // needs. Fails, with the stage in `failure_stage`, if nothing shareable
    // can be made for the shape.
    [[nodiscard]] HRESULT initialize(
        ID3D11Device* d3d11_device,
        ID3D11DeviceContext* d3d11_context,
        ID3D12Device* d3d12_device,
        ID3D12CommandQueue* d3d12_queue,
        std::span<ID3D12Resource* const> runtime_images,
        const D3D11BridgeSwapchainDescription& description,
        std::uint32_t* failure_stage) noexcept;

    [[nodiscard]] D3D11BridgePath path() const noexcept;
    [[nodiscard]] DXGI_FORMAT shared_format() const noexcept;
    // What the application is given: the shared textures on the direct
    // path, its own textures on the others.
    [[nodiscard]] std::span<ID3D11Texture2D* const> d3d11_images() const noexcept;
    [[nodiscard]] std::span<ID3D12Resource* const> shared_images() const noexcept;

    // The application is about to render into image `index` (its wait
    // returned): its context waits, on the GPU, for the layer's last read of
    // the shared texture.
    [[nodiscard]] HRESULT before_write(std::uint32_t index) noexcept;

    // The application released image `index`: on the copy and resolve paths
    // the application's texture is moved into the shared one first; then its
    // context signals, the layer's queue waits and copies the shared texture
    // into the runtime's image. What the layer queues after this on the same
    // queue - the history capture - reads the shared texture in order.
    //
    // A swapchain the application keeps releasing but never names in a
    // submitted frame (DCS through Quad Views: the four quad-view swapchains
    // are composited by the layer above and never reach the runtime) stops
    // copying into the runtime's images once frame_ended has seen it go
    // unsubmitted for kUnsubmittedFramesBeforeSkip frames in a row. Such a
    // release does nothing on either queue and returns S_FALSE: the caller
    // must then queue nothing that reads the shared texture (the layer skips
    // the frame-generation history capture with it), because no hand-over
    // orders the layer's queue after the application's rendering. The
    // decision is taken under the bridge's own lock, so it cannot disagree
    // with what the release did.
    [[nodiscard]] HRESULT release(std::uint32_t index) noexcept;

    // Once per application xrEndFrame of the session, before the frame goes
    // downstream: `submitted` says whether the frame names this swapchain.
    // A swapchain that skipped its copies and is named again gets the image
    // it released last copied now, ahead of the submission, and never skips
    // again. Returns S_FALSE when it queued such a copy (the caller then
    // marks the release for the runtime's queue), S_OK otherwise.
    [[nodiscard]] HRESULT frame_ended(bool submitted) noexcept;

    // Whether a release copies into the runtime's image right now.
    [[nodiscard]] bool copies_on_release() const noexcept;

    // DCS VR Control (0006). While frame generation rewrites the frames onto
    // the layer's own private swapchains and nothing the runtime is given
    // names this swapchain, nothing reads the runtime's image of it, and the
    // copies into it were for nothing (2 x 116 MB per frame for DCS, 0.3-0.4
    // ms of GPU). With deferral on, a release still
    // hands the shared texture over to the layer's queue - the history
    // capture reads it - and returns S_OK, but copies nothing; the image is
    // remembered. Whatever submission does name the swapchain directly (a
    // pass-through, a quarantine, a disarm, a fallback of any kind) must call
    // catch_up() before it goes downstream, exactly as frame_ended does for
    // a skipped swapchain. A release that copies again (deferral off) drops
    // whatever was left behind. Skipping (above) takes precedence.
    void set_defer_copies(bool defer) noexcept;
    [[nodiscard]] bool defers_copies() const noexcept;
    // The image a deferred release left without its copy, copied now on the
    // session's queue. S_FALSE when a copy was queued (the caller then marks
    // the release for the runtime's queue), S_OK when nothing was left
    // behind. An image the unsubmitted skip left behind is frame_ended's.
    [[nodiscard]] HRESULT catch_up() noexcept;

    static constexpr std::uint32_t kUnsubmittedFramesBeforeSkip = 30;

    // Everything the layer will read from image `index` this frame has been
    // queued: signal, so the next before_write of this image waits for it.
    // DCS Control (0236): S_FALSE, and no signal, after a release that was
    // skipped: nothing reads that image, and the next before_write waits only
    // for a read made before it, if there was one.
    [[nodiscard]] HRESULT mark_read(std::uint32_t index) noexcept;

    [[nodiscard]] HRESULT wait_for_idle() noexcept;

    // DCS VR Control (0004): the GPU time of this swapchain's copies into
    // the runtime's images that have completed since the last call, in
    // nanoseconds (two timestamps around each copy list on the layer's
    // queue, read back without waiting). Part of the layer's own GPU cost
    // per application frame, for adaptive 2X/3X. Zero where the queue
    // cannot time.
    [[nodiscard]] std::int64_t consume_copy_gpu_nanoseconds() noexcept;

    // DCS VR Control (0008): virtual mode - the layer's lazy runtime
    // swapchains. The runtime's images go (the layer destroys the runtime
    // swapchain they came from right after initialize, and makes one again
    // only when a frame names this swapchain directly), and the bridge
    // copies into a runtime image only when the layer hands it one
    // (copy_pending_to). `extra_images` more shared textures (and the
    // application's own textures their path needs) are made like the
    // others; the application then sees image_count() images.
    //
    // In virtual mode a release always hands the shared texture over to the
    // layer's queue and copies nothing (as a deferred release does), unless
    // the swapchain is skipping (kUnsubmittedFramesBeforeSkip), when it
    // returns S_FALSE as before; set_defer_copies and catch_up have no
    // effect; frame_ended copies nothing. A virtual swapchain starts out
    // skipping: until a frame names it, its releases are neither handed
    // over nor captured (DCS's quad-view swapchains behind Quad Views never
    // are, and never cost a runtime swapchain at all).
    [[nodiscard]] HRESULT make_virtual(std::uint32_t extra_images) noexcept;
    [[nodiscard]] bool is_virtual() const noexcept;
    // Images the application sees: the runtime's count, plus the extra ones
    // of virtual mode.
    [[nodiscard]] std::uint32_t image_count() const noexcept;
    // Virtual: a released image whose content no runtime image has yet.
    [[nodiscard]] bool has_pending_copy() const noexcept;
    // Virtual: the image released last into `runtime_image` (a runtime
    // image the caller has acquired and waited, in RENDER_TARGET), on the
    // layer's queue, handing it over first if its release did not. S_FALSE
    // when a copy was queued, S_OK when nothing was pending.
    [[nodiscard]] HRESULT copy_pending_to(ID3D12Resource* runtime_image) noexcept;
    // DCS Control (0045): virtual: the image copy_pending_to copied last,
    // into `runtime_image` again (acquired and waited, as there), while the
    // application has not written it since - for a runtime image the layer
    // could not release after that copy, when nothing newer is pending.
    // S_FALSE when a copy was queued, S_OK when there is none to copy.
    [[nodiscard]] HRESULT copy_last_to(ID3D12Resource* runtime_image) noexcept;
    [[nodiscard]] bool has_last_copy() const noexcept;
    // Every copy into a runtime image has completed on the GPU (true when
    // there has been none). Does not wait.
    [[nodiscard]] bool copies_complete() const noexcept;
    // DCS VR Control (0008): a read of shared texture `index` made on another
    // queue (frame synthesis reading the history in place) completes when
    // `fence` reaches `value`. The application's next write of it waits for
    // that too: at before_write, if the read is still running, the layer's
    // queue waits for it and signals after, and the application's context
    // waits for that signal - so no queue waits on another unless the read is
    // in fact still running when the texture is wanted again.
    void note_external_read(
        std::uint32_t index, ID3D12Fence* fence, std::uint64_t value) noexcept;
    // DCS Control (0042): tests only. The next `count` copies into a runtime
    // image fail as a busy copy list would (ERROR_TIMEOUT), after their
    // hand-over.
    void test_fail_next_copies(std::uint32_t count) noexcept;
    // Tests only: how often before_write queued a wait on the application's context.
    [[nodiscard]] std::uint64_t context_waits() const noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace xrfg
