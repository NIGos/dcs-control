// Which eye's data the layer gives each view of the application's projection layer, at 2X, seen in the generated
// images a pretend runtime is handed. xrfg_layer_bare_views_tests <layer DLL> and
//   quad     one layer of four views, an image each: a headset runtime's own Quad Views (xrfg::mark_bare_view, called
//            with the layer's count)
//   stereo   the two images the bundled Quad Views composes: not marked
// The pictures are grey and hold helmet symbols, each of the four views' at a place of its own, brighter in every other
// frame; the engine module names the same ones. The layer takes the symbols it was given out of both frames and puts
// one frame's back: with a view's own the generated image holds them as one of the two frames does, and nothing else
// (the two frames are plain grey without them, so the optical flow has no say); another view's leave traces at their
// places, and its own are left in, mixed of both frames. Quad: each image its own view's; stereo: the eye's wide ones
// and, inside the focus rect, its focus ones, which a marked view would not have.
// The symbols and not the cockpit mask, which goes by the same eye: all it does is keep the optical flow out of the
// cockpit, and FidelityFX's flow moves next to nothing on WARP. Every read waits for the GPU: no verdict depends on
// time. The images of a frame are copied together, in one wait: on a busy PC each wait can take half a second.
#define main existing_call_chain_main
#include "layer_call_chain.cpp"
#undef main

#include "xrfg/dcsvr_cockpit_mask.h"
#include "xrfg/dcsvr_symbology.h"

namespace {

namespace cm = dcsvr_cockpit_mask;
namespace csy = dcsvr_symbology;

constexpr UINT kWidth = 256, kHeight = 192;
constexpr UINT kMaskDivisor = 8, kMaskWidth = kWidth / kMaskDivisor, kMaskHeight = kHeight / kMaskDivisor;
constexpr float kEdge = 0.8F; // the tangent of a wide view's edges; a focus view's is half that, about the same middle
constexpr int kJudgedFrames = 4, kMostFrames = 120; // judged: two of each parity
constexpr std::uint8_t kGrey = 128;
constexpr std::array<float, 2> kLight{0.1F, 0.3F}; // the symbols' own linear light in the even and the odd frames
constexpr int kClose = 5; // codes; the symbols of the two frames are 38 apart

using Picture = std::vector<std::uint8_t>; // rows without padding

// A view's symbols: a block of kSymbolWidth x kSymbolHeight pixels at (x, y) of the view's own image.
constexpr UINT kSymbolWidth = 32, kSymbolHeight = 24;
struct Symbols {
    const char* name;
    UINT x, y;
};
constexpr std::array<Symbols, 4> kSymbols{{{"the left eye's wide", 16, 16}, {"the right eye's wide", 208, 16},
    {"the left eye's focus", 40, 136}, {"the right eye's focus", 184, 136}}};

void require(bool value, const std::string& message) {
    if (!value) throw std::runtime_error(message);
}

// The places: 0..3 the views' own, 4 and 5 the left and the right eye's focus symbols where the composed image holds
// them (the focus rect is its middle half, each way), 6 a patch that is no symbol and tells a generated image: it is
// darker and brighter in turn, and a generated image has neither.
constexpr unsigned kPlaces = 6, kPatch = 6;
struct Place {
    UINT x, y, width, height;
};
[[nodiscard]] constexpr Place place_of(unsigned place) {
    if (place == kPatch) return {112, 16, kSymbolWidth, kSymbolHeight};
    const Symbols& symbols = kSymbols[place < 4 ? place : place - 2U];
    if (place < 4) return {symbols.x, symbols.y, kSymbolWidth, kSymbolHeight};
    return {kWidth / 4U + symbols.x / 2U, kHeight / 4U + symbols.y / 2U, kSymbolWidth / 2U, kSymbolHeight / 2U};
}
[[nodiscard]] constexpr bool places_apart() {
    for (unsigned one = 0; one <= kPatch; ++one) {
        for (unsigned other = 0; other < one; ++other) {
            const Place a = place_of(one), b = place_of(other);
            const bool beside = a.x + a.width <= b.x || b.x + b.width <= a.x;
            const bool above = a.y + a.height <= b.y || b.y + b.height <= a.y;
            if (!beside && !above) return false;
        }
    }
    return true;
}
static_assert(places_apart());
[[nodiscard]] std::string name_of(unsigned place) {
    return std::string(kSymbols[place < 4 ? place : place - 2U].name) +
        (place < 4 ? " symbols" : " symbols inside the focus rect");
}
[[nodiscard]] constexpr unsigned own_places(std::size_t views, unsigned view) {
    return views == 4 ? 1U << view : 1U << view | 16U << view;
}

// The grey with `light` added, as an sRGB image holds it.
[[nodiscard]] std::uint8_t lit(float light) {
    const float linear = std::pow((float(kGrey) / 255.0F + 0.055F) / 1.055F, 2.4F) + light;
    return static_cast<std::uint8_t>(std::lround(255.0F * (1.055F * std::pow(linear, 1.0F / 2.4F) - 0.055F)));
}
[[nodiscard]] std::uint8_t patch(std::size_t parity) { return parity == 0 ? 90 : 166; }

[[nodiscard]] Picture picture_of(std::size_t views, unsigned view, std::size_t parity) {
    Picture picture(std::size_t(kWidth) * kHeight * 4U, kGrey);
    for (unsigned place = 0; place <= kPatch; ++place) {
        if (place != kPatch && (own_places(views, view) & (1U << place)) == 0) continue;
        const Place at = place_of(place);
        const std::uint8_t value = place == kPatch ? patch(parity) : lit(kLight[parity]);
        for (UINT y = at.y; y < at.y + at.height; ++y) {
            const auto row = picture.begin() + static_cast<std::ptrdiff_t>((std::size_t(y) * kWidth + at.x) * 4U);
            std::fill(row, row + static_cast<std::ptrdiff_t>(at.width * 4U), value);
        }
    }
    return picture;
}

[[nodiscard]] bool close(int value, int other) { return std::abs(value - other) <= kClose; }

// What an image shows of a place's symbols, by its middle.
enum class Shows { none, a_frames_own, something_else };
[[nodiscard]] int middle_of(const Picture& image, unsigned place) {
    const Place at = place_of(place);
    return image[(std::size_t(at.y + at.height / 2U) * kWidth + at.x + at.width / 2U) * 4U];
}
[[nodiscard]] Shows shown_at(const Picture& image, unsigned place) {
    const int value = middle_of(image, place);
    if (close(value, kGrey)) return Shows::none;
    return close(value, lit(kLight[0])) || close(value, lit(kLight[1])) ? Shows::a_frames_own : Shows::something_else;
}

// Copies textures from or to memory, all in one list on the queue the session is bound with, and waits for it.
struct Copy {
    ComPtr<ID3D12Resource> texture;
    Picture picture;
};
void transfer(std::vector<Copy>& copies, bool to_textures, D3D12_RESOURCE_STATES state) {
    std::vector<D3D12_PLACED_SUBRESOURCE_FOOTPRINT> layouts(copies.size());
    UINT64 total = 0;
    for (std::size_t index = 0; index < copies.size(); ++index) {
        const D3D12_RESOURCE_DESC description = copies[index].texture->GetDesc();
        constexpr UINT64 alignment = D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT;
        const UINT64 offset = (total + alignment - 1U) / alignment * alignment;
        UINT rows = 0;
        UINT64 row_bytes = 0, bytes = 0;
        g_device->GetCopyableFootprints(&description, 0, 1, offset, &layouts[index], &rows, &row_bytes, &bytes);
        copies[index].picture.resize(static_cast<std::size_t>(rows * row_bytes));
        total = offset + bytes;
    }
    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = to_textures ? D3D12_HEAP_TYPE_UPLOAD : D3D12_HEAP_TYPE_READBACK;
    D3D12_RESOURCE_DESC buffer{};
    buffer.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    buffer.Width = total;
    buffer.Height = buffer.DepthOrArraySize = buffer.MipLevels = 1;
    buffer.SampleDesc.Count = 1;
    buffer.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    ComPtr<ID3D12Resource> memory;
    ComPtr<ID3D12CommandAllocator> allocator;
    ComPtr<ID3D12GraphicsCommandList> list;
    ComPtr<ID3D12Fence> fence;
    require(SUCCEEDED(g_device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &buffer,
                to_textures ? D3D12_RESOURCE_STATE_GENERIC_READ : D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                IID_PPV_ARGS(memory.GetAddressOf()))) &&
            SUCCEEDED(g_device->CreateCommandAllocator(
                D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(allocator.GetAddressOf()))) &&
            SUCCEEDED(g_device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator.Get(), nullptr,
                IID_PPV_ARGS(list.GetAddressOf()))) &&
            SUCCEEDED(g_device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(fence.GetAddressOf()))),
        "create the copies' objects");
    const auto each_row = [&](const auto& copy_row) {
        std::uint8_t* mapped = nullptr;
        require(SUCCEEDED(memory->Map(0, nullptr, reinterpret_cast<void**>(&mapped))), "map a copy buffer");
        for (std::size_t index = 0; index < copies.size(); ++index) {
            const D3D12_PLACED_SUBRESOURCE_FOOTPRINT& layout = layouts[index];
            const std::size_t row_bytes = copies[index].picture.size() / layout.Footprint.Height;
            for (std::size_t y = 0; y < layout.Footprint.Height; ++y) {
                copy_row(mapped + layout.Offset + y * layout.Footprint.RowPitch,
                    &copies[index].picture[y * row_bytes], row_bytes);
            }
        }
        memory->Unmap(0, nullptr);
    };
    if (to_textures) {
        each_row([](std::uint8_t* row, const std::uint8_t* bytes, std::size_t size) { std::memcpy(row, bytes, size); });
    }
    for (std::size_t index = 0; index < copies.size(); ++index) {
        D3D12_RESOURCE_BARRIER barrier{};
        barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        barrier.Transition.pResource = copies[index].texture.Get();
        barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        barrier.Transition.StateBefore = state;
        barrier.Transition.StateAfter = to_textures ? D3D12_RESOURCE_STATE_COPY_DEST : D3D12_RESOURCE_STATE_COPY_SOURCE;
        list->ResourceBarrier(1, &barrier);
        D3D12_TEXTURE_COPY_LOCATION image{};
        image.pResource = copies[index].texture.Get();
        image.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        D3D12_TEXTURE_COPY_LOCATION linear{};
        linear.pResource = memory.Get();
        linear.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        linear.PlacedFootprint = layouts[index];
        list->CopyTextureRegion(to_textures ? &image : &linear, 0, 0, 0, to_textures ? &linear : &image, nullptr);
        std::swap(barrier.Transition.StateBefore, barrier.Transition.StateAfter);
        list->ResourceBarrier(1, &barrier);
    }
    require(SUCCEEDED(list->Close()), "close the copies' list");
    ID3D12CommandList* const lists[] = {list.Get()};
    g_queue->ExecuteCommandLists(1, lists);
    // Without an event: the call returns when the queue got there.
    require(SUCCEEDED(g_queue->Signal(fence.Get(), 1)) && SUCCEEDED(fence->SetEventOnCompletion(1, nullptr)),
        "wait for the copies");
    if (!to_textures) {
        each_row([](const std::uint8_t* row, std::uint8_t* bytes, std::size_t size) { std::memcpy(bytes, row, size); });
    }
}

// The runtime's swapchains, as many as it is asked for, three images each.
struct RuntimeSwapchain {
    std::array<ComPtr<ID3D12Resource>, 3> images;
    std::uint32_t acquires{};
    std::uint32_t releases{};
    [[nodiscard]] ID3D12Resource* released() const {
        return releases == 0 ? nullptr : images[(releases - 1U) % images.size()].Get();
    }
};
std::unordered_map<XrSwapchain, RuntimeSwapchain> g_swapchains;
std::vector<XrSwapchain> g_application_swapchains;

std::vector<std::vector<Copy>> g_shown; // every view's image, for each xrEndFrame of the layer's
std::string g_runtime_error; // nothing is thrown through the layer

XRAPI_ATTR XrResult XRAPI_CALL bare_create_swapchain(
    XrSession, const XrSwapchainCreateInfo* info, XrSwapchain* swapchain) {
    RuntimeSwapchain created;
    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = D3D12_HEAP_TYPE_DEFAULT;
    D3D12_RESOURCE_DESC texture{};
    texture.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    texture.Width = info->width;
    texture.Height = info->height;
    texture.DepthOrArraySize = static_cast<UINT16>(info->arraySize);
    texture.MipLevels = static_cast<UINT16>(info->mipCount);
    texture.Format = static_cast<DXGI_FORMAT>(info->format);
    texture.SampleDesc.Count = 1;
    texture.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
    for (auto& image : created.images) {
        if (FAILED(g_device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &texture,
                D3D12_RESOURCE_STATE_RENDER_TARGET, nullptr, IID_PPV_ARGS(image.GetAddressOf())))) {
            return XR_ERROR_RUNTIME_FAILURE;
        }
    }
    static std::uintptr_t next = 0x1000;
    *swapchain = fake_handle<XrSwapchain>(next++);
    g_swapchains.emplace(*swapchain, std::move(created));
    return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL bare_destroy_swapchain(XrSwapchain swapchain) {
    return g_swapchains.erase(swapchain) != 0 ? XR_SUCCESS : XR_ERROR_HANDLE_INVALID;
}

XRAPI_ATTR XrResult XRAPI_CALL bare_enumerate_swapchain_images(
    XrSwapchain swapchain, std::uint32_t capacity, std::uint32_t* count, XrSwapchainImageBaseHeader* images) {
    const auto found = g_swapchains.find(swapchain);
    if (found == g_swapchains.end()) return XR_ERROR_HANDLE_INVALID;
    *count = static_cast<std::uint32_t>(found->second.images.size());
    if (capacity == 0) return XR_SUCCESS;
    if (capacity < *count) return XR_ERROR_SIZE_INSUFFICIENT;
    for (std::uint32_t index = 0; index < *count; ++index) {
        reinterpret_cast<XrSwapchainImageD3D12KHR*>(images)[index].texture = found->second.images[index].Get();
    }
    return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL bare_acquire_swapchain_image(
    XrSwapchain swapchain, const XrSwapchainImageAcquireInfo*, std::uint32_t* index) {
    const auto found = g_swapchains.find(swapchain);
    if (found == g_swapchains.end()) return XR_ERROR_HANDLE_INVALID;
    *index = found->second.acquires++ % static_cast<std::uint32_t>(found->second.images.size());
    return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL bare_wait_swapchain_image(XrSwapchain, const XrSwapchainImageWaitInfo*) {
    return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL bare_release_swapchain_image(
    XrSwapchain swapchain, const XrSwapchainImageReleaseInfo*) {
    const auto found = g_swapchains.find(swapchain);
    if (found == g_swapchains.end()) return XR_ERROR_HANDLE_INVALID;
    if (found->second.releases == found->second.acquires) return XR_ERROR_CALL_ORDER_INVALID;
    ++found->second.releases;
    return XR_SUCCESS;
}

// A runtime without a visibility mask: whole images are drawn.
XRAPI_ATTR XrResult XRAPI_CALL bare_get_visibility_mask(
    XrSession, XrViewConfigurationType, std::uint32_t, XrVisibilityMaskTypeKHR, XrVisibilityMaskKHR* mask) {
    mask->vertexCountOutput = mask->indexCountOutput = 0;
    return XR_SUCCESS;
}

[[nodiscard]] XrView runtime_view(std::size_t index) {
    const float angle = std::atan(index < 2 ? kEdge : kEdge / 2.0F);
    XrView view{XR_TYPE_VIEW};
    view.pose.orientation.w = 1.0F;
    view.fov = {-angle, angle, angle, -angle};
    return view;
}

XRAPI_ATTR XrResult XRAPI_CALL bare_locate_views(XrSession, const XrViewLocateInfo*, XrViewState* state,
    std::uint32_t capacity, std::uint32_t* count, XrView* views) {
    *count = static_cast<std::uint32_t>(g_application_swapchains.size());
    state->viewStateFlags = XR_VIEW_STATE_ORIENTATION_VALID_BIT | XR_VIEW_STATE_POSITION_VALID_BIT;
    for (std::uint32_t index = 0; index < std::min(capacity, *count); ++index) views[index] = runtime_view(index);
    return XR_SUCCESS;
}

// The call chain's runtime keeps the order of the calls; here it also takes the images it is shown.
XRAPI_ATTR XrResult XRAPI_CALL bare_end_frame(XrSession session, const XrFrameEndInfo* info) {
    const XrResult result = fake_end_frame(session, info);
    if (XR_FAILED(result)) return result;
    try {
        for (std::uint32_t index = 0; index < info->layerCount; ++index) {
            if (info->layers[index]->type != XR_TYPE_COMPOSITION_LAYER_PROJECTION) continue;
            const auto& layer = *reinterpret_cast<const XrCompositionLayerProjection*>(info->layers[index]);
            std::vector<Copy> images;
            for (std::uint32_t view = 0; view < layer.viewCount; ++view) {
                const auto found = g_swapchains.find(layer.views[view].subImage.swapchain);
                require(found != g_swapchains.end() && found->second.released() != nullptr,
                    "a frame names a swapchain without a released image");
                images.push_back({found->second.released(), {}});
            }
            transfer(images, false, D3D12_RESOURCE_STATE_RENDER_TARGET);
            g_shown.push_back(std::move(images));
        }
    } catch (const std::exception& error) {
        g_runtime_error = error.what();
        return XR_ERROR_RUNTIME_FAILURE;
    }
    return XR_SUCCESS;
}

XRAPI_ATTR XrResult XRAPI_CALL bare_get_instance_proc_addr(
    XrInstance instance, const char* name, PFN_xrVoidFunction* function) {
    const std::array<std::pair<const char*, PFN_xrVoidFunction>, 9> own{{
        {"xrCreateSwapchain", reinterpret_cast<PFN_xrVoidFunction>(bare_create_swapchain)},
        {"xrDestroySwapchain", reinterpret_cast<PFN_xrVoidFunction>(bare_destroy_swapchain)},
        {"xrEnumerateSwapchainImages", reinterpret_cast<PFN_xrVoidFunction>(bare_enumerate_swapchain_images)},
        {"xrAcquireSwapchainImage", reinterpret_cast<PFN_xrVoidFunction>(bare_acquire_swapchain_image)},
        {"xrWaitSwapchainImage", reinterpret_cast<PFN_xrVoidFunction>(bare_wait_swapchain_image)},
        {"xrReleaseSwapchainImage", reinterpret_cast<PFN_xrVoidFunction>(bare_release_swapchain_image)},
        {"xrGetVisibilityMaskKHR", reinterpret_cast<PFN_xrVoidFunction>(bare_get_visibility_mask)},
        {"xrLocateViews", reinterpret_cast<PFN_xrVoidFunction>(bare_locate_views)},
        {"xrEndFrame", reinterpret_cast<PFN_xrVoidFunction>(bare_end_frame)},
    }};
    for (const auto& [own_name, own_function] : own) {
        if (std::strcmp(name, own_name) == 0) {
            *function = own_function;
            return XR_SUCCESS;
        }
    }
    return fake_get_instance_proc_addr(instance, name, function);
}

// A shared block of the engine module's, under this run's own name.
template <typename Header>
class Block {
public:
    explicit Block(const std::wstring& name) {
        mapping_ = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, sizeof(Header), name.c_str());
        require(mapping_ != nullptr, "create a shared block");
        view_ = static_cast<Header*>(MapViewOfFile(mapping_, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(Header)));
        if (view_ == nullptr) CloseHandle(mapping_);
        require(view_ != nullptr, "map a shared block");
    }
    ~Block() {
        UnmapViewOfFile(view_);
        CloseHandle(mapping_);
    }
    Block(const Block&) = delete;
    Block& operator=(const Block&) = delete;
    [[nodiscard]] Header* get() const { return view_; }

private:
    HANDLE mapping_{};
    Header* view_{};
};

// The engine module's side, on the application's device: a cockpit mask without a cockpit, which the symbols come with,
// and the symbols of the four views (class 2, the helmet's). Slot 0 holds the even frames', slot 1 the odd ones'.
class Engine {
public:
    explicit Engine(const std::wstring& suffix)
        : mask_block_(cm::block_name + suffix), symbol_block_(csy::block_name + suffix) {
        const UINT atlas_width = kSymbolWidth * UINT(kSymbols.size());
        const auto mask = texture(kMaskWidth * 2U, kMaskHeight, DXGI_FORMAT_R8_UNORM); // new textures hold zeros
        std::vector<Copy> written;
        for (int slot = 0; slot < csy::slot_count; ++slot) {
            const auto emission = texture(atlas_width, kSymbolHeight, DXGI_FORMAT_R16G16B16A16_FLOAT);
            const auto classes = texture(atlas_width, kSymbolHeight, DXGI_FORMAT_R8_UINT);
            if (slot < 2) {
                Picture light(std::size_t(atlas_width) * kSymbolHeight * 8U, 0); // half floats, no coverage alpha
                const std::uint16_t half = slot == 0 ? 0x2E66 : 0x34CD;          // kLight
                for (std::size_t at = 0; at < light.size(); at += 2) {
                    if (at % 8U != 6U) std::memcpy(&light[at], &half, sizeof(half));
                }
                written.push_back({emission, std::move(light)});
                written.push_back(
                    {classes, Picture(std::size_t(atlas_width) * kSymbolHeight, csy::class_head_locked)});
            }
            symbols_.textureHandle[slot] = share(emission.Get());
            symbols_.classTextureHandle[slot] = share(classes.Get());
            mask_.textureHandle[slot] = share(mask.Get());
        }
        transfer(written, true, D3D12_RESOURCE_STATE_COMMON);
        require(SUCCEEDED(g_device->CreateFence(0, D3D12_FENCE_FLAG_SHARED, IID_PPV_ARGS(fence_.GetAddressOf()))),
            "create the engine's fence");
        mask_.magic = cm::block_magic;
        mask_.version = cm::block_version;
        mask_.flags = cm::header_flags::active | cm::header_flags::fence | cm::header_flags::reader_heartbeat;
        mask_.format = cm::format_r8_unorm;
        mask_.atlasW = kMaskWidth * 2U;
        mask_.atlasH = kMaskHeight;
        symbols_.magic = csy::block_magic;
        symbols_.version = csy::block_version;
        symbols_.flags = csy::header_flags::active | csy::header_flags::fence | csy::header_flags::reader_heartbeat |
            csy::header_flags::shares_mask_fence | csy::header_flags::class_atlas | csy::header_flags::qv_settings;
        symbols_.format = csy::format_rgba16f;
        symbols_.classFormat = csy::format_r8_uint;
        symbols_.atlasW = atlas_width;
        symbols_.atlasH = kSymbolHeight;
        const std::uint64_t fence_handle = share(fence_.Get());
        const LUID luid = g_device->GetAdapterLuid();
        LARGE_INTEGER frequency{};
        QueryPerformanceFrequency(&frequency);
        const auto both = [&](auto& header) {
            header.structSize = sizeof(header);
            header.generation = 1;
            header.slotCount = 3;
            header.ownerPid = GetCurrentProcessId();
            header.adapterLuid = std::uint64_t(luid.LowPart) | std::uint64_t(std::uint32_t(luid.HighPart)) << 32U;
            header.fenceHandle = fence_handle;
            header.qpcFrequency = frequency.QuadPart;
        };
        both(mask_);
        both(symbols_);
    }
    ~Engine() {
        for (const HANDLE handle : handles_) CloseHandle(handle);
    }
    Engine(const Engine&) = delete;
    Engine& operator=(const Engine&) = delete;

    // The frame shown at `display_time`.
    void commit(XrTime display_time, std::uint32_t parity) {
        const std::uint32_t slot = parity;
        ++sequence_;
        const std::array<float, 4> wide{-kEdge, kEdge, kEdge, -kEdge};
        const std::array<float, 4> focus{-kEdge / 2.0F, kEdge / 2.0F, kEdge / 2.0F, -kEdge / 2.0F};
        cm::MaskSlot& mask = mask_.slot[slot];
        mask = {};
        mask.maskSeq = mask.engineFrame = sequence_;
        mask.displayTime = display_time;
        mask.flags = cm::slot_flags::valid | cm::slot_flags::display_time;
        mask.viewMask = 3U;
        for (std::uint32_t eye = 0; eye < 2; ++eye) {
            cm::MaskView& view = mask.view[eye];
            view.flags = cm::view_flags::valid | cm::view_flags::stencil;
            view.x = eye * kMaskWidth;
            view.w = kMaskWidth;
            view.h = kMaskHeight;
            view.srcW = kWidth;
            view.srcH = kHeight;
            view.divisor = kMaskDivisor;
            std::copy(wide.begin(), wide.end(), view.fovTan);
        }
        csy::EmissionSlot& symbols = symbols_.slot[slot];
        symbols = {};
        symbols.seq = symbols.engineFrame = sequence_;
        symbols.displayTime = display_time;
        symbols.flags = csy::slot_flags::valid | csy::slot_flags::display_time;
        symbols.viewMask = 15U;
        for (std::uint32_t index = 0; index < kSymbols.size(); ++index) {
            csy::EmissionView& view = symbols.view[index];
            view.flags = csy::view_flags::valid | csy::view_flags::present;
            view.x = index * kSymbolWidth;
            view.capW = view.winW = kSymbolWidth;
            view.capH = view.winH = kSymbolHeight;
            view.outW = kWidth;
            view.outH = kHeight;
            view.winX = kSymbols[index].x;
            view.winY = kSymbols[index].y;
            const auto& tangents = index < 2 ? wide : focus;
            std::copy(tangents.begin(), tangents.end(), view.fovTan);
        }
        for (csy::EyeFocus& eye : symbols.focus.eye) {
            std::copy(wide.begin(), wide.end(), eye.eyeFovTan);
            std::copy(focus.begin(), focus.end(), eye.focusFovTan);
            csy::focus_rect(eye.eyeFovTan, eye.focusFovTan, eye.rectNorm);
        }
        symbols.focus.flags = csy::layout_flags::layout_valid | csy::layout_flags::from_submit;
        LARGE_INTEGER now{};
        QueryPerformanceCounter(&now);
        mask.qpcCommit = mask_.heartbeatQpc = symbols_.heartbeatQpc = now.QuadPart;
        mask_.newestSlot = symbols_.newestSlot = slot;
        mask_.newestMaskSeq = symbols_.newestSeq = sequence_;
        require(SUCCEEDED(fence_->Signal(sequence_)), "signal the engine's fence");
        csy::seqlock_write(symbol_block_.get(), symbols_); // a companion before the mask
        cm::seqlock_write(mask_block_.get(), mask_);
    }

private:
    [[nodiscard]] static ComPtr<ID3D12Resource> texture(UINT width, UINT height, DXGI_FORMAT format) {
        D3D12_HEAP_PROPERTIES heap{};
        heap.Type = D3D12_HEAP_TYPE_DEFAULT;
        D3D12_RESOURCE_DESC description{};
        description.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        description.Width = width;
        description.Height = height;
        description.DepthOrArraySize = description.MipLevels = 1;
        description.Format = format;
        description.SampleDesc.Count = 1;
        ComPtr<ID3D12Resource> created;
        require(SUCCEEDED(g_device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_SHARED, &description,
                    D3D12_RESOURCE_STATE_COMMON, nullptr, IID_PPV_ARGS(created.GetAddressOf()))),
            "create an engine texture");
        return created;
    }
    // The handle keeps the object alive.
    [[nodiscard]] std::uint64_t share(ID3D12DeviceChild* object) {
        HANDLE handle = nullptr;
        require(SUCCEEDED(g_device->CreateSharedHandle(object, nullptr, GENERIC_ALL, nullptr, &handle)),
            "share an engine object");
        handles_.push_back(handle);
        return reinterpret_cast<std::uintptr_t>(handle);
    }

    Block<cm::Header> mask_block_;
    Block<csy::Header> symbol_block_;
    cm::Header mask_{};
    csy::Header symbols_{};
    ComPtr<ID3D12Fence> fence_;
    std::uint64_t sequence_{};
    std::vector<HANDLE> handles_;
};

// Judges the images the runtime was shown for a frame of the application's. Returns the number of generated frames in
// which every view holds its own symbols as one of the two real frames does. A pair the layer had no symbols for (the
// engine's are too old after a long stop) has them mixed of both frames in every view: neither right nor wrong here.
[[nodiscard]] int judge(std::size_t views) {
    int judged = 0;
    for (const std::vector<Copy>& images : g_shown) {
        require(images.size() == views, "the layer changed the number of views");
        const int patched = middle_of(images[0].picture, kPatch);
        const bool generated = !close(patched, patch(0)) && !close(patched, patch(1));
        bool given = false;
        std::string wrong;
        for (unsigned view = 0; view < views; ++view) {
            std::string faults;
            for (unsigned place = 0; place < kPlaces; ++place) {
                const bool own = (own_places(views, view) & (1U << place)) != 0;
                const Shows shows = shown_at(images[view].picture, place);
                given = given || (own ? shows == Shows::a_frames_own : shows != Shows::none);
                if (shows == (own ? Shows::a_frames_own : Shows::none)) continue;
                faults += std::string(faults.empty() ? "" : ", ") + (own ? "without its own, " : "traces of ") +
                    name_of(place);
            }
            if (!faults.empty()) wrong += "\n  view " + std::to_string(view) + ": " + faults;
        }
        require(wrong.empty() || !given, "a view was given symbols that are not its own" + wrong);
        judged += generated && wrong.empty() ? 1 : 0;
    }
    g_shown.clear();
    return judged;
}

} // namespace

int main(int argc, char** argv) {
    const std::string mode = argc == 3 ? argv[2] : "";
    if (mode != "quad" && mode != "stereo") return 1;
    const std::size_t views = mode == "quad" ? 4 : 2;
    g_test_application_thread_id = GetCurrentThreadId();
    // This runtime reports no display period. With one, the layer goes on with a thread of its own after thirty pairs
    // whose two frames it hands over close together (a run comes to that when the symbols are late), and it would show
    // its frames while this thread judges them.
    g_fake_period = 0;
    const std::wstring own = std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64());
    const auto root = std::filesystem::temp_directory_path() / (L"ofxr-bare-views-" + own);
    // The block's name is this run's own: not that of an engine module or of another test.
    SetEnvironmentVariableA(cm::name_suffix_variable, std::filesystem::path(L"_" + own).string().c_str());
    HMODULE module = nullptr;
    XrInstance instance = XR_NULL_HANDLE;
    XrSession session = XR_NULL_HANDLE;
    PFN_xrDestroySwapchain destroy_swapchain = nullptr;
    PFN_xrDestroySession destroy_session = nullptr;
    PFN_xrDestroyInstance destroy_instance = nullptr;
    int result = 1;
    try {
        std::filesystem::create_directories(root);
        const auto dll = root / std::filesystem::path(argv[1]).filename();
        std::filesystem::copy_file(argv[1], dll);
        std::ofstream(root / L"ofxr_bridge.ini")
            << "[ofxr]\nbackend=fidelityfx\ndeep_pipeline=0\ntriple_frame_gen=0\nadaptive_frame_gen=0\n"
               "cockpit_mask=1\nhud_symbology=1\n[diagnostics]\nlogging_enabled=0\n[overlay]\nposition=off\n";
        require(initialize_d3d12(), "create the WARP device");
        Engine engine(L"_" + own);
        module = LoadLibraryW(dll.c_str());
        require(module != nullptr, "load the layer");
        const auto negotiate = reinterpret_cast<PFN_xrNegotiateLoaderApiLayerInterface>(
            GetProcAddress(module, "xrNegotiateLoaderApiLayerInterface"));
        require(negotiate != nullptr, "the layer's negotiation export");
        XrNegotiateLoaderInfo loader{};
        loader.structType = XR_LOADER_INTERFACE_STRUCT_LOADER_INFO;
        loader.structVersion = XR_LOADER_INFO_STRUCT_VERSION;
        loader.structSize = sizeof(loader);
        loader.minInterfaceVersion = 1;
        loader.maxInterfaceVersion = XR_CURRENT_LOADER_API_LAYER_VERSION;
        loader.minApiVersion = XR_MAKE_VERSION(1, 0, 0);
        loader.maxApiVersion = XR_CURRENT_API_VERSION;
        XrNegotiateApiLayerRequest request{};
        request.structType = XR_LOADER_INTERFACE_STRUCT_API_LAYER_REQUEST;
        request.structVersion = XR_API_LAYER_INFO_STRUCT_VERSION;
        request.structSize = sizeof(request);
        require(XR_SUCCEEDED(negotiate(&loader, kLayerName, &request)), "negotiate");
        XrApiLayerNextInfo next{};
        next.structType = XR_LOADER_INTERFACE_STRUCT_API_LAYER_NEXT_INFO;
        next.structVersion = XR_API_LAYER_NEXT_INFO_STRUCT_VERSION;
        next.structSize = sizeof(next);
        strcpy_s(next.layerName, kLayerName);
        next.nextGetInstanceProcAddr = bare_get_instance_proc_addr;
        next.nextCreateApiLayerInstance = fake_create_api_layer_instance;
        XrApiLayerCreateInfo layer{};
        layer.structType = XR_LOADER_INTERFACE_STRUCT_API_LAYER_CREATE_INFO;
        layer.structVersion = XR_API_LAYER_CREATE_INFO_STRUCT_VERSION;
        layer.structSize = sizeof(layer);
        layer.nextInfo = &next;
        XrInstanceCreateInfo instance_info{XR_TYPE_INSTANCE_CREATE_INFO};
        instance_info.applicationInfo.apiVersion = XR_MAKE_VERSION(1, 0, 0);
        require(XR_SUCCEEDED(request.createApiLayerInstance(&instance_info, &layer, &instance)), "create the instance");
        const auto get = request.getInstanceProcAddr;
        const auto create_session = get_layer_function<PFN_xrCreateSession>(get, "xrCreateSession");
        const auto begin_session = get_layer_function<PFN_xrBeginSession>(get, "xrBeginSession");
        const auto end_session = get_layer_function<PFN_xrEndSession>(get, "xrEndSession");
        const auto create_swapchain = get_layer_function<PFN_xrCreateSwapchain>(get, "xrCreateSwapchain");
        const auto enumerate = get_layer_function<PFN_xrEnumerateSwapchainImages>(get, "xrEnumerateSwapchainImages");
        const auto acquire = get_layer_function<PFN_xrAcquireSwapchainImage>(get, "xrAcquireSwapchainImage");
        const auto wait_image = get_layer_function<PFN_xrWaitSwapchainImage>(get, "xrWaitSwapchainImage");
        const auto release = get_layer_function<PFN_xrReleaseSwapchainImage>(get, "xrReleaseSwapchainImage");
        const auto wait_frame = get_layer_function<PFN_xrWaitFrame>(get, "xrWaitFrame");
        const auto begin_frame = get_layer_function<PFN_xrBeginFrame>(get, "xrBeginFrame");
        const auto end_frame = get_layer_function<PFN_xrEndFrame>(get, "xrEndFrame");
        destroy_swapchain = get_layer_function<PFN_xrDestroySwapchain>(get, "xrDestroySwapchain");
        destroy_session = get_layer_function<PFN_xrDestroySession>(get, "xrDestroySession");
        destroy_instance = get_layer_function<PFN_xrDestroyInstance>(get, "xrDestroyInstance");
        require(create_session && begin_session && end_session && create_swapchain && enumerate && acquire &&
                wait_image && release && wait_frame && begin_frame && end_frame && destroy_swapchain &&
                destroy_session && destroy_instance,
            "the layer's functions");
        XrGraphicsBindingD3D12KHR binding{XR_TYPE_GRAPHICS_BINDING_D3D12_KHR};
        binding.device = g_device.Get();
        binding.queue = g_queue.Get();
        XrSessionCreateInfo session_info{XR_TYPE_SESSION_CREATE_INFO};
        session_info.systemId = 1;
        session_info.next = &binding;
        require(XR_SUCCEEDED(create_session(instance, &session_info, &session)), "create the session");
        XrSessionBeginInfo begin_info{XR_TYPE_SESSION_BEGIN_INFO};
        begin_info.primaryViewConfigurationType = mode == "quad" ? XR_VIEW_CONFIGURATION_TYPE_PRIMARY_QUAD_VARJO
                                                                 : XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
        require(XR_SUCCEEDED(begin_session(session, &begin_info)), "begin the session");
        XrSwapchainCreateInfo swapchain_info{XR_TYPE_SWAPCHAIN_CREATE_INFO};
        swapchain_info.usageFlags = XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT | XR_SWAPCHAIN_USAGE_SAMPLED_BIT;
        swapchain_info.format = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
        swapchain_info.width = kWidth;
        swapchain_info.height = kHeight;
        swapchain_info.sampleCount = swapchain_info.faceCount = swapchain_info.arraySize = swapchain_info.mipCount = 1;
        std::vector<std::array<XrSwapchainImageD3D12KHR, 3>> images(views);
        for (std::size_t view = 0; view < views; ++view) {
            XrSwapchain swapchain = XR_NULL_HANDLE;
            require(XR_SUCCEEDED(create_swapchain(session, &swapchain_info, &swapchain)), "create a swapchain");
            g_application_swapchains.push_back(swapchain);
            for (auto& image : images[view]) image.type = XR_TYPE_SWAPCHAIN_IMAGE_D3D12_KHR;
            std::uint32_t count = 0;
            require(XR_SUCCEEDED(enumerate(swapchain, 3, &count,
                        reinterpret_cast<XrSwapchainImageBaseHeader*>(images[view].data()))),
                "enumerate a swapchain's images");
        }
        std::vector<std::array<Picture, 2>> pictures;
        for (unsigned view = 0; view < views; ++view) {
            pictures.push_back({picture_of(views, view, 0), picture_of(views, view, 1)});
        }
        int judged = 0;
        for (int frame = 0; frame < kMostFrames && judged < kJudgedFrames; ++frame) {
            const std::uint32_t parity = static_cast<std::uint32_t>(frame % 2);
            XrFrameState state{XR_TYPE_FRAME_STATE};
            require(XR_SUCCEEDED(wait_frame(session, nullptr, &state)) &&
                    XR_SUCCEEDED(begin_frame(session, nullptr)),
                "begin a frame");
            std::array<XrCompositionLayerProjectionView, 4> projection_views{};
            std::vector<Copy> drawn;
            for (std::size_t view = 0; view < views; ++view) {
                const XrSwapchain swapchain = g_application_swapchains[view];
                XrSwapchainImageWaitInfo wait_info{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};
                wait_info.timeout = XR_INFINITE_DURATION;
                std::uint32_t index = 0;
                require(XR_SUCCEEDED(acquire(swapchain, nullptr, &index)) &&
                        XR_SUCCEEDED(wait_image(swapchain, &wait_info)),
                    "acquire an image");
                drawn.push_back({images[view][index].texture, pictures[view][parity]});
                projection_views[view].type = XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW;
                projection_views[view].pose = runtime_view(view).pose;
                projection_views[view].fov = runtime_view(view).fov;
                projection_views[view].subImage.swapchain = swapchain;
                projection_views[view].subImage.imageRect.extent = {std::int32_t(kWidth), std::int32_t(kHeight)};
            }
            transfer(drawn, true, D3D12_RESOURCE_STATE_RENDER_TARGET);
            for (const XrSwapchain swapchain : g_application_swapchains) {
                require(XR_SUCCEEDED(release(swapchain, nullptr)), "release an image");
            }
            XrCompositionLayerProjection projection{XR_TYPE_COMPOSITION_LAYER_PROJECTION};
            projection.space = g_space;
            projection.viewCount = static_cast<std::uint32_t>(views);
            projection.views = projection_views.data();
            const auto* const layers = reinterpret_cast<const XrCompositionLayerBaseHeader*>(&projection);
            XrFrameEndInfo end_info{XR_TYPE_FRAME_END_INFO};
            end_info.displayTime = state.predictedDisplayTime;
            end_info.environmentBlendMode = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
            end_info.layerCount = 1;
            end_info.layers = &layers;
            engine.commit(state.predictedDisplayTime, parity);
            const XrResult ended = end_frame(session, &end_info);
            require(g_runtime_error.empty(), g_runtime_error);
            require(XR_SUCCEEDED(ended), "end a frame");
            judged += judge(views);
        }
        require(judged >= kJudgedFrames, "only " + std::to_string(judged) + " generated frames had symbols");
        require(XR_SUCCEEDED(end_session(session)), "end the session");
        std::cout << "bare views, " << mode << ": " << judged << " generated frames, each view with its own symbols\n";
        result = 0;
    } catch (const std::exception& error) {
        std::cerr << "bare views, " << mode << ": " << error.what() << '\n';
    }
    if (destroy_swapchain != nullptr) {
        for (const XrSwapchain swapchain : g_application_swapchains) destroy_swapchain(swapchain);
    }
    if (session != XR_NULL_HANDLE && destroy_session != nullptr) destroy_session(session);
    if (instance != XR_NULL_HANDLE && destroy_instance != nullptr) destroy_instance(instance);
    if (module != nullptr) FreeLibrary(module);
    std::error_code ignored;
    std::filesystem::remove_all(root, ignored);
    return result;
}
