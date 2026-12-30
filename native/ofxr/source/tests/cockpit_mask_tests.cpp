// DCS Control (0031): the cockpit mask consumer (xrfg::CockpitMaskConsumer)
// against a fake producer that makes the block, the slot atlases and the
// fences as DCS Control's engine module does (NT handles of this process; a
// D3D12 device stands in for DCS's D3D11 one, on the same WARP adapter as the
// consumer): pairing by displayTime, the GPU wait for the producer's fence,
// the release fence, staleness, generation and adapter changes, the copy
// stall, and the reader heartbeat (stored while consuming, stopped on a stall
// and at the end).
// DCS Control (0035): and the cockpit depth companion beside it (the same
// fence handle): pairing by slot, seq and generation, the late commit, the
// idle and other-fence headers, both heartbeats, and [ofxr] cockpit_depth.
// DCS Control (0036): and DCS's motion vectors (Local\DcsVrMotion_v1, one
// fence for all three blocks): pairing by slot, seq and generation, the MV and
// class copies, the true-motion offset of both jitter flags, reset, prevSeq 0,
// late commits, unproven flags, partial slots, NaN jitter, the F10 frame
// without a motion slot, the third heartbeat, and [ofxr] dcs_motion.
// DCS Control (0049): and the HUD symbology (hud_symbology_tests.inc).

#include "xrfg/cockpit_mask.hpp"
#include "xrfg/hud_fix_report.hpp" // HUD fix
#include "xrfg/copy_gpu_timer.hpp" // DCS Control (0156)
#include "xrfg/d3d12_frame_synthesizer.hpp" // DCS Control (0049)
#include "xrfg/d3d12_history.hpp"
#include "xrfg/dcsvr_cockpit_depth.h"
#include "xrfg/dcsvr_cockpit_mask.h"
#include "xrfg/dcsvr_motion.h" // DCS Control (0036)
#include "xrfg/dcsvr_pupil_fov.h" // DCS Control (0132)
#include "xrfg/dcsvr_symbology.h" // DCS Control (0049)
#include "xrfg/head_mesh_pass.hpp" // DCS Control (0282)
#include "xrfg/hud_symbology.hpp"
#include "xrfg/helmet_head_lock.hpp" // DCS Control (0230)
#include "xrfg/implicit_layer.hpp"

#include <windows.h>
#include <d3d12.h>
#include <DirectXPackedVector.h> // DCS Control (0049)
#include <dxgi1_6.h>
#include <wrl/client.h>

#include "cockpit_mask_resample_shader.hpp" // DCS Control (0049): the synthesizer's resample
#include "fullscreen_vertex_shader.hpp" // DCS Control (0282): the head-mesh pass over a whole view
#include "head_mesh_pixel_shader.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono> // DCS Control (0040)
#include <cmath>
#include <cstdint>
#include <cstdlib> // DCS Control (0230)
#include <cstring>
#include <filesystem>
#include <functional>
#include <fstream>
#include <iostream>
#include <iterator> // DCS Control (0053)
#include <limits>
#include <map> // DCS Control (0053)
#include <memory>
#include <stdexcept>
#include <string>
#include <thread> // DCS Control (0151)
#include <vector>

namespace {

using Microsoft::WRL::ComPtr;
namespace cm = dcsvr_cockpit_mask;
namespace cd = dcsvr_cockpit_depth;
namespace cmv = dcsvr_motion; // DCS Control (0036)

void require(bool condition, const std::string& message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

void require_hresult(HRESULT result, const std::string& operation) {
    if (FAILED(result)) {
        throw std::runtime_error(operation + " failed: 0x" + std::to_string(static_cast<unsigned long>(result)));
    }
}

std::int64_t qpc_now() {
    LARGE_INTEGER value{};
    QueryPerformanceCounter(&value);
    return value.QuadPart;
}

std::int64_t qpc_frequency() {
    LARGE_INTEGER value{};
    QueryPerformanceFrequency(&value);
    return value.QuadPart;
}

constexpr UINT kAtlasWidth = 48;
constexpr UINT kAtlasHeight = 20;
constexpr UINT kViewWidth = 24;

class Gpu final {
public:
    Gpu() : Gpu(nullptr) {}
    // DCS Control (0230): on `hardware` (the HUD helmet bench); null: WARP.
    explicit Gpu(IUnknown* hardware) {
        ComPtr<IDXGIFactory4> factory;
        require_hresult(CreateDXGIFactory2(0, IID_PPV_ARGS(factory.GetAddressOf())), "CreateDXGIFactory2");
        ComPtr<IDXGIAdapter> adapter;
        if (hardware == nullptr) {
            require_hresult(factory->EnumWarpAdapter(IID_PPV_ARGS(adapter.GetAddressOf())), "EnumWarpAdapter");
        } else {
            require_hresult(hardware->QueryInterface(IID_PPV_ARGS(adapter.GetAddressOf())), "the bench's adapter");
        }
        require_hresult(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_11_0,
                            IID_PPV_ARGS(device.GetAddressOf())),
            "D3D12CreateDevice(WARP)");
        D3D12_COMMAND_QUEUE_DESC description{};
        description.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
        require_hresult(device->CreateCommandQueue(&description, IID_PPV_ARGS(queue.GetAddressOf())),
            "CreateCommandQueue");
        require_hresult(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(fence.GetAddressOf())),
            "CreateFence");
        event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        require(event != nullptr, "CreateEventW");
    }
    ~Gpu() {
        if (event != nullptr) {
            CloseHandle(event);
        }
    }
    Gpu(const Gpu&) = delete;
    Gpu& operator=(const Gpu&) = delete;

    void wait(ID3D12Fence* which, std::uint64_t value, DWORD milliseconds = 10000) {
        if (which->GetCompletedValue() >= value) {
            return;
        }
        require_hresult(which->SetEventOnCompletion(value, event), "SetEventOnCompletion");
        require(WaitForSingleObject(event, milliseconds) == WAIT_OBJECT_0, "a fence wait timed out");
    }

    // Uploads `bytes` (kAtlasWidth x kAtlasHeight) into an R8 texture in COMMON,
    // or reads one back.
    // DCS Control (0035): `texel_bytes` per texel (4 for the depth's
    // R16G16_FLOAT).
    void upload(ID3D12Resource* texture, const std::vector<std::uint8_t>& bytes, UINT texel_bytes = 1) {
        transfer(texture, const_cast<std::vector<std::uint8_t>*>(&bytes), true, kAtlasWidth * texel_bytes);
    }
    std::vector<std::uint8_t> readback(ID3D12Resource* texture, UINT texel_bytes = 1) {
        std::vector<std::uint8_t> bytes(static_cast<std::size_t>(kAtlasWidth) * kAtlasHeight * texel_bytes);
        transfer(texture, &bytes, false, kAtlasWidth * texel_bytes);
        return bytes;
    }
    // DCS Control (0036): the same for a texture of `width` texels a row
    // (the MV atlas has its own size).
    void upload_rows(ID3D12Resource* texture, const std::vector<std::uint8_t>& bytes, UINT row_bytes) {
        transfer(texture, const_cast<std::vector<std::uint8_t>*>(&bytes), true, row_bytes);
    }
    std::vector<std::uint8_t> readback_rows(ID3D12Resource* texture, UINT row_bytes, UINT rows) {
        std::vector<std::uint8_t> bytes(static_cast<std::size_t>(row_bytes) * rows);
        transfer(texture, &bytes, false, row_bytes);
        return bytes;
    }

    ComPtr<ID3D12Device> device;
    ComPtr<ID3D12CommandQueue> queue;
    ComPtr<ID3D12Fence> fence;
    std::uint64_t fence_value{};
    HANDLE event{};

private:
    void transfer(ID3D12Resource* texture, std::vector<std::uint8_t>* bytes, bool to_texture, UINT row_bytes) {
        const D3D12_RESOURCE_DESC description = texture->GetDesc();
        D3D12_PLACED_SUBRESOURCE_FOOTPRINT layout{};
        UINT rows = 0;
        UINT64 row_size = 0, total = 0;
        device->GetCopyableFootprints(&description, 0, 1, 0, &layout, &rows, &row_size, &total);
        D3D12_HEAP_PROPERTIES heap{};
        heap.Type = to_texture ? D3D12_HEAP_TYPE_UPLOAD : D3D12_HEAP_TYPE_READBACK;
        D3D12_RESOURCE_DESC buffer{};
        buffer.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        buffer.Width = total;
        buffer.Height = 1;
        buffer.DepthOrArraySize = 1;
        buffer.MipLevels = 1;
        buffer.SampleDesc.Count = 1;
        buffer.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        ComPtr<ID3D12Resource> staging;
        require_hresult(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &buffer,
                            to_texture ? D3D12_RESOURCE_STATE_GENERIC_READ : D3D12_RESOURCE_STATE_COPY_DEST,
                            nullptr, IID_PPV_ARGS(staging.GetAddressOf())),
            "staging buffer");
        if (to_texture) {
            std::uint8_t* mapped = nullptr;
            require_hresult(staging->Map(0, nullptr, reinterpret_cast<void**>(&mapped)), "Map(upload)");
            for (UINT y = 0; y < rows; ++y) {
                std::memcpy(mapped + layout.Offset + static_cast<std::size_t>(y) * layout.Footprint.RowPitch,
                    bytes->data() + static_cast<std::size_t>(y) * row_bytes, row_bytes);
            }
            staging->Unmap(0, nullptr);
        }
        ComPtr<ID3D12CommandAllocator> allocator;
        ComPtr<ID3D12GraphicsCommandList> list;
        require_hresult(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,
                            IID_PPV_ARGS(allocator.GetAddressOf())),
            "CreateCommandAllocator");
        require_hresult(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator.Get(),
                            nullptr, IID_PPV_ARGS(list.GetAddressOf())),
            "CreateCommandList");
        D3D12_TEXTURE_COPY_LOCATION image{};
        image.pResource = texture;
        image.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        D3D12_TEXTURE_COPY_LOCATION linear{};
        linear.pResource = staging.Get();
        linear.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        linear.PlacedFootprint = layout;
        // COMMON is promoted to the copy state and decays back after the list.
        if (to_texture) {
            list->CopyTextureRegion(&image, 0, 0, 0, &linear, nullptr);
        } else {
            list->CopyTextureRegion(&linear, 0, 0, 0, &image, nullptr);
        }
        require_hresult(list->Close(), "Close");
        ID3D12CommandList* lists[] = {list.Get()};
        queue->ExecuteCommandLists(1, lists);
        require_hresult(queue->Signal(fence.Get(), ++fence_value), "Signal");
        wait(fence.Get(), fence_value);
        if (!to_texture) {
            std::uint8_t* mapped = nullptr;
            require_hresult(staging->Map(0, nullptr, reinterpret_cast<void**>(&mapped)), "Map(readback)");
            for (UINT y = 0; y < rows; ++y) {
                std::memcpy(bytes->data() + static_cast<std::size_t>(y) * row_bytes,
                    mapped + layout.Offset + static_cast<std::size_t>(y) * layout.Footprint.RowPitch, row_bytes);
            }
            staging->Unmap(0, nullptr);
        }
    }
};

// What DCS Control's engine module shares, made the same way (NT handles of
// this process), on the test's device.
class FakeProducer final {
public:
    FakeProducer(Gpu& gpu, const std::wstring& suffix) : gpu_(gpu) {
        const std::wstring name = std::wstring(cm::block_name) + suffix;
        mapping_ = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, 4096, name.c_str());
        require(mapping_ != nullptr, "producer: CreateFileMappingW");
        block_ = static_cast<cm::Header*>(MapViewOfFile(mapping_, FILE_MAP_ALL_ACCESS, 0, 0, 4096));
        require(block_ != nullptr, "producer: MapViewOfFile");
        make_resources();
    }
    ~FakeProducer() {
        close_handles();
        for (HANDLE handle : retired_) {
            CloseHandle(handle);
        }
        if (block_ != nullptr) {
            UnmapViewOfFile(block_);
        }
        if (mapping_ != nullptr) {
            CloseHandle(mapping_);
        }
    }
    FakeProducer(const FakeProducer&) = delete;
    FakeProducer& operator=(const FakeProducer&) = delete;

    // New textures and fences: a new generation (the old handles stay open,
    // as the engine keeps them for 2 s).
    void make_resources() {
        close_handles(true);
        D3D12_HEAP_PROPERTIES heap{};
        heap.Type = D3D12_HEAP_TYPE_DEFAULT;
        D3D12_RESOURCE_DESC description{};
        description.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        description.Width = kAtlasWidth;
        description.Height = kAtlasHeight;
        description.DepthOrArraySize = 1;
        description.MipLevels = 1;
        description.Format = DXGI_FORMAT_R8_UNORM;
        description.SampleDesc.Count = 1;
        for (int index = 0; index < cm::slot_count; ++index) {
            textures_[index].Reset();
            require_hresult(gpu_.device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_SHARED, &description,
                                D3D12_RESOURCE_STATE_COMMON, nullptr,
                                IID_PPV_ARGS(textures_[index].GetAddressOf())),
                "producer: slot texture");
            require_hresult(gpu_.device->CreateSharedHandle(textures_[index].Get(), nullptr, GENERIC_ALL,
                                nullptr, &texture_handles_[index]),
                "producer: texture handle");
        }
        fence_.Reset();
        release_fence_.Reset();
        require_hresult(gpu_.device->CreateFence(0, D3D12_FENCE_FLAG_SHARED, IID_PPV_ARGS(fence_.GetAddressOf())),
            "producer: fence");
        require_hresult(gpu_.device->CreateSharedHandle(fence_.Get(), nullptr, GENERIC_ALL, nullptr, &fence_handle_),
            "producer: fence handle");
        require_hresult(gpu_.device->CreateFence(
                            0, D3D12_FENCE_FLAG_SHARED, IID_PPV_ARGS(release_fence_.GetAddressOf())),
            "producer: release fence");
        require_hresult(gpu_.device->CreateSharedHandle(
                            release_fence_.Get(), nullptr, GENERIC_ALL, nullptr, &release_fence_handle_),
            "producer: release fence handle");
        ++generation_;
        header_ = {};
        header_.magic = cm::block_magic;
        header_.version = cm::block_version;
        header_.structSize = sizeof(cm::Header);
        header_.flags = cm::header_flags::active | cm::header_flags::fence | cm::header_flags::release_fence |
            cm::header_flags::reader_heartbeat;
        header_.generation = generation_;
        header_.slotCount = cm::slot_count;
        header_.format = cm::format_r8_unorm;
        header_.atlasW = kAtlasWidth;
        header_.atlasH = kAtlasHeight;
        header_.ownerPid = GetCurrentProcessId();
        const LUID luid = gpu_.device->GetAdapterLuid();
        header_.adapterLuid = static_cast<std::uint64_t>(luid.LowPart) |
            (static_cast<std::uint64_t>(static_cast<std::uint32_t>(luid.HighPart)) << 32U);
        for (int index = 0; index < cm::slot_count; ++index) {
            header_.textureHandle[index] = reinterpret_cast<std::uintptr_t>(texture_handles_[index]);
        }
        header_.fenceHandle = reinterpret_cast<std::uintptr_t>(fence_handle_);
        header_.releaseFenceHandle = reinterpret_cast<std::uintptr_t>(release_fence_handle_);
        header_.qpcFrequency = qpc_frequency();
        publish();
    }

    // Draws the frame with `display_time` into the next slot (both eyes'
    // rects; `fill` marks the texels) and commits it; the fence is
    // signalled only by signal().
    std::uint64_t commit(std::int64_t display_time, std::uint8_t fill, std::uint32_t view_mask = 3U) {
        const int slot = next_slot_;
        next_slot_ = (next_slot_ + 1) % cm::slot_count;
        last_pattern_.assign(static_cast<std::size_t>(kAtlasWidth) * kAtlasHeight, 0);
        for (UINT y = 0; y < kAtlasHeight; ++y) {
            for (UINT x = 0; x < kAtlasWidth; ++x) {
                // A diagonal band per eye: something to compare.
                if (((x % kViewWidth) + y) % 7U < 3U) {
                    last_pattern_[static_cast<std::size_t>(y) * kAtlasWidth + x] = fill;
                }
            }
        }
        gpu_.upload(textures_[slot].Get(), last_pattern_);
        cm::MaskSlot& record = header_.slot[slot];
        record = {};
        record.maskSeq = ++mask_seq_;
        record.engineFrame = mask_seq_;
        record.displayTime = display_time;
        record.qpcCommit = qpc_now();
        record.flags = cm::slot_flags::valid | cm::slot_flags::display_time;
        record.viewMask = view_mask;
        // DCS Control (0034): views 2 and 3 (the focus insets) with
        // view_mask's bits 2 and 3, their tangents from focus_tan_ (their
        // rects alias the periphery's: only the tangents are read).
        for (int view = 0; view < cm::max_views; ++view) {
            cm::MaskView& entry = record.view[view];
            const bool focus = view >= 2;
            entry.flags = (view_mask & (1U << view)) != 0
                ? cm::view_flags::valid | cm::view_flags::stencil | (focus ? cm::view_flags::focus : 0U)
                : 0U;
            entry.x = static_cast<std::uint32_t>(view % 2) * kViewWidth;
            entry.y = 0;
            entry.w = kViewWidth;
            entry.h = kAtlasHeight;
            entry.srcW = kViewWidth * 2;
            entry.srcH = kAtlasHeight * 2;
            entry.divisor = 2;
            entry.fovTan[0] = focus ? focus_tan_[0] : -1.0F;
            entry.fovTan[1] = focus ? focus_tan_[1] : 1.0F;
            entry.fovTan[2] = focus ? focus_tan_[2] : 0.8F;
            entry.fovTan[3] = focus ? focus_tan_[3] : -0.8F;
        }
        header_.newestMaskSeq = mask_seq_;
        header_.newestSlot = static_cast<std::uint32_t>(slot);
        publish();
        return mask_seq_;
    }

    void signal(std::uint64_t value) {
        require_hresult(fence_->Signal(value), "producer: Signal");
    }

    void publish(std::int64_t heartbeat_age_ms = 0) {
        header_.heartbeatQpc = qpc_now() - heartbeat_age_ms * header_.qpcFrequency / 1000;
        cm::seqlock_write(block_, header_);
    }

    std::uint64_t reader_heartbeat() const {
        return cm::reader_heartbeat_of(block_).load(std::memory_order_acquire);
    }
    void clear_reader_heartbeat() {
        cm::reader_heartbeat_of(block_).store(0, std::memory_order_release);
    }
    // DCS Control (0041): a header write that never ends (seq odd) until
    // the next publish().
    void hold_seqlock() {
        cm::seq_of(block_).fetch_or(1U, std::memory_order_acq_rel);
    }

    cm::Header header_{};
    std::vector<std::uint8_t> last_pattern_;
    ComPtr<ID3D12Fence> release_fence_;
    // DCS Control (0034): the focus views' tangents commit() writes.
    std::array<float, 4> focus_tan_{-0.3F, 0.25F, 0.2F, -0.35F};

private:
    void close_handles(bool keep = false) {
        for (HANDLE& handle : texture_handles_) {
            if (handle != nullptr) {
                keep ? retired_.push_back(handle) : static_cast<void>(CloseHandle(handle));
                handle = nullptr;
            }
        }
        for (HANDLE* handle : {&fence_handle_, &release_fence_handle_}) {
            if (*handle != nullptr) {
                keep ? retired_.push_back(*handle) : static_cast<void>(CloseHandle(*handle));
                *handle = nullptr;
            }
        }
    }

    Gpu& gpu_;
    HANDLE mapping_{};
    cm::Header* block_{};
    std::array<ComPtr<ID3D12Resource>, cm::slot_count> textures_{};
    std::array<HANDLE, cm::slot_count> texture_handles_{};
    ComPtr<ID3D12Fence> fence_;
    HANDLE fence_handle_{};
    HANDLE release_fence_handle_{};
    std::vector<HANDLE> retired_;
    std::uint32_t generation_{1000};
    std::uint64_t mask_seq_{};
    int next_slot_{};
};

// DCS Control (0035): the depth companion as the engine module shares it:
// its own block and R16G16_FLOAT slot atlases (NT handles of this process),
// the mask producer's fence handle (one fence), committed into the slot the
// mask producer just used, with its seq and generation.
class FakeDepthProducer final {
public:
    FakeDepthProducer(Gpu& gpu, const std::wstring& suffix, const FakeProducer& mask) : gpu_(gpu) {
        const std::wstring name = std::wstring(cd::block_name) + suffix;
        mapping_ = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, 4096, name.c_str());
        require(mapping_ != nullptr, "depth producer: CreateFileMappingW");
        block_ = static_cast<cd::Header*>(MapViewOfFile(mapping_, FILE_MAP_ALL_ACCESS, 0, 0, 4096));
        require(block_ != nullptr, "depth producer: MapViewOfFile");
        D3D12_HEAP_PROPERTIES heap{};
        heap.Type = D3D12_HEAP_TYPE_DEFAULT;
        D3D12_RESOURCE_DESC description{};
        description.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        description.Width = kAtlasWidth;
        description.Height = kAtlasHeight;
        description.DepthOrArraySize = 1;
        description.MipLevels = 1;
        description.Format = DXGI_FORMAT_R16G16_FLOAT;
        description.SampleDesc.Count = 1;
        for (int index = 0; index < cd::slot_count; ++index) {
            require_hresult(gpu_.device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_SHARED, &description,
                                D3D12_RESOURCE_STATE_COMMON, nullptr, IID_PPV_ARGS(textures_[index].GetAddressOf())),
                "depth producer: slot texture");
            require_hresult(gpu_.device->CreateSharedHandle(
                                textures_[index].Get(), nullptr, GENERIC_ALL, nullptr, &handles_[index]),
                "depth producer: texture handle");
        }
        header_.magic = cd::block_magic;
        header_.version = cd::block_version;
        header_.structSize = sizeof(cd::Header);
        header_.flags = cd::header_flags::active | cd::header_flags::fence | cd::header_flags::reader_heartbeat |
            cd::header_flags::shares_mask_fence | cd::header_flags::slot_time; // DCS Control (0039): R74a
        header_.generation = mask.header_.generation;
        header_.slotCount = cd::slot_count;
        header_.format = cd::format_r16g16_float;
        header_.atlasW = kAtlasWidth;
        header_.atlasH = kAtlasHeight;
        header_.ownerPid = GetCurrentProcessId();
        header_.adapterLuid = mask.header_.adapterLuid;
        for (int index = 0; index < cd::slot_count; ++index) {
            header_.textureHandle[index] = reinterpret_cast<std::uintptr_t>(handles_[index]);
        }
        header_.fenceHandle = mask.header_.fenceHandle;
        header_.qpcFrequency = qpc_frequency();
        header_.revision = cd::contract_revision;
        publish();
    }
    ~FakeDepthProducer() {
        for (HANDLE handle : handles_) {
            if (handle != nullptr) {
                CloseHandle(handle);
            }
        }
        if (block_ != nullptr) {
            UnmapViewOfFile(block_);
        }
        if (mapping_ != nullptr) {
            CloseHandle(mapping_);
        }
    }
    FakeDepthProducer(const FakeDepthProducer&) = delete;
    FakeDepthProducer& operator=(const FakeDepthProducer&) = delete;

    // The depth of the mask producer's last commit (its slot, seq and
    // display time), each eye posed: eye e at x = -0.03 + 0.06 e, turned 90
    // degrees about y, the world camera 13 mm from the cockpit's along the
    // eye's x (the dual camera); and the mask slot's depth bit set. Before
    // the mask producer signals.
    void commit(FakeProducer& mask,
        std::uint32_t slot_flags = cd::slot_flags::valid | cd::slot_flags::display_time | cd::slot_flags::poses) {
        const int slot = static_cast<int>(mask.header_.newestSlot);
        const cm::MaskSlot& mask_slot = mask.header_.slot[slot];
        pattern_.assign(static_cast<std::size_t>(kAtlasWidth) * kAtlasHeight * 4U, 0);
        for (std::size_t texel = 0; texel < pattern_.size() / 4U; ++texel) {
            // 0.5 m (half 0x3800) on every third texel, 65504 (0x7bff) behind.
            const std::uint16_t nearest = texel % 3U == 0 ? 0x3800U : 0U;
            const std::uint16_t farthest = 0x7bffU;
            std::memcpy(&pattern_[texel * 4U], &nearest, 2);
            std::memcpy(&pattern_[texel * 4U + 2U], &farthest, 2);
        }
        gpu_.upload(textures_[slot].Get(), pattern_, 4);
        cd::DepthSlot& record = header_.slot[slot];
        record = {};
        record.seq = mask_slot.maskSeq;
        record.engineFrame = mask_slot.engineFrame;
        record.displayTime = mask_slot.displayTime;
        record.qpcCommit = qpc_now();
        record.flags = slot_flags;
        record.viewMask = mask_slot.viewMask & 3U;
        record.xrSpace = 0x1234;
        const float half = std::sqrt(0.5F);
        for (int view = 0; view < 2; ++view) {
            cd::DepthView& entry = record.view[view];
            const cm::MaskView& grid = mask_slot.view[view];
            entry.flags = (record.viewMask & (1U << view)) != 0
                ? cd::view_flags::valid | cd::view_flags::same_grid_as_mask | cd::view_flags::pose |
                    cd::view_flags::jitter | cd::view_flags::dual_camera | cd::view_flags::boost
                : 0U;
            entry.x = grid.x;
            entry.y = grid.y;
            entry.w = grid.w;
            entry.h = grid.h;
            entry.srcW = grid.srcW;
            entry.srcH = grid.srcH;
            entry.divisor = grid.divisor;
            std::memcpy(entry.fovTan, grid.fovTan, sizeof(entry.fovTan));
            entry.boostShiftM = view == 0 ? -0.013F : 0.013F;
            entry.worldMinusCockpitM[0] = entry.boostShiftM;
            entry.jitterPx[0] = 0.25F;
            entry.jitterPx[1] = -0.375F;
            entry.poseOrientation[1] = half;
            entry.poseOrientation[3] = half;
            entry.posePosition[0] = -0.03F + 0.06F * static_cast<float>(view);
            entry.posePosition[1] = 1.2F;
            entry.xrFov[0] = -0.8F;
            entry.xrFov[1] = 0.8F;
            entry.xrFov[2] = 0.7F;
            entry.xrFov[3] = -0.7F;
        }
        // DCS Control (0039): the frame's content time (R74a), when one is
        // set; none (seq 0) otherwise.
        header_.slotTime[slot] = {};
        if (pose_qpc != 0) {
            cd::SlotTime& time = header_.slotTime[slot];
            time.seq = record.seq;
            time.poseQpc = pose_qpc;
            time.poseReturnQpc = pose_qpc + 800;
            time.poseDisplayTime = record.displayTime;
            time.flags = time_flags;
            time.locateCalls = 1;
        }
        header_.newestSeq = record.seq;
        header_.newestSlot = static_cast<std::uint32_t>(slot);
        publish();
        // The engine writes the depth header before the mask header.
        mask.header_.slot[slot].flags |= cm::slot_flags::depth;
        mask.publish();
    }

    void publish() {
        header_.heartbeatQpc = qpc_now();
        cd::seqlock_write(block_, header_);
    }
    std::uint64_t reader_heartbeat() const {
        return cd::reader_heartbeat_of(block_).load(std::memory_order_acquire);
    }

    cd::Header header_{};
    std::vector<std::uint8_t> pattern_;
    // DCS Control (0039): the next commit's SlotTime (0: no record).
    std::int64_t pose_qpc{};
    std::uint32_t time_flags{};

private:
    Gpu& gpu_;
    HANDLE mapping_{};
    cd::Header* block_{};
    std::array<ComPtr<ID3D12Resource>, cd::slot_count> textures_{};
    std::array<HANDLE, cd::slot_count> handles_{};
};

// DCS Control (0036): DCS's motion vectors as the engine module shares them:
// their own block, R16G16_FLOAT MV atlases and R8_UINT class atlases of their
// own size (the render resolution's grid, not the mask's), the mask
// producer's fence handle, committed into the slot the mask producer just
// used, with its seq and generation.
constexpr UINT kMotionAtlasWidth = 32;
constexpr UINT kMotionAtlasHeight = 16;
constexpr UINT kMotionViewWidth = 16;

class FakeMotionProducer final {
public:
    FakeMotionProducer(Gpu& gpu, const std::wstring& suffix, const FakeProducer& mask) : gpu_(gpu) {
        const std::wstring name = std::wstring(cmv::block_name) + suffix;
        mapping_ = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, 4096, name.c_str());
        require(mapping_ != nullptr, "motion producer: CreateFileMappingW");
        block_ = static_cast<cmv::Header*>(MapViewOfFile(mapping_, FILE_MAP_ALL_ACCESS, 0, 0, 4096));
        require(block_ != nullptr, "motion producer: MapViewOfFile");
        D3D12_HEAP_PROPERTIES heap{};
        heap.Type = D3D12_HEAP_TYPE_DEFAULT;
        D3D12_RESOURCE_DESC description{};
        description.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        description.Width = kMotionAtlasWidth;
        description.Height = kMotionAtlasHeight;
        description.DepthOrArraySize = 1;
        description.MipLevels = 1;
        description.SampleDesc.Count = 1;
        for (int index = 0; index < cmv::slot_count; ++index) {
            description.Format = DXGI_FORMAT_R16G16_FLOAT;
            require_hresult(gpu_.device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_SHARED, &description,
                                D3D12_RESOURCE_STATE_COMMON, nullptr, IID_PPV_ARGS(textures_[index].GetAddressOf())),
                "motion producer: MV atlas");
            require_hresult(gpu_.device->CreateSharedHandle(
                                textures_[index].Get(), nullptr, GENERIC_ALL, nullptr, &handles_[index]),
                "motion producer: MV handle");
            description.Format = DXGI_FORMAT_R8_UINT;
            require_hresult(gpu_.device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_SHARED, &description,
                                D3D12_RESOURCE_STATE_COMMON, nullptr, IID_PPV_ARGS(classes_[index].GetAddressOf())),
                "motion producer: class atlas");
            require_hresult(gpu_.device->CreateSharedHandle(
                                classes_[index].Get(), nullptr, GENERIC_ALL, nullptr, &class_handles_[index]),
                "motion producer: class handle");
        }
        header_.magic = cmv::block_magic;
        header_.version = cmv::block_version;
        header_.structSize = sizeof(cmv::Header);
        header_.flags = cmv::header_flags::active | cmv::header_flags::fence | cmv::header_flags::reader_heartbeat |
            cmv::header_flags::shares_mask_fence | cmv::header_flags::class_atlas |
            cmv::header_flags::slot_time; // DCS Control (0039): R74a
        header_.generation = mask.header_.generation;
        header_.slotCount = cmv::slot_count;
        header_.format = cmv::format_r16g16_float;
        header_.atlasW = kMotionAtlasWidth;
        header_.atlasH = kMotionAtlasHeight;
        header_.ownerPid = GetCurrentProcessId();
        header_.adapterLuid = mask.header_.adapterLuid;
        for (int index = 0; index < cmv::slot_count; ++index) {
            header_.textureHandle[index] = reinterpret_cast<std::uintptr_t>(handles_[index]);
            header_.classTextureHandle[index] = reinterpret_cast<std::uintptr_t>(class_handles_[index]);
        }
        header_.classFormat = cmv::format_r8_uint;
        header_.fenceHandle = mask.header_.fenceHandle;
        header_.qpcFrequency = qpc_frequency();
        header_.revision = cmv::contract_revision;
        publish();
    }
    ~FakeMotionProducer() {
        for (HANDLE handle : handles_) {
            if (handle != nullptr) {
                CloseHandle(handle);
            }
        }
        for (HANDLE handle : class_handles_) {
            if (handle != nullptr) {
                CloseHandle(handle);
            }
        }
        for (HANDLE handle : depth_handles_) { // DCS Control (0128)
            if (handle != nullptr) {
                CloseHandle(handle);
            }
        }
        if (block_ != nullptr) {
            UnmapViewOfFile(block_);
        }
        if (mapping_ != nullptr) {
            CloseHandle(mapping_);
        }
    }
    FakeMotionProducer(const FakeMotionProducer&) = delete;
    FakeMotionProducer& operator=(const FakeMotionProducer&) = delete;

    static constexpr std::uint32_t kProven = cmv::slot_flags::valid | cmv::slot_flags::display_time |
        cmv::slot_flags::jitter_free | cmv::slot_flags::sky_is_infinity;

    // The MVs of the mask producer's last commit (its slot, seq and display
    // time), pointing at `previous_display_time`, both eyes side by side;
    // before the mask producer signals.
    void commit(FakeProducer& mask, std::int64_t previous_display_time, std::uint32_t slot_flags = kProven,
        std::uint32_t view_mask = 3U) {
        const int slot = static_cast<int>(mask.header_.newestSlot);
        const cm::MaskSlot& mask_slot = mask.header_.slot[slot];
        pattern_.assign(static_cast<std::size_t>(kMotionAtlasWidth) * kMotionAtlasHeight * 4U, 0);
        classes_pattern_.assign(static_cast<std::size_t>(kMotionAtlasWidth) * kMotionAtlasHeight, 0);
        for (std::size_t texel = 0; texel < classes_pattern_.size(); ++texel) {
            // Half floats from the seq and the texel: something to compare.
            const std::uint16_t x = static_cast<std::uint16_t>(0x3c00U + ((texel + mask_slot.maskSeq) & 0x3ffU));
            const std::uint16_t y = static_cast<std::uint16_t>(0xbc00U + (texel & 0x3ffU));
            std::memcpy(&pattern_[texel * 4U], &x, 2);
            std::memcpy(&pattern_[texel * 4U + 2U], &y, 2);
            classes_pattern_[texel] = static_cast<std::uint8_t>((texel % 5U) | (texel % 7U == 0U ? 0x80U : 0U));
        }
        gpu_.upload_rows(textures_[slot].Get(), pattern_, kMotionAtlasWidth * 4U);
        gpu_.upload_rows(classes_[slot].Get(), classes_pattern_, kMotionAtlasWidth);
        cmv::MotionSlot& record = header_.slot[slot];
        record = {};
        record.seq = mask_slot.maskSeq;
        record.engineFrame = mask_slot.engineFrame;
        record.displayTime = mask_slot.displayTime;
        record.qpcCommit = qpc_now();
        // The previous committed seq (any but 0: the first commit has none).
        record.prevSeq = mask_slot.maskSeq + 0x10000U;
        record.prevDisplayTime = previous_display_time;
        record.flags = slot_flags;
        record.viewMask = view_mask;
        for (int view = 0; view < cmv::periphery_views; ++view) {
            cmv::MotionView& entry = record.view[view];
            entry.flags = (view_mask & (1U << view)) != 0 ? cmv::view_flags::valid : 0U;
            entry.x = static_cast<std::uint32_t>(view) * kMotionViewWidth;
            entry.y = 0;
            entry.w = kMotionViewWidth;
            entry.h = kMotionAtlasHeight;
            entry.srcW = kMotionViewWidth;
            entry.srcH = kMotionAtlasHeight;
            std::memcpy(entry.fovTan, mask_slot.view[view].fovTan, sizeof(entry.fovTan));
            entry.jitterCurPx[0] = 0.25F;
            entry.jitterCurPx[1] = -0.375F;
            entry.jitterPrevPx[0] = -0.1F;
            entry.jitterPrevPx[1] = 0.2F;
        }
        // DCS Control (0039): the frame's content time (R74a), when one is
        // set; none (seq 0) otherwise.
        header_.slotTime[slot] = {};
        if (pose_qpc != 0) {
            cmv::SlotTime& time = header_.slotTime[slot];
            time.seq = record.seq;
            time.poseQpc = pose_qpc;
            time.poseReturnQpc = pose_qpc + 800;
            time.poseDisplayTime = record.displayTime;
            time.flags = time_flags;
            time.locateCalls = 1;
        }
        header_.newestSeq = record.seq;
        header_.newestSlot = static_cast<std::uint32_t>(slot);
        publish();
    }

    void publish() {
        header_.heartbeatQpc = qpc_now();
        cmv::seqlock_write(block_, header_);
    }
    std::uint64_t reader_heartbeat() const {
        return cmv::reader_heartbeat_of(block_).load(std::memory_order_acquire);
    }

    // DCS Control (0128): revision 4's depth planes (R16_FLOAT, the atlas's
    // size), shared; published with the next focus commit.
    void make_depth_planes() {
        D3D12_HEAP_PROPERTIES heap{};
        heap.Type = D3D12_HEAP_TYPE_DEFAULT;
        D3D12_RESOURCE_DESC description{};
        description.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        description.Width = kMotionAtlasWidth;
        description.Height = kMotionAtlasHeight;
        description.DepthOrArraySize = 1;
        description.MipLevels = 1;
        description.SampleDesc.Count = 1;
        description.Format = DXGI_FORMAT_R16_FLOAT;
        for (int index = 0; index < cmv::slot_count; ++index) {
            require_hresult(gpu_.device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_SHARED, &description,
                                D3D12_RESOURCE_STATE_COMMON, nullptr, IID_PPV_ARGS(depths_[index].GetAddressOf())),
                "motion producer: depth plane");
            require_hresult(gpu_.device->CreateSharedHandle(
                                depths_[index].Get(), nullptr, GENERIC_ALL, nullptr, &depth_handles_[index]),
                "motion producer: depth handle");
        }
    }

    // DCS Control (0128): revision 4 on the slot just committed: the focus
    // views 2 (the atlas's top half) and 3 (its bottom half), their
    // viewMask bits, `view_flags` on both (jitter_proven, depth_plane), and
    // with `depth` the depth plane (its pattern uploaded, its handles and
    // flags published).
    void commit_focus(std::uint32_t view_flags, bool depth, std::uint32_t revision = 4U) {
        const int slot = static_cast<int>(header_.newestSlot);
        cmv::MotionSlot& record = header_.slot[slot];
        header_.revision = revision;
        header_.flags |= cmv::header_flags::focus_views;
        record.viewMask |= 12U;
        for (int eye = 0; eye < cmv::focus_views; ++eye) {
            cmv::MotionView& entry = header_.focusView[slot][eye];
            entry = record.view[0];
            entry.flags = cmv::view_flags::valid | cmv::view_flags::focus | view_flags;
            entry.x = 0;
            entry.y = static_cast<std::uint32_t>(eye) * (kMotionAtlasHeight / 2U);
            entry.w = kMotionAtlasWidth;
            entry.h = kMotionAtlasHeight / 2U;
            entry.srcW = entry.w;
            entry.srcH = entry.h;
            entry.fovTan[0] *= 0.5F;
            entry.fovTan[1] *= 0.5F;
            entry.fovTan[2] *= 0.5F;
            entry.fovTan[3] *= 0.5F;
        }
        if (depth) {
            depth_pattern_.assign(static_cast<std::size_t>(kMotionAtlasWidth) * kMotionAtlasHeight * 2U, 0);
            for (std::size_t texel = 0; texel * 2U < depth_pattern_.size(); ++texel) {
                const std::uint16_t value = static_cast<std::uint16_t>(0x4000U + ((texel * 3U + record.seq) & 0x3ffU));
                std::memcpy(&depth_pattern_[texel * 2U], &value, 2);
            }
            gpu_.upload_rows(depths_[slot].Get(), depth_pattern_, kMotionAtlasWidth * 2U);
            header_.flags |= cmv::header_flags::depth_plane;
            header_.depthFormat = cmv::format_r16_float;
            for (int index = 0; index < cmv::slot_count; ++index) {
                header_.depthTextureHandle[index] = reinterpret_cast<std::uintptr_t>(depth_handles_[index]);
            }
            record.flags |= cmv::slot_flags::depth_plane;
        }
        publish();
    }

    cmv::Header header_{};
    std::vector<std::uint8_t> pattern_;
    std::vector<std::uint8_t> classes_pattern_;
    std::vector<std::uint8_t> depth_pattern_; // DCS Control (0128)
    // DCS Control (0039): the next commit's SlotTime (0: no record).
    std::int64_t pose_qpc{};
    std::uint32_t time_flags{};

private:
    Gpu& gpu_;
    HANDLE mapping_{};
    cmv::Header* block_{};
    std::array<ComPtr<ID3D12Resource>, cmv::slot_count> textures_{};
    std::array<ComPtr<ID3D12Resource>, cmv::slot_count> classes_{};
    std::array<HANDLE, cmv::slot_count> handles_{};
    std::array<HANDLE, cmv::slot_count> class_handles_{};
    // DCS Control (0128): revision 4's depth planes (make_depth_planes).
    std::array<ComPtr<ID3D12Resource>, cmv::slot_count> depths_{};
    std::array<HANDLE, cmv::slot_count> depth_handles_{};
};

std::wstring test_suffix(const wchar_t* name) {
    return std::wstring(L"_xrfg_test_") + name + L"_" + std::to_wstring(GetCurrentProcessId());
}

xrfg::CockpitMaskConsumerOptions test_options(const std::wstring& suffix) {
    xrfg::CockpitMaskConsumerOptions options;
    options.suffix_from_environment = false;
    options.suffix = suffix;
    options.retry_milliseconds = 0;
    options.heartbeat_store_milliseconds = 0;
    return options;
}

void test_missing_block_retries_once_a_second(Gpu& gpu) {
    const std::wstring suffix = test_suffix(L"retry");
    auto options = test_options(suffix);
    options.retry_milliseconds = 1000;
    xrfg::CockpitMaskConsumer consumer;
    require_hresult(consumer.initialize(gpu.device.Get(), {}, options), "consumer initialize");
    require(consumer.acquire(100) == nullptr, "retry: no block, no mask");
    require(consumer.stats().last == xrfg::CockpitMaskLookup::no_block, "retry: the first look finds no block");
    FakeProducer producer(gpu, suffix);
    producer.commit(200, 255);
    producer.signal(1);
    require(consumer.acquire(200) == nullptr, "retry: not looked for again at once");
    require(consumer.stats().last == xrfg::CockpitMaskLookup::retry_wait, "retry: the next look is due later");
    Sleep(1100);
    producer.publish(); // the engine writes the header every frame
    require(consumer.acquire(200) != nullptr, "retry: found a second later, and paired");
    std::cout << "cockpit mask: a missing block is looked for once a second\n";
}

// DCS Control (0097): handles that fail to open are tried again at most once
// a retry interval for the same generation (they were tried every frame); a
// new generation is tried at once. The mask's block and the depth companion's.
void test_open_failure_backs_off(Gpu& gpu) {
    constexpr std::uintptr_t bogus = 0x7FFFFFFCU; // no handle of this process
    const std::wstring suffix = test_suffix(L"openbackoff");
    FakeProducer producer(gpu, suffix);
    auto options = test_options(suffix);
    options.retry_milliseconds = 1000;
    {
        xrfg::CockpitMaskConsumer consumer;
        require_hresult(consumer.initialize(gpu.device.Get(), {}, options), "consumer initialize");
        const std::uintptr_t good = producer.header_.textureHandle[0];
        producer.header_.textureHandle[0] = bogus;
        std::uint64_t seq = producer.commit(100, 255);
        producer.signal(seq);
        require(consumer.acquire(100) == nullptr && consumer.stats().last == xrfg::CockpitMaskLookup::open_failed &&
                consumer.stats().open_failures == 1 && consumer.stats().open_retry_waits == 0,
            "open backoff: the first open of a bad handle fails");
        for (int frame = 0; frame < 5; ++frame) {
            producer.publish();
            require(consumer.acquire(100) == nullptr && consumer.stats().last == xrfg::CockpitMaskLookup::open_failed,
                "open backoff: the generation stays without masks");
        }
        require(consumer.stats().open_failures == 1 && consumer.stats().open_retry_waits == 5,
            "open backoff: not tried again within the retry interval");
        Sleep(1100);
        producer.publish();
        require(consumer.acquire(100) == nullptr && consumer.stats().open_failures == 2,
            "open backoff: tried again once the interval is over");
        producer.header_.textureHandle[0] = good;
        producer.make_resources(); // a new generation
        seq = producer.commit(200, 255);
        producer.signal(seq);
        auto frame = consumer.acquire(200);
        require(frame != nullptr && consumer.stats().open_failures == 2 && consumer.stats().generations_opened == 1,
            "open backoff: a new generation is tried at once, and pairs");
        gpu.wait(frame->ready_fence.Get(), frame->ready_value);
    }
    {
        FakeProducer mask(gpu, suffix + L"_d");
        FakeDepthProducer depth(gpu, suffix + L"_d", mask);
        auto depth_options = test_options(suffix + L"_d");
        depth_options.retry_milliseconds = 1000;
        depth_options.cockpit_depth = true;
        xrfg::CockpitMaskConsumer consumer;
        require_hresult(consumer.initialize(gpu.device.Get(), {}, depth_options), "consumer initialize");
        depth.header_.textureHandle[0] = bogus;
        for (int frame = 0; frame < 4; ++frame) {
            const std::uint64_t seq = mask.commit(300 + frame, 255);
            depth.commit(mask);
            mask.signal(seq);
            auto got = consumer.acquire(300 + frame);
            require(got != nullptr && !got->depth && consumer.stats().depth_last == xrfg::CockpitDepthLookup::open_failed,
                "open backoff: the mask without depth while depth fails to open");
            gpu.wait(got->ready_fence.Get(), got->ready_value);
        }
        require(consumer.stats().depth_open_failures == 1 && consumer.stats().depth_open_retry_waits == 3,
            "open backoff: depth tried once within the retry interval");
    }
    std::cout << "cockpit mask: a failed open is tried again once a retry interval, a new generation at once\n";
}

void test_pairing_gpu_wait_release_and_heartbeat(Gpu& gpu) {
    const std::wstring suffix = test_suffix(L"pair");
    FakeProducer producer(gpu, suffix);
    std::vector<std::int64_t> logged;
    xrfg::CockpitMaskConsumer consumer;
    require_hresult(consumer.initialize(gpu.device.Get(),
                        [&logged](std::int64_t code, std::uint64_t, std::uint64_t, std::uint64_t) {
                            logged.push_back(code);
                        },
                        test_options(suffix)),
        "consumer initialize");

    require(producer.reader_heartbeat() == 0, "heartbeat: none before the reader looks");
    const std::uint64_t seq = producer.commit(1000, 255);
    const std::int64_t before = qpc_now();
    auto frame = consumer.acquire(1000);
    require(frame != nullptr, "pairing: the frame's own slot gives a mask");
    const std::uint64_t heartbeat = producer.reader_heartbeat();
    require(heartbeat >= static_cast<std::uint64_t>(before) && heartbeat <= static_cast<std::uint64_t>(qpc_now()),
        "heartbeat: stored (QPC) while consuming");
    require(frame->display_time == 1000 && frame->mask_seq == seq, "pairing: the frame's display time and maskSeq");
    require(frame->views[0].valid && frame->views[1].valid && frame->views[1].x == kViewWidth &&
            frame->views[0].width == kViewWidth && frame->views[0].fov_tan[2] == 0.8F,
        "pairing: both eyes' rects and tangents");
    // The copy waits for the producer's fence on the GPU, not here.
    Sleep(100);
    require(frame->ready_fence->GetCompletedValue() < frame->ready_value,
        "pairing: the copy waits on the GPU for the producer's fence");
    require(consumer.acquire(1000) == frame, "pairing: the same frame again for the same display time");
    producer.signal(seq);
    gpu.wait(frame->ready_fence.Get(), frame->ready_value);
    require(gpu.readback(frame->texture.Get()) == producer.last_pattern_, "pairing: the copy holds the slot");
    gpu.wait(producer.release_fence_.Get(), seq);
    require(producer.release_fence_->GetCompletedValue() == seq, "release fence: signalled with the slot's maskSeq");

    require(consumer.acquire(999) == nullptr, "pairing: another frame's display time gets no mask");
    require(consumer.stats().last == xrfg::CockpitMaskLookup::no_slot, "pairing: no slot for it");
    require(consumer.acquire(0) == nullptr, "pairing: display time 0 never pairs");
    // DCS Control (0143): the first miss after a pairing is described
    // (result=25), the second within 100 ms only counted.
    require(std::count(logged.begin(), logged.end(), 25) == 1,
        "miss record: one result=25 for two misses within 100 ms of each other");

    // A slot whose eyes are not valid.
    producer.commit(1100, 255, 0U);
    producer.signal(seq + 1);
    require(consumer.acquire(1100) == nullptr, "views: no valid view, no mask");
    require(consumer.stats().last == xrfg::CockpitMaskLookup::no_view, "views: reported");

    // Stale: the producer's heartbeat older than 500 ms.
    const std::uint64_t stale_seq = producer.commit(1200, 255);
    producer.signal(stale_seq);
    producer.publish(800);
    require(consumer.acquire(1200) == nullptr, "stale: no mask");
    require(consumer.stats().last == xrfg::CockpitMaskLookup::stale, "stale: reported");
    // The reader heartbeat is stored whatever the header says: an idle
    // producer starts again only after it sees one.
    producer.clear_reader_heartbeat();
    producer.header_.flags = 0;
    producer.publish();
    require(consumer.acquire(1201) == nullptr, "inactive: no mask");
    require(consumer.stats().last == xrfg::CockpitMaskLookup::header_unusable, "inactive: reported");
    require(producer.reader_heartbeat() != 0, "heartbeat: stored while the export is inactive");
    producer.header_.flags =
        cm::header_flags::active | cm::header_flags::fence | cm::header_flags::release_fence;

    // Another adapter.
    const std::uint64_t luid = producer.header_.adapterLuid;
    producer.header_.adapterLuid = luid + 1;
    producer.publish();
    require(consumer.acquire(1200) == nullptr &&
            consumer.stats().last == xrfg::CockpitMaskLookup::adapter_mismatch,
        "adapter: another adapter's export is not used");
    producer.header_.adapterLuid = luid;
    producer.publish();
    require(consumer.acquire(1200) != nullptr, "stale: fresh again, the frame pairs");

    // A new generation: new textures and fences, opened again.
    const auto opened = consumer.stats().generations_opened;
    producer.make_resources();
    const std::uint64_t new_seq = producer.commit(1300, 128);
    auto renewed = consumer.acquire(1300);
    require(renewed != nullptr && consumer.stats().generations_opened == opened + 1,
        "generation: a new generation is opened and pairs");
    producer.signal(new_seq);
    gpu.wait(renewed->ready_fence.Get(), renewed->ready_value);
    require(gpu.readback(renewed->texture.Get()) == producer.last_pattern_,
        "generation: the copy holds the new generation's slot");

    // The ring: frames still held by a synthesizer are never written over.
    std::vector<std::shared_ptr<xrfg::D3D12CockpitMaskFrame>> held;
    held.push_back(std::move(renewed));
    for (std::int64_t time = 1400; time < 1400 + 12; ++time) {
        const std::uint64_t ring_seq = producer.commit(time, 255);
        producer.signal(ring_seq);
        auto next = consumer.acquire(time);
        if (next == nullptr) {
            require(consumer.stats().last == xrfg::CockpitMaskLookup::ring_busy, "ring: busy when all are held");
            break;
        }
        for (const auto& other : held) {
            require(other->texture != next->texture, "ring: a held copy is not reused");
        }
        held.push_back(std::move(next));
    }
    require(held.size() <= 6, "ring: at most ring_size copies");
    held.clear();
    require(std::find(logged.begin(), logged.end(), 2) != logged.end(), "log: the generations opened (result=2)");
    require(std::find(logged.begin(), logged.end(), 1) != logged.end(), "log: the presence changes (result=1)");
    std::cout << "cockpit mask: pairing, GPU wait, release fence, staleness, generation, adapter, ring\n";
}

void test_stall_stops_the_heartbeat(Gpu& gpu) {
    const std::wstring suffix = test_suffix(L"stall");
    FakeProducer producer(gpu, suffix);
    auto options = test_options(suffix);
    options.stall_milliseconds = 150;
    std::uint64_t never_signalled = 0;
    {
        xrfg::CockpitMaskConsumer consumer;
        require_hresult(consumer.initialize(gpu.device.Get(), {}, options), "consumer initialize");
        never_signalled = producer.commit(2000, 255);
        auto frame = consumer.acquire(2000);
        require(frame != nullptr && producer.reader_heartbeat() != 0, "stall: paired, heartbeat stored");
        Sleep(250);
        producer.clear_reader_heartbeat();
        producer.commit(2001, 255);
        require(consumer.acquire(2001) == nullptr &&
                consumer.stats().last == xrfg::CockpitMaskLookup::stalled,
            "stall: a copy that never completes turns the masks off");
        // Whatever waited on the copy is released.
        require(frame->ready_fence->GetCompletedValue() >= frame->ready_value,
            "stall: the copy's dependants are released");
        require(consumer.acquire(2002) == nullptr && producer.reader_heartbeat() == 0,
            "stall: the heartbeat is no longer stored");
        require(consumer.stats().heartbeats_stopped == 1, "stall: the heartbeat stopped once");
    }
    // The producer's late signal lets the copy queue finish.
    producer.signal(never_signalled + 10);
    {
        xrfg::CockpitMaskConsumer consumer;
        require_hresult(consumer.initialize(gpu.device.Get(), {}, test_options(suffix)), "consumer initialize");
        const std::uint64_t seq = producer.commit(3000, 255);
        producer.signal(seq);
        require(consumer.acquire(3000) != nullptr && producer.reader_heartbeat() != 0,
            "end: heartbeat stored while consuming");
    }
    require(producer.reader_heartbeat() == 0, "end: the heartbeat is cleared when the consumer goes");
    std::cout << "cockpit mask: a stalled copy turns masks and the heartbeat off; the end clears it\n";
}

// DCS Control (0040): a stall ends once the copy queue has run everything
// queued before it and the stall's hold has passed (result=15), the hold
// doubling with each stall; the frames after it are copied as before.
void test_stall_recovers(Gpu& gpu) {
    const std::wstring suffix = test_suffix(L"recover");
    FakeProducer producer(gpu, suffix);
    auto options = test_options(suffix);
    options.stall_milliseconds = 100;
    options.stall_recovery_milliseconds = 300;
    xrfg::CockpitMaskConsumer consumer;
    std::vector<std::int64_t> logged;
    require_hresult(consumer.initialize(gpu.device.Get(),
                        [&logged](std::int64_t code, std::uint64_t, std::uint64_t, std::uint64_t) {
                            logged.push_back(code);
                        },
                        options),
        "consumer initialize");
    std::int64_t time = 2100;
    for (std::uint64_t stall = 1; stall <= 2; ++stall) {
        const std::uint64_t held = producer.commit(time, 255);
        require(consumer.acquire(time++) != nullptr, "recover: paired before the stall");
        Sleep(180);
        producer.commit(time, 255);
        require(consumer.acquire(time++) == nullptr &&
                consumer.stats().last == xrfg::CockpitMaskLookup::stalled && consumer.stats().stalls == stall,
            "recover: the copy that never completed stalls the masks");
        const auto stalled_at = std::chrono::steady_clock::now();
        const DWORD hold = 300U << (stall - 1U);
        if (stall == 1) {
            // The queue catches up at once: off for the hold all the same.
            producer.signal(held);
            Sleep(hold / 2U);
            producer.commit(time, 255);
            require(consumer.acquire(time++) == nullptr &&
                    consumer.stats().last == xrfg::CockpitMaskLookup::stalled,
                "recover: off for the hold though the queue caught up");
        } else {
            // Still behind past the hold: off however long it takes.
            Sleep(hold + 50U);
            producer.commit(time, 255);
            require(consumer.acquire(time++) == nullptr &&
                    consumer.stats().last == xrfg::CockpitMaskLookup::stalled,
                "recover: off while the copy queue is still behind");
            producer.signal(held);
        }
        std::shared_ptr<xrfg::D3D12CockpitMaskFrame> back;
        std::uint64_t back_seq = 0;
        for (int attempt = 0; attempt < 300 && back == nullptr; ++attempt) {
            back_seq = producer.commit(time, 128);
            producer.signal(back_seq);
            back = consumer.acquire(time++);
            if (back == nullptr) {
                Sleep(10);
            }
        }
        const auto off_for = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - stalled_at);
        require(back != nullptr && consumer.stats().stall_recoveries == stall,
            "recover: masks are back once the queue caught up");
        require(off_for.count() >= static_cast<long long>(hold) - 20,
            "recover: not before the hold (doubled for the second stall): " + std::to_string(off_for.count()) +
                " ms");
        gpu.wait(back->ready_fence.Get(), back->ready_value);
        require(gpu.readback(back->texture.Get()) == producer.last_pattern_, "recover: the copy holds the new slot");
        back.reset();
    }
    require(std::count(logged.begin(), logged.end(), 5) == 2 && std::count(logged.begin(), logged.end(), 15) == 2,
        "recover: two stalls (result=5) and two recoveries (result=15) logged");
    std::cout << "cockpit mask: a stall ends once the copy queue has caught up, after a doubling hold\n";
}

// DCS Control (0040): the release fence's signals queued after the last copy
// have run once the consumer is gone (the end waits for one more done_fence
// signal behind them).
void test_end_drains_release_signals(Gpu& gpu) {
    const std::wstring suffix = test_suffix(L"enddrain");
    FakeProducer producer(gpu, suffix);
    std::uint64_t newest = 0;
    {
        xrfg::CockpitMaskConsumer consumer;
        require_hresult(consumer.initialize(gpu.device.Get(), {}, test_options(suffix)), "consumer initialize");
        const std::uint64_t seq = producer.commit(2500, 255);
        producer.signal(seq);
        require(consumer.acquire(2500) != nullptr, "end drain: paired");
        newest = producer.commit(2501, 255);
        producer.signal(newest);
        require(consumer.acquire(2599) == nullptr && consumer.stats().last == xrfg::CockpitMaskLookup::no_slot,
            "end drain: no slot, the newest released");
    }
    require(producer.release_fence_->GetCompletedValue() >= newest,
        "end drain: the release signal queued after the last copy has run");
    std::cout << "cockpit mask: the end drains the release signals as well\n";
}

// DCS Control (0041): R76. The reader pauses while the producer fills every
// slot: all are held (above the release fence), and a producer before R76
// then skips its frames without refreshing its heartbeat. The stale header
// still releases them, so the producer publishes again and masks come back;
// a header held busy releases what the last consistent one showed.
void test_stale_heartbeat_releases_held_slots(Gpu& gpu) {
    const std::wstring suffix = test_suffix(L"pause");
    FakeProducer producer(gpu, suffix);
    xrfg::CockpitMaskConsumer consumer;
    require_hresult(consumer.initialize(gpu.device.Get(), {}, test_options(suffix)), "consumer initialize");
    const std::uint64_t first = producer.commit(9000, 255);
    producer.signal(first);
    auto frame = consumer.acquire(9000);
    require(frame != nullptr, "pause: paired before the pause");
    gpu.wait(frame->ready_fence.Get(), frame->ready_value);
    gpu.wait(producer.release_fence_.Get(), first);
    frame.reset();
    // The pause: every slot committed again, none released.
    std::uint64_t newest = first;
    for (int index = 0; index < cm::slot_count; ++index) {
        newest = producer.commit(9001 + index, 255);
        producer.signal(newest);
    }
    require(producer.release_fence_->GetCompletedValue() < newest - static_cast<std::uint64_t>(cm::slot_count - 1),
        "pause: every slot is held");
    // The old producer skips frames now, its heartbeat ageing.
    producer.publish(800);
    require(consumer.acquire(9100) == nullptr && consumer.stats().last == xrfg::CockpitMaskLookup::stale,
        "pause: the header is stale");
    gpu.wait(producer.release_fence_.Get(), newest, 2000);
    require(producer.release_fence_->GetCompletedValue() == newest,
        "pause: the stale header releases every slot up to newestMaskSeq");
    // The producer may write again: masks are back with its next frame.
    const std::uint64_t back = producer.commit(9101, 128);
    producer.signal(back);
    auto again = consumer.acquire(9101);
    require(again != nullptr, "pause: masks are back once the producer publishes");
    gpu.wait(again->ready_fence.Get(), again->ready_value);
    require(gpu.readback(again->texture.Get()) == producer.last_pattern_, "pause: the copy holds the new slot");
    gpu.wait(producer.release_fence_.Get(), back);
    again.reset();

    // Busy: the last consistent header's newest goes back.
    const std::uint64_t paired = producer.commit(9200, 255);
    const std::uint64_t later = producer.commit(9201, 255);
    producer.signal(later);
    auto busy_frame = consumer.acquire(9200);
    require(busy_frame != nullptr, "busy: paired before");
    gpu.wait(producer.release_fence_.Get(), paired);
    require(producer.release_fence_->GetCompletedValue() == paired, "busy: the copy releases its own slot alone");
    producer.hold_seqlock();
    require(consumer.acquire(9202) == nullptr && consumer.stats().last == xrfg::CockpitMaskLookup::header_busy,
        "busy: the header is held");
    gpu.wait(producer.release_fence_.Get(), later, 2000);
    require(producer.release_fence_->GetCompletedValue() == later,
        "busy: the last consistent header's newestMaskSeq is released");
    producer.publish();
    gpu.wait(busy_frame->ready_fence.Get(), busy_frame->ready_value);
    std::cout << "cockpit mask: a stale or busy header releases the held slots (R76)\n";
}

// DCS Control (0041): a copy that fails releases the slots: before it is
// queued, up to newestMaskSeq at once (nothing of this frame is pending);
// after it is queued, its own slot alone and only behind the copy (which
// waits for the producer's fence).
void test_copy_failures_release(Gpu& gpu) {
    using Options = xrfg::CockpitMaskConsumerOptions;
    int run = 0;
    for (const std::uint32_t failure :
        {Options::kTestFailListReset, Options::kTestFailListClose, Options::kTestFailQueueWait}) {
        const std::wstring suffix = test_suffix((L"copyfail" + std::to_wstring(++run)).c_str());
        FakeProducer producer(gpu, suffix);
        auto options = test_options(suffix);
        options.test_copy_failure = failure;
        xrfg::CockpitMaskConsumer consumer;
        require_hresult(consumer.initialize(gpu.device.Get(), {}, options), "consumer initialize");
        producer.commit(9300, 255);
        const std::uint64_t newest = producer.commit(9301, 255);
        const std::string what = "copy failure " + std::to_string(failure) + ": ";
        require(consumer.acquire(9300) == nullptr && consumer.stats().last == xrfg::CockpitMaskLookup::copy_failed,
            what + "reported");
        gpu.wait(producer.release_fence_.Get(), newest, 2000);
        require(producer.release_fence_->GetCompletedValue() == newest, what + "newestMaskSeq released");
    }
    const std::wstring suffix = test_suffix(L"copyfail_signal");
    FakeProducer producer(gpu, suffix);
    auto options = test_options(suffix);
    options.test_copy_failure = Options::kTestFailCopySignal;
    // DCS Control (0214): with copy timers, the failed signal's pair is
    // given back (it was never armed: no fence value).
    xrfg::g_copy_gpu_timing.store(true);
    xrfg::CockpitMaskConsumer consumer;
    require_hresult(consumer.initialize(gpu.device.Get(), {}, options), "consumer initialize");
    xrfg::g_copy_gpu_timing.store(false);
    const std::uint64_t own = producer.commit(9400, 255);
    const std::uint64_t newer = producer.commit(9401, 255);
    require(consumer.acquire(9400) == nullptr && consumer.stats().last == xrfg::CockpitMaskLookup::copy_failed,
        "copy failure after the copy: reported");
    require(consumer.test_copy_timer_pairs() == 0,
        "copy failure after the copy: the copy timer's pair was given back (0214), " +
            std::to_string(consumer.test_copy_timer_pairs()) + " still taken");
    Sleep(100);
    require(producer.release_fence_->GetCompletedValue() == 0,
        "copy failure after the copy: nothing released before the copy has run");
    producer.signal(own);
    gpu.wait(producer.release_fence_.Get(), own, 2000);
    Sleep(50);
    require(producer.release_fence_->GetCompletedValue() == own && own < newer,
        "copy failure after the copy: its own slot released behind it, not a newer one");
    require(consumer.acquire(9401) == nullptr && consumer.stats().last == xrfg::CockpitMaskLookup::stalled,
        "copy failure after the copy: masks off for the session");
    std::cout << "cockpit mask: a failed copy releases the slots it no longer reads\n";
}

// DCS Control (0041): a header that turns inactive while the handles open
// is rejected as a generation change is (mask, depth, motion), and the
// next frame opens them.
void test_inactive_header_at_open(Gpu& gpu) {
    const std::wstring suffix = test_suffix(L"inactive_open");
    FakeProducer producer(gpu, suffix);
    FakeDepthProducer depth(gpu, suffix, producer);
    FakeMotionProducer motion(gpu, suffix, producer);
    std::uint32_t deactivate = 0; // bit per block: 1 mask, 2 depth, 4 motion
    auto options = test_options(suffix);
    options.cockpit_depth = true;
    options.dcs_motion = true;
    options.test_before_open_recheck = [&](int which) {
        if ((deactivate & (1U << which)) == 0) {
            return;
        }
        if (which == 0) {
            producer.header_.flags &= ~cm::header_flags::active;
            producer.publish();
        } else if (which == 1) {
            depth.header_.flags &= ~cd::header_flags::active;
            depth.publish();
        } else {
            motion.header_.flags &= ~cmv::header_flags::active;
            motion.publish();
        }
    };
    xrfg::CockpitMaskConsumer consumer;
    require_hresult(consumer.initialize(gpu.device.Get(), {}, options), "consumer initialize");
    const auto commit = [&](std::int64_t time) {
        const std::uint64_t seq = producer.commit(time, 255);
        depth.commit(producer);
        motion.commit(producer, time - 10);
        return seq;
    };
    // The mask's header.
    deactivate = 1U;
    std::uint64_t seq = commit(9500);
    require(consumer.acquire(9500) == nullptr &&
            consumer.stats().last == xrfg::CockpitMaskLookup::generation_changed &&
            consumer.stats().generations_opened == 0,
        "inactive at open: the mask's handles are dropped");
    deactivate = 0;
    producer.header_.flags |= cm::header_flags::active;
    producer.signal(seq);
    // The depth's and the motion's headers.
    deactivate = 2U | 4U;
    seq = commit(9510);
    auto alone = consumer.acquire(9510);
    require(alone != nullptr && !alone->depth && !alone->motion && consumer.stats().generations_opened == 1,
        "inactive at open: the mask alone");
    require(consumer.stats().depth_last == xrfg::CockpitDepthLookup::generation_mismatch &&
            consumer.stats().depth_generations_opened == 0,
        "inactive at open: the depth's handles are dropped");
    require(consumer.stats().motion_last == xrfg::CockpitMotionLookup::generation_mismatch &&
            consumer.stats().motion_generations_opened == 0,
        "inactive at open: the motion's handles are dropped");
    producer.signal(seq);
    gpu.wait(alone->ready_fence.Get(), alone->ready_value);
    alone.reset();
    deactivate = 0;
    depth.header_.flags |= cd::header_flags::active;
    motion.header_.flags |= cmv::header_flags::active;
    // Active again: all three open and pair.
    seq = commit(9520);
    auto all = consumer.acquire(9520);
    require(all != nullptr && all->depth && all->motion && consumer.stats().depth_generations_opened == 1 &&
            consumer.stats().motion_generations_opened == 1,
        "inactive at open: opened once active again");
    producer.signal(seq);
    gpu.wait(all->ready_fence.Get(), all->ready_value);
    std::cout << "cockpit mask: a header inactive at open is rejected (mask, depth, motion)\n";
}

// DCS Control (0040): a rect whose x + w wraps in 32 bits passes the
// contracts' own view_usable(); the consumer checks in 64 bits and leaves
// that eye out (its mask and its MVs), the other eye as before.
// DCS Control (0143): result=25's fields, without a GPU.
void test_miss_record() {
    constexpr std::int64_t kFrame = 13'888'889; // ns, 72 Hz
    constexpr std::int64_t kFrequency = 10'000'000;
    const std::int64_t t0 = 5'000'000'000;
    std::array<xrfg::CockpitMaskMissSlot, 3> slots{};
    // Slots 0-2 hold frames 10, 11, 12 (slot 2 the newest).
    for (int i = 0; i < 3; ++i) {
        slots[static_cast<std::size_t>(i)] = {t0 + kFrame * (10 + i), static_cast<std::uint64_t>(100 + i),
            static_cast<std::uint64_t>(50 + i), 1'000'000 + 100'000 * i, true};
    }
    const auto field16 = [](std::uint64_t value, int i) {
        return static_cast<std::int16_t>(static_cast<std::uint16_t>(value >> (16 * i)));
    };
    const auto field8 = [](std::uint64_t value, int shift) {
        return static_cast<std::int8_t>(static_cast<std::uint8_t>(value >> shift));
    };
    // Frame 9 asked for: every slot newer, the slot was reused.
    auto record = xrfg::describe_cockpit_mask_miss(t0 + kFrame * 9, slots, 52, 2, 1'300'000, kFrequency, 3);
    require(record.kind == xrfg::CockpitMaskMissKind::reused && ((record.b >> 48) & 15U) == 1U,
        "miss record: older than every slot = reused");
    require(record.a == static_cast<std::uint64_t>(t0 + kFrame * 9), "miss record: a = the display time");
    require(field16(record.b, 0) == 138 && field16(record.b, 1) == 277 && field16(record.b, 2) == 416,
        "miss record: the slots' times relative to it, 0.1 ms");
    require(((record.b >> 52) & 3U) == 2U && (record.b >> 54) == 3U, "miss record: newest slot, misses not logged");
    require((record.c & 0xffU) == 2U && ((record.c >> 8) & 0xffU) == 1U && ((record.c >> 16) & 0xffU) == 0U,
        "miss record: the slots' maskSeq behind the newest");
    require(field8(record.c, 24) == -2 && field8(record.c, 32) == -1 && field8(record.c, 40) == 0,
        "miss record: the slots' engine frames relative to the newest");
    require((record.c >> 48) == 100U, "miss record: the newest commit's age, 0.1 ms");
    // Between frames 10 and 12 with a time none carries: never written.
    record = xrfg::describe_cockpit_mask_miss(t0 + kFrame * 11 + 1'000'000, slots, 52, 2, 1'300'000, kFrequency, 0);
    require(record.kind == xrfg::CockpitMaskMissKind::never_written, "miss record: inside the slots' times = never written");
    // Frame 13: not committed yet.
    record = xrfg::describe_cockpit_mask_miss(t0 + kFrame * 13, slots, 52, 2, 1'300'000, kFrequency, 0);
    require(record.kind == xrfg::CockpitMaskMissKind::ahead && field16(record.b, 2) == -138,
        "miss record: newer than every slot = ahead");
    // A slot with the time that is not pairable (a late commit).
    slots[1].pairable = false;
    record = xrfg::describe_cockpit_mask_miss(t0 + kFrame * 11, slots, 52, 2, 1'300'000, kFrequency, 0);
    require(record.kind == xrfg::CockpitMaskMissKind::unusable && field16(record.b, 1) == -32768,
        "miss record: the time in a slot that is not pairable");
    // Never written slots; no display time; saturation.
    slots[0] = {};
    slots[1] = {};
    slots[2].pairable = false;
    record = xrfg::describe_cockpit_mask_miss(t0, slots, 52, 2, 0, kFrequency, 5000);
    require(record.kind == xrfg::CockpitMaskMissKind::no_slot && (record.c & 0xffU) == 255U &&
            (record.b >> 54) == 0x3ffU && (record.c >> 48) == 0U,
        "miss record: no pairable slot, never written = 255, counts saturated");
    record = xrfg::describe_cockpit_mask_miss(0, slots, 52, 2, 0, kFrequency, 0);
    require(record.kind == xrfg::CockpitMaskMissKind::no_time, "miss record: no display time");
    std::cout << "cockpit mask: a no-slot miss is described by what the three slots held (result=25)\n";
}

void test_wrapped_rects(Gpu& gpu) {
    const std::wstring suffix = test_suffix(L"wrap");
    FakeProducer producer(gpu, suffix);
    FakeMotionProducer motion(gpu, suffix, producer);
    auto options = test_options(suffix);
    options.dcs_motion = true;
    xrfg::CockpitMaskConsumer consumer;
    require_hresult(consumer.initialize(gpu.device.Get(), {}, options), "consumer initialize");
    const std::uint64_t seq = producer.commit(2700, 255);
    const int slot = static_cast<int>(producer.header_.newestSlot);
    cm::MaskView& mask_view = producer.header_.slot[slot].view[1];
    mask_view.x = 0xFFFFFFF0U;
    mask_view.w = 0x20U;
    producer.publish();
    require(cm::view_usable(producer.header_, slot, 1), "wrap: the mask contract's check passes it");
    motion.commit(producer, 2690);
    cmv::MotionView& motion_view = motion.header_.slot[slot].view[1];
    motion_view.x = 0xFFFFFFF8U;
    motion_view.w = 0x10U;
    motion.publish();
    require(cmv::view_usable(motion.header_, slot, 1), "wrap: the motion contract's check passes it");
    producer.signal(seq);
    const auto frame = consumer.acquire(2700);
    require(frame != nullptr && frame->views[0].valid && !frame->views[1].valid,
        "wrap: the wrapped mask rect is left out, the other eye kept");
    require(frame->motion && frame->motion_views[0].valid && !frame->motion_views[1].valid,
        "wrap: the wrapped MV rect is left out, the other eye kept");
    gpu.wait(frame->ready_fence.Get(), frame->ready_value);
    std::cout << "cockpit mask: rects that wrap in 32 bits are left out\n";
}

// DCS Control (0040): the rect check, and the MVs' backoff decided once per
// pair for every eye.
void test_rects_and_motion_backoff() {
    require(xrfg::cockpit_rect_inside(0, 0, 48, 20, 48, 20) && !xrfg::cockpit_rect_inside(1, 0, 48, 20, 48, 20) &&
            !xrfg::cockpit_rect_inside(0, 1, 48, 20, 48, 20),
        "rect: the edges");
    require(!xrfg::cockpit_rect_inside(0xFFFFFFF0U, 0, 0x20U, 20, 48, 20) &&
            !xrfg::cockpit_rect_inside(0, 0xFFFFFFFFU, 48, 2, 48, 20),
        "rect: a sum that wraps in 32 bits is outside");
    {
        xrfg::DcsMotionBackoff backoff;
        // Over a fifth of the pixels fell back in every pair: the window
        // closes on its 32nd pair, the left eye having decided it already.
        for (std::int64_t pair = 1; pair < 32; ++pair) {
            require(!backoff.backing_off(pair) && !backoff.backing_off(pair), "backoff: not yet");
            backoff.add(pair, 10, 10);
            backoff.add(pair, 10, 10);
        }
        // A late result of an earlier pair (the other eye's) is no new pair.
        for (int late = 0; late < 8; ++late) {
            backoff.add(5, 10, 10);
        }
        require(backoff.remaining() == 0, "backoff: a late result does not close the window");
        require(!backoff.backing_off(32), "backoff: the left eye decides pair 32");
        const auto hold = backoff.add(32, 10, 10);
        require(backoff.remaining() == xrfg::DcsMotionBackoff::kBackoffPairs, "backoff: the window closed");
        // DCS Control (0272): the hold is reported as it begins, with the
        // window's pixels (31 pairs of two eyes, 8 late ones and this).
        require(hold && hold->pixels == 710U && hold->fallbacks == 710U && !backoff.add(32, 10, 10),
            "backoff: said once, with the window's pixels");
        require(!backoff.backing_off(32), "backoff: the right eye gets the left eye's answer for pair 32");
        std::uint64_t held = 0;
        for (std::int64_t pair = 33; pair < 33 + 200; ++pair) {
            const bool left = backoff.backing_off(pair);
            const bool right = backoff.backing_off(pair);
            require(left == right, "backoff: both eyes decide alike");
            held += left ? 1U : 0U;
        }
        require(held == xrfg::DcsMotionBackoff::kBackoffPairs, "backoff: the MVs held off for its pairs");
    }
    {
        // A healthy window: no backoff.
        xrfg::DcsMotionBackoff backoff;
        for (std::int64_t pair = 1; pair <= 64; ++pair) {
            require(!backoff.backing_off(pair), "healthy: no backoff");
            require(!backoff.add(pair, 100, 10) && !backoff.add(pair, 100, 10), "healthy: no hold said");
        }
        require(backoff.remaining() == 0, "healthy: nothing held");
    }
    std::cout << "cockpit mask: 64-bit rects, and one MV backoff decision per pair\n";
}

void test_heartbeat_is_throttled(Gpu& gpu) {
    const std::wstring suffix = test_suffix(L"throttle");
    FakeProducer producer(gpu, suffix);
    auto options = test_options(suffix);
    options.heartbeat_store_milliseconds = 250;
    xrfg::CockpitMaskConsumer consumer;
    require_hresult(consumer.initialize(gpu.device.Get(), {}, options), "consumer initialize");
    for (std::int64_t time = 4000; time < 4010; ++time) {
        const std::uint64_t seq = producer.commit(time, 255);
        producer.signal(seq);
        require(consumer.acquire(time) != nullptr, "throttle: paired");
    }
    require(consumer.stats().heartbeats_stored == 1, "throttle: one store per interval");
    Sleep(300);
    const std::uint64_t seq = producer.commit(4100, 255);
    producer.signal(seq);
    require(consumer.acquire(4100) != nullptr && consumer.stats().heartbeats_stored == 2,
        "throttle: stored again after the interval");
    std::cout << "cockpit mask: the heartbeat is stored at most every 250 ms\n";
}

// DCS Control (0034): the focus views' tangents come with the frame (views 2
// and 3, when the producer exports them), per eye; and every frame points at
// the consumer's counters.
void test_focus_views_and_counters(Gpu& gpu) {
    const std::wstring suffix = test_suffix(L"focus");
    FakeProducer producer(gpu, suffix);
    xrfg::CockpitMaskConsumer consumer;
    require_hresult(consumer.initialize(gpu.device.Get(), {}, test_options(suffix)), "consumer initialize");
    std::uint64_t seq = producer.commit(5000, 255, 15U);
    producer.signal(seq);
    const auto both = consumer.acquire(5000);
    require(both != nullptr && both->focus[0].valid && both->focus[1].valid &&
            both->focus[0].fov_tan == producer.focus_tan_ && both->focus[1].fov_tan == producer.focus_tan_,
        "focus: both eyes' insets and their tangents");
    require(both->counters != nullptr, "focus: the frame points at the counters");
    seq = producer.commit(5001, 255, 3U);
    producer.signal(seq);
    const auto none = consumer.acquire(5001);
    require(none != nullptr && !none->focus[0].valid && !none->focus[1].valid,
        "focus: none without the focus views");
    require(none->counters == both->counters, "focus: one set of counters for every frame");
    seq = producer.commit(5002, 255, 7U);
    producer.signal(seq);
    const auto left = consumer.acquire(5002);
    require(left != nullptr && left->focus[0].valid && !left->focus[1].valid, "focus: the left inset alone");
    producer.focus_tan_ = {0.4F, 0.2F, 0.2F, -0.2F}; // right < left: unusable
    seq = producer.commit(5003, 255, 15U);
    producer.signal(seq);
    const auto bad = consumer.acquire(5003);
    require(bad != nullptr && !bad->focus[0].valid && !bad->focus[1].valid, "focus: unusable tangents are not taken");
    std::cout << "cockpit mask: the focus insets' tangents and the pair counters\n";
}

// DCS Control (0156): with copy_timers the mask copies (on the consumer's
// COPY queue) land in the ledger as kind mask, with the bytes of their rects,
// once the copy ran; without it the consumer makes no timer and adds nothing.
void test_copy_timers(Gpu& gpu) {
    for (std::size_t kind = 0; kind < xrfg::kCopyGpuKinds; ++kind) {
        (void)xrfg::g_copy_gpu_ledger.take(static_cast<xrfg::CopyGpuKind>(kind));
    }
    for (const bool timing : {true, false}) {
        xrfg::g_copy_gpu_timing.store(timing);
        const std::wstring suffix = test_suffix(timing ? L"timers" : L"timers-off");
        FakeProducer producer(gpu, suffix);
        xrfg::CockpitMaskConsumer consumer;
        require_hresult(consumer.initialize(gpu.device.Get(), {}, test_options(suffix)), "consumer initialize");
        std::uint64_t seq = producer.commit(6000, 255, 15U);
        producer.signal(seq);
        const auto first = consumer.acquire(6000);
        require(first != nullptr && first->ready_fence, "timers: the first frame copied");
        gpu.wait(first->ready_fence.Get(), first->ready_value);
        // DCS Control (0214): the layer's xrEndFrame harvests every timer:
        // the first copy is in the ledger without another copy first.
        // (done_fence, the pair's, is signalled right behind ready_fence.)
        xrfg::CopyGpuTotals harvested{};
        for (int attempt = 0; attempt < 100 && harvested.count == 0; ++attempt) {
            xrfg::harvest_copy_gpu_timers();
            harvested = xrfg::g_copy_gpu_ledger.take(xrfg::CopyGpuKind::mask);
            if (harvested.count == 0 && timing) {
                Sleep(10);
            } else {
                break;
            }
        }
        if (timing) {
            require(harvested.count == 1 && harvested.bytes > 0,
                "timers: the first copy harvested at xrEndFrame (0214), count " +
                    std::to_string(harvested.count));
        } else {
            require(harvested.count == 0 && harvested.missed == 0, "timers off: nothing harvested");
        }
        // The next copy harvests the first one's timestamps.
        seq = producer.commit(6001, 255, 15U);
        producer.signal(seq);
        const auto second = consumer.acquire(6001);
        require(second != nullptr, "timers: the second frame copied");
        gpu.wait(second->ready_fence.Get(), second->ready_value);
        xrfg::harvest_copy_gpu_timers();
        const auto mask = xrfg::g_copy_gpu_ledger.take(xrfg::CopyGpuKind::mask);
        if (timing) {
            require(mask.count >= 1 && mask.bytes > 0 && mask.nanoseconds >= 0,
                "timers: the mask copy is in the ledger with its bytes");
        } else {
            require(mask.count == 0 && mask.missed == 0, "timers off: nothing in the ledger");
        }
    }
    xrfg::g_copy_gpu_timing.store(false);
    std::cout << "cockpit mask: copy GPU timers on the copy queue (0156)\n";
}

// Foveated layers: with CockpitMaskConsumerOptions::focus_views the focus
// views' own texels come with the frame (their rects and tangents, per eye),
// beside the periphery views, which are unchanged; without the option, or
// without the producer's views 2 and 3, none; never without a periphery
// view. The depth of the periphery views is paired as before when the depth
// producer has no focus views (focus_depth_views stay invalid).
void test_focus_view_texels(Gpu& gpu) {
    const std::wstring suffix = test_suffix(L"focustexels");
    FakeProducer producer(gpu, suffix);
    FakeDepthProducer depth(gpu, suffix, producer);
    auto options = test_options(suffix);
    options.cockpit_depth = true;
    {
        xrfg::CockpitMaskConsumer plain;
        require_hresult(plain.initialize(gpu.device.Get(), {}, options), "consumer initialize");
        const std::uint64_t seq = producer.commit(7000, 255, 15U);
        depth.commit(producer);
        producer.signal(seq);
        const auto frame = plain.acquire(7000);
        require(frame != nullptr && frame->focus[0].valid && frame->focus[1].valid &&
                !frame->focus_views[0].valid && !frame->focus_views[1].valid &&
                !frame->focus_depth_views[0].valid && !frame->focus_depth_views[1].valid,
            "focus texels: none without the option");
    }
    options.focus_views = true;
    xrfg::CockpitMaskConsumer consumer;
    require_hresult(consumer.initialize(gpu.device.Get(), {}, options), "consumer initialize");
    std::uint64_t seq = producer.commit(7001, 255, 15U);
    depth.commit(producer);
    producer.signal(seq);
    const auto both = consumer.acquire(7001);
    require(both != nullptr && both->views[0].valid && both->views[1].valid, "focus texels: the periphery views");
    for (int eye = 0; eye < 2; ++eye) {
        const cm::MaskView& source = producer.header_.slot[producer.header_.newestSlot].view[2 + eye];
        const xrfg::D3D12CockpitMaskView& view = both->focus_views[static_cast<std::size_t>(eye)];
        require(view.valid && view.x == source.x && view.y == source.y && view.width == source.w &&
                view.height == source.h && view.fov_tan == producer.focus_tan_,
            "focus texels: the focus view's rect and tangents");
        require(both->views[static_cast<std::size_t>(eye)].fov_tan != view.fov_tan,
            "focus texels: the periphery view keeps its own tangents");
    }
    require(both->depth && both->depth_views[0].valid && both->depth_views[1].valid &&
            !both->focus_depth_views[0].valid && !both->focus_depth_views[1].valid,
        "focus texels: the periphery depth as before, no focus depth without the producer's");
    seq = producer.commit(7002, 255, 7U);
    producer.signal(seq);
    const auto left = consumer.acquire(7002);
    require(left != nullptr && left->focus_views[0].valid && !left->focus_views[1].valid,
        "focus texels: the left focus view alone");
    seq = producer.commit(7003, 255, 3U);
    producer.signal(seq);
    const auto none = consumer.acquire(7003);
    require(none != nullptr && !none->focus_views[0].valid && !none->focus_views[1].valid,
        "focus texels: none without the focus views");
    seq = producer.commit(7004, 255, 12U);
    producer.signal(seq);
    require(consumer.acquire(7004) == nullptr, "focus texels: no frame from focus views alone");
    std::cout << "cockpit mask: the focus views' own texels (foveated layers)\n";
}

// Foveated layers: the ledger of queued Waits (D3D12QueueWaitLedger): a Wait
// is covered by an earlier one of the same queue and fence at that value or
// later, by nothing else; an entry keeps its queue and fence.
void test_queue_wait_ledger(Gpu& gpu) {
    ComPtr<ID3D12Fence> first;
    ComPtr<ID3D12Fence> second;
    require_hresult(gpu.device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(first.GetAddressOf())),
        "ledger: fence");
    require_hresult(gpu.device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(second.GetAddressOf())),
        "ledger: fence");
    D3D12_COMMAND_QUEUE_DESC description{};
    description.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    ComPtr<ID3D12CommandQueue> other;
    require_hresult(gpu.device->CreateCommandQueue(&description, IID_PPV_ARGS(other.GetAddressOf())),
        "ledger: queue");
    xrfg::D3D12QueueWaitLedger ledger;
    require(!ledger.covered(gpu.queue.Get(), first.Get(), 1), "ledger: nothing noted, nothing covered");
    require(!ledger.covered(nullptr, first.Get(), 1) && !ledger.covered(gpu.queue.Get(), nullptr, 1),
        "ledger: no queue or no fence is never covered");
    ledger.note(gpu.queue.Get(), first.Get(), 5);
    require(ledger.covered(gpu.queue.Get(), first.Get(), 5) && ledger.covered(gpu.queue.Get(), first.Get(), 3),
        "ledger: the value noted and every earlier one");
    require(!ledger.covered(gpu.queue.Get(), first.Get(), 6), "ledger: not a later value");
    require(!ledger.covered(gpu.queue.Get(), second.Get(), 1), "ledger: not another fence");
    require(!ledger.covered(other.Get(), first.Get(), 1), "ledger: not another queue");
    ledger.note(gpu.queue.Get(), first.Get(), 4);
    require(ledger.covered(gpu.queue.Get(), first.Get(), 5), "ledger: an earlier value noted later takes nothing back");
    ledger.note(other.Get(), first.Get(), 9);
    require(ledger.covered(other.Get(), first.Get(), 9) && !ledger.covered(gpu.queue.Get(), first.Get(), 9),
        "ledger: each queue has its own");
    require(ledger.skipped() == 4, "ledger: the covered waits are counted");
    // More pairs than it holds: the least recently used goes, and what is
    // left is still never wrong (a forgotten wait is only queued again).
    std::vector<ComPtr<ID3D12Fence>> many(20);
    for (std::size_t index = 0; index < many.size(); ++index) {
        require_hresult(gpu.device->CreateFence(
                            0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(many[index].GetAddressOf())),
            "ledger: fence");
        ledger.note(gpu.queue.Get(), many[index].Get(), index + 1U);
    }
    require(!ledger.covered(gpu.queue.Get(), first.Get(), 1), "ledger: the oldest entry was dropped");
    require(ledger.covered(gpu.queue.Get(), many.back().Get(), many.size()) &&
            !ledger.covered(gpu.queue.Get(), many.back().Get(), many.size() + 1U),
        "ledger: the newest entry holds");
    std::cout << "cockpit mask: the ledger of queued waits (foveated layers)\n";
}

// DCS Control (0151): d3d12_queue_wait_once leaves out a Wait the fence has
// already completed (it would not hold the queue), and only that: a Wait for a
// value not reached is queued and holds the queue's later work until the fence
// gets there; with a ledger, a skipped Wait notes nothing.
void test_queue_wait_reached(Gpu& gpu) {
    ComPtr<ID3D12Fence> producer;
    ComPtr<ID3D12Fence> marker;
    require_hresult(gpu.device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(producer.GetAddressOf())),
        "reached: fence");
    require_hresult(gpu.device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(marker.GetAddressOf())),
        "reached: fence");
    D3D12_COMMAND_QUEUE_DESC description{};
    description.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    ComPtr<ID3D12CommandQueue> queue;
    require_hresult(gpu.device->CreateCommandQueue(&description, IID_PPV_ARGS(queue.GetAddressOf())),
        "reached: queue");
    require_hresult(producer->Signal(5), "reached: CPU signal");
    xrfg::D3D12QueueWaitLedger ledger;
    for (xrfg::D3D12QueueWaitLedger* with : {static_cast<xrfg::D3D12QueueWaitLedger*>(nullptr), &ledger}) {
        bool skipped = false;
        for (const std::uint64_t value : {0ULL, 3ULL, 5ULL}) {
            require(SUCCEEDED(xrfg::d3d12_queue_wait_once(queue.Get(), producer.Get(), value, with, &skipped)) &&
                    skipped,
                "reached: a completed value is not queued");
        }
        require(with == nullptr || !ledger.covered(queue.Get(), producer.Get(), 1),
            "reached: a skipped wait notes nothing in the ledger");
    }
    // Not reached: queued, and the queue's next signal waits for it.
    bool skipped = true;
    require(SUCCEEDED(xrfg::d3d12_queue_wait_once(queue.Get(), producer.Get(), 7, nullptr, &skipped)) && !skipped,
        "reached: a value not completed is queued");
    require_hresult(queue->Signal(marker.Get(), 1), "reached: marker");
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    require(marker->GetCompletedValue() == 0, "reached: the queue passed a wait not completed");
    require_hresult(producer->Signal(7), "reached: CPU signal");
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (marker->GetCompletedValue() < 1 && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    require(marker->GetCompletedValue() == 1, "reached: the queue did not go on once the fence got there");
    // With a ledger, the queued one is noted and covers the same value again.
    require(SUCCEEDED(xrfg::d3d12_queue_wait_once(queue.Get(), producer.Get(), 9, &ledger, &skipped)) && !skipped,
        "reached: with a ledger, a value not completed is queued");
    require(SUCCEEDED(xrfg::d3d12_queue_wait_once(queue.Get(), producer.Get(), 9, &ledger, &skipped)) && skipped,
        "reached: with a ledger, the same wait again is covered");
    require_hresult(producer->Signal(9), "reached: CPU signal");
    std::cout << "cockpit mask: waits on a completed fence value are left out (0151)\n";
}

// DCS Control (0155): the optical flow gate of execute_nvidia_and_signal,
// modelled on two queues: an "optical flow" queue signals the shared flow
// fence (value 1, one pair's last eye), the synthesis queue gates on it, runs
// the next pack and signals the pack fence, and the next "optical flow" waits
// for the pack before signalling the flow fence again (value 2). Whether the
// gate is left out (the flow fence already at 1) or queued (not yet: the
// first optical flow held on a CPU event fence), the pack's signal comes
// after the first optical flow's, and the flow fence goes 0, 1, 2, never
// back: the same order as with the Wait always queued.
void test_flow_gate_order(Gpu& gpu) {
    const auto make_fence = [&](const char* what) {
        ComPtr<ID3D12Fence> fence;
        require_hresult(gpu.device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(fence.GetAddressOf())), what);
        return fence;
    };
    const auto make_queue = [&](const char* what) {
        D3D12_COMMAND_QUEUE_DESC description{};
        description.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
        ComPtr<ID3D12CommandQueue> queue;
        require_hresult(gpu.device->CreateCommandQueue(&description, IID_PPV_ARGS(queue.GetAddressOf())), what);
        return queue;
    };
    const auto settle = [](ID3D12Fence* fence, std::uint64_t value) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (fence->GetCompletedValue() < value && std::chrono::steady_clock::now() < deadline) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        return fence->GetCompletedValue() >= value;
    };
    for (const bool flow_done_first : {true, false}) {
        const auto flow = make_fence("flow gate: flow fence");
        const auto pack = make_fence("flow gate: pack fence");
        const auto hold = make_fence("flow gate: hold fence");
        const auto flow_queue = make_queue("flow gate: flow queue");
        const auto synthesis_queue = make_queue("flow gate: synthesis queue");
        // The first optical flow: held until `hold` reaches 1 when it is not
        // to be done before the gate.
        if (!flow_done_first) {
            require_hresult(flow_queue->Wait(hold.Get(), 1), "flow gate: hold");
        }
        require_hresult(flow_queue->Signal(flow.Get(), 1), "flow gate: first flow");
        if (flow_done_first) {
            require(settle(flow.Get(), 1), "flow gate: the first flow did not finish");
        }
        bool skipped = !flow_done_first;
        require(SUCCEEDED(xrfg::d3d12_queue_wait_once(synthesis_queue.Get(), flow.Get(), 1, nullptr, &skipped)) &&
                skipped == flow_done_first,
            "flow gate: left out exactly when the flow fence is already there");
        require_hresult(synthesis_queue->Signal(pack.Get(), 1), "flow gate: pack");
        // The next optical flow, after the pack.
        require_hresult(flow_queue->Wait(pack.Get(), 1), "flow gate: next flow waits for the pack");
        require_hresult(flow_queue->Signal(flow.Get(), 2), "flow gate: next flow");
        if (!flow_done_first) {
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
            require(pack->GetCompletedValue() == 0 && flow->GetCompletedValue() == 0,
                "flow gate: the pack ran before the previous optical flow");
            require_hresult(hold->Signal(1), "flow gate: release");
        }
        // The flow fence, sampled until it is at 2: 0, 1, 2 in that order.
        std::uint64_t seen = 0;
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (seen < 2 && std::chrono::steady_clock::now() < deadline) {
            const std::uint64_t now = flow->GetCompletedValue();
            require(now >= seen, "flow gate: the flow fence went back");
            seen = now;
        }
        require(seen == 2 && settle(pack.Get(), 1), "flow gate: the work did not complete");
    }
    std::cout << "cockpit mask: the optical flow gate is left out only once passed, order kept (0155)\n";
}

// Foveated layers, round 4: what the two layers' synthesizers tell each other
// (D3D12FoveatedLink). A cursor record is found only by its eye and by the
// very two frames it was made of; a record without a state buffer, a fence or
// a frame is no record; readers and the HUD refusal are per eye / per layer.
void test_foveated_link(Gpu& gpu) {
    ComPtr<ID3D12Fence> first;
    ComPtr<ID3D12Fence> second;
    require_hresult(gpu.device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(first.GetAddressOf())),
        "link: fence");
    require_hresult(gpu.device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(second.GetAddressOf())),
        "link: fence");
    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = D3D12_HEAP_TYPE_DEFAULT;
    D3D12_RESOURCE_DESC description{};
    description.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    description.Width = 4096;
    description.Height = 1;
    description.DepthOrArraySize = 1;
    description.MipLevels = 1;
    description.SampleDesc.Count = 1;
    description.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    ComPtr<ID3D12Resource> buffer;
    require_hresult(gpu.device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &description,
                        D3D12_RESOURCE_STATE_COMMON, nullptr, IID_PPV_ARGS(buffer.GetAddressOf())),
        "link: buffer");
    xrfg::D3D12FoveatedLink link;
    xrfg::D3D12FoveatedLink::CursorRecord found{};
    require(!link.cursor(0, 10, 20, &found), "link: nothing published, nothing found");
    xrfg::D3D12FoveatedLink::CursorRecord record{};
    record.state = buffer;
    record.view = 1;
    record.fence = first;
    record.fence_value = 7;
    record.previous_token = 10;
    record.current_token = 20;
    link.publish_cursor(0, record);
    require(link.cursor(0, 10, 20, &found) && found.state.Get() == buffer.Get() && found.view == 1 &&
            found.fence.Get() == first.Get() && found.fence_value == 7,
        "link: the record of the eye and the pair");
    require(!link.cursor(0, 10, 21, &found) && !link.cursor(0, 11, 20, &found) && !link.cursor(0, 20, 10, &found),
        "link: not another pair's record");
    require(!link.cursor(1, 10, 20, &found) && !link.cursor(2, 10, 20, &found), "link: not another eye's record");
    require(!link.cursor(0, 0, 20, &found) && !link.cursor(0, 10, 0, &found) && !link.cursor(0, 10, 20, nullptr),
        "link: no frame, no record");
    // Publishing something that is no record takes the eye's record away.
    xrfg::D3D12FoveatedLink::CursorRecord no_state = record;
    no_state.state.Reset();
    link.publish_cursor(0, no_state);
    require(!link.cursor(0, 10, 20, &found), "link: a record without a state buffer clears");
    link.publish_cursor(0, record);
    xrfg::D3D12FoveatedLink::CursorRecord no_frame = record;
    no_frame.previous_token = 0;
    link.publish_cursor(0, no_frame);
    require(!link.cursor(0, 10, 20, &found), "link: a record without its previous frame clears");
    link.publish_cursor(0, record);
    xrfg::D3D12FoveatedLink::CursorRecord no_fence = record;
    no_fence.fence.Reset();
    link.publish_cursor(0, no_fence);
    require(!link.cursor(0, 10, 20, &found), "link: a record without a fence clears");
    link.publish_cursor(1, record);
    link.publish_cursor(7, record); // no such eye: ignored
    require(link.cursor(1, 10, 20, &found) && !link.cursor(0, 10, 20, &found), "link: each eye has its own");
    link.clear_cursor(1);
    require(!link.cursor(1, 10, 20, &found), "link: cleared");
    // The periphery layer's reads.
    xrfg::D3D12FoveatedLink::CursorReader reader{};
    require(!link.cursor_reader(0, &reader), "link: no reader noted");
    link.note_cursor_reader(0, second.Get(), 9);
    link.note_cursor_reader(1, nullptr, 3); // no fence: ignored
    require(link.cursor_reader(0, &reader) && reader.fence.Get() == second.Get() && reader.fence_value == 9,
        "link: the eye's last reader");
    require(!link.cursor_reader(1, &reader) && !link.cursor_reader(2, &reader) && !link.cursor_reader(0, nullptr),
        "link: not another eye's reader");
    // HUD symbology: who cannot take it out.
    require(!link.hud_refused(false) && !link.hud_refused(true), "link: nothing refused");
    link.refuse_hud(true);
    require(link.hud_refused(true) && !link.hud_refused(false), "link: the focus layer's refusal is the focus layer's");
    link.refuse_hud(false);
    require(link.hud_refused(true) && link.hud_refused(false), "link: both refusals stand");
    std::cout << "cockpit mask: the link between the two layers' synthesizers (foveated layers, round 4)\n";
}

// Foveated layers, round 4: the cursor's position between the two layers of
// an eye and between two frames of a focus layer whose box moved
// (foveated_cursor_tangent, foveated_cursor_position; smooth_cursor.hlsl
// mirrors them). The shapes are the flown ones: a 1040 x 1028 periphery over
// the eye's field of view, a 2028 x 2004 focus over 0.34 of it per axis.
void test_foveated_cursor_positions() {
    const std::array<float, 4> periphery_rect{0.0F, 0.0F, 1040.0F, 1028.0F};
    const std::array<float, 4> periphery_tan{-1.0F, 1.0F, 0.75F, -0.75F};
    const std::array<float, 4> focus_rect{0.0F, 0.0F, 2028.0F, 2004.0F};
    const std::array<float, 4> focus_tan{-0.2F, 0.48F, 0.3F, -0.21F}; // 0.34 of 2 and of 1.5
    const auto close_to = [](float value, double expected, double tolerance) {
        return std::abs(static_cast<double>(value) - expected) <= tolerance;
    };
    // A focus position, its tangent, its periphery position, and back.
    const std::array<float, 2> focus_position{1000.0F, 800.0F};
    const auto tangent = xrfg::foveated_cursor_tangent(focus_position, focus_rect, focus_tan);
    const double tangent_x = -0.2 + 0.68 * 1000.0 / 2028.0;
    const double tangent_y = 0.3 - 0.51 * 800.0 / 2004.0;
    require(close_to(tangent[0], tangent_x, 1.0e-5) && close_to(tangent[1], tangent_y, 1.0e-5),
        "cursor positions: a focus pixel's tangent");
    const auto periphery_position = xrfg::foveated_cursor_position(tangent, periphery_rect, periphery_tan);
    require(close_to(periphery_position[0], (tangent_x + 1.0) / 2.0 * 1040.0, 1.0e-2) &&
            close_to(periphery_position[1], (tangent_y - 0.75) / -1.5 * 1028.0, 1.0e-2),
        "cursor positions: the same tangent in the periphery image");
    const auto back = xrfg::foveated_cursor_position(
        xrfg::foveated_cursor_tangent(periphery_position, periphery_rect, periphery_tan), focus_rect, focus_tan);
    require(close_to(back[0], 1000.0, 2.0e-2) && close_to(back[1], 800.0, 2.0e-2), "cursor positions: and back");
    // The template box: 70 focus pixels (the 2-degree spot, about 2.2 times
    // its 32-texel image) are about 12 periphery pixels, a scale of 0.38.
    const std::array<float, 2> focus_corner{1070.0F, 870.0F};
    const auto periphery_corner = xrfg::foveated_cursor_position(
        xrfg::foveated_cursor_tangent(focus_corner, focus_rect, focus_tan), periphery_rect, periphery_tan);
    const double periphery_side = 70.0 * (0.68 / 2028.0) / (2.0 / 1040.0);
    require(close_to(periphery_corner[0] - periphery_position[0], periphery_side, 1.0e-2) &&
            close_to(periphery_corner[1] - periphery_position[1], 70.0 * (0.51 / 2004.0) / (1.5 / 1028.0), 1.0e-2),
        "cursor positions: the box's size in periphery pixels");
    require(periphery_side / 32.0 > 0.25 && periphery_side / 32.0 < 0.4,
        "cursor positions: the periphery scale is below the templates' smallest (0.4) and above the composition's floor");
    // An image rectangle that does not start at the texture's corner.
    const std::array<float, 4> second_half{1040.0F, 16.0F, 1040.0F, 1028.0F};
    const auto shifted = xrfg::foveated_cursor_position(tangent, second_half, periphery_tan);
    require(close_to(shifted[0] - periphery_position[0], 1040.0, 1.0e-2) &&
            close_to(shifted[1] - periphery_position[1], 16.0, 1.0e-2),
        "cursor positions: the image rectangle's offset");
    // A gaze move: the focus box 0.05 of a tangent further right and 0.02
    // higher. The view-locked cursor keeps its tangent, so its pixel moves the
    // other way by the box's shift in focus pixels.
    const std::array<float, 4> moved_tan{-0.15F, 0.53F, 0.32F, -0.19F};
    const auto moved = xrfg::foveated_cursor_position(tangent, focus_rect, moved_tan);
    require(close_to(moved[0], 1000.0 - 0.05 / 0.68 * 2028.0, 2.0e-2) &&
            close_to(moved[1], 800.0 + 0.02 / 0.51 * 2004.0, 2.0e-2),
        "cursor positions: a gaze move is not a cursor move");
    std::cout << "cockpit mask: the cursor's position between the layers and across a gaze move "
                 "(foveated layers, round 4)\n";
}

// DCS Control (0035): the depth of a frame comes with its mask when both
// producers committed it (same slot, seq, generation; one fence: the copy
// waits once), with each eye's cockpit camera (DCS's pose less the dual
// camera's shift) and jitter; anything else is that frame without depth, its
// mask as before. Both reader heartbeats are stored, and cleared at the end.
void test_depth_pairing_and_heartbeats(Gpu& gpu) {
    const std::wstring suffix = test_suffix(L"depth");
    FakeProducer producer(gpu, suffix);
    FakeDepthProducer depth(gpu, suffix, producer);
    auto options = test_options(suffix);
    options.cockpit_depth = true;
    {
        xrfg::CockpitMaskConsumer consumer;
        std::vector<std::int64_t> logged;
        require_hresult(consumer.initialize(gpu.device.Get(),
                            [&logged](std::int64_t code, std::uint64_t, std::uint64_t, std::uint64_t) {
                                logged.push_back(code);
                            },
                            options),
            "consumer initialize");
        std::uint64_t seq = producer.commit(6000, 255);
        depth.commit(producer);
        auto frame = consumer.acquire(6000);
        require(frame != nullptr && frame->depth && frame->depth_texture != nullptr,
            "depth: a paired frame carries its depth");
        require(consumer.stats().depth_last == xrfg::CockpitDepthLookup::paired && consumer.stats().depth_paired == 1,
            "depth: reported paired");
        require(producer.reader_heartbeat() != 0 && depth.reader_heartbeat() != 0,
            "depth: both reader heartbeats are stored");
        require(frame->depth_space == 0x1234, "depth: the XrSpace of the poses");
        // Eye 0: at x -0.03, turned 90 degrees about y (its +x is tracking
        // -z), the world camera 13 mm from the cockpit's along its -x
        // (tracking +z): the cockpit camera sits at z -0.013.
        const xrfg::D3D12CockpitDepthView& left = frame->depth_views[0];
        require(left.valid && std::abs(left.cockpit_position.x + 0.03F) < 1.0e-5F &&
                std::abs(left.cockpit_position.y - 1.2F) < 1.0e-5F &&
                std::abs(left.cockpit_position.z + 0.013F) < 1.0e-5F,
            "depth: the cockpit camera is DCS's pose less the dual camera's shift");
        require(left.jitter_known && left.jitter_px[0] == 0.25F && left.jitter_px[1] == -0.375F,
            "depth: the jitter is carried");
        // The cockpit camera's move from the left eye's camera to the right
        // one's (tracking +0.06 x, +0.026 z), in the right camera's frame
        // (turned 90 degrees about y: its +z is tracking +x, its +x tracking
        // -z).
        xrfg::Vec3 delta{};
        require(xrfg::cockpit_camera_delta(frame->depth_views[0], frame->depth_views[1], delta) &&
                std::abs(delta.x + 0.026F) < 1.0e-4F && std::abs(delta.z - 0.06F) < 1.0e-4F &&
                std::abs(delta.y) < 1.0e-5F,
            "depth: the camera move in the current camera's frame");
        // One fence: the copy waits for the mask's seq, then holds both.
        Sleep(50);
        require(frame->ready_fence->GetCompletedValue() < frame->ready_value,
            "depth: the copy waits for the shared fence");
        producer.signal(seq);
        gpu.wait(frame->ready_fence.Get(), frame->ready_value);
        require(gpu.readback(frame->depth_texture.Get(), 4) == depth.pattern_, "depth: the copy holds the slot");
        require(gpu.readback(frame->texture.Get()) == producer.last_pattern_, "depth: the mask copy is unchanged");
        gpu.wait(producer.release_fence_.Get(), seq);
        frame.reset();

        const auto expect_no_depth = [&](xrfg::CockpitDepthLookup reason, const char* what) {
            require(consumer.stats().depth_last == reason, std::string("depth: ") + what + " is not reported");
        };
        // Another seq in the same slot: not this frame's depth.
        seq = producer.commit(6100, 255);
        depth.commit(producer);
        depth.header_.slot[producer.header_.newestSlot].seq = seq + 7;
        depth.publish();
        auto unpaired = consumer.acquire(6100);
        require(unpaired != nullptr && !unpaired->depth, "depth: another seq gives the mask alone");
        expect_no_depth(xrfg::CockpitDepthLookup::unpaired, "a seq mismatch");
        unpaired.reset(); // the ring holds six
        producer.signal(seq);
        // A late commit: no poses.
        seq = producer.commit(6200, 255);
        depth.commit(producer, cd::slot_flags::valid | cd::slot_flags::display_time | cd::slot_flags::late_commit);
        auto late = consumer.acquire(6200);
        require(late != nullptr && !late->depth, "depth: a late commit gives the mask alone");
        expect_no_depth(xrfg::CockpitDepthLookup::late_commit, "a late commit");
        late.reset(); // the ring holds six
        producer.signal(seq);
        // The mask slot without the depth bit.
        seq = producer.commit(6300, 255);
        depth.commit(producer);
        producer.header_.slot[producer.header_.newestSlot].flags &= ~cm::slot_flags::depth;
        producer.publish();
        auto unflagged = consumer.acquire(6300);
        require(unflagged != nullptr && !unflagged->depth, "depth: a mask slot without the depth bit");
        expect_no_depth(xrfg::CockpitDepthLookup::unpaired, "a mask slot without the bit");
        unflagged.reset(); // the ring holds six
        producer.signal(seq);
        // Another generation than the mask's.
        seq = producer.commit(6400, 255);
        depth.header_.generation += 1;
        depth.commit(producer);
        auto other_generation = consumer.acquire(6400);
        require(other_generation != nullptr && !other_generation->depth, "depth: another generation");
        expect_no_depth(xrfg::CockpitDepthLookup::generation_mismatch, "another generation");
        depth.header_.generation -= 1;
        other_generation.reset(); // the ring holds six
        producer.signal(seq);
        // Another fence than the mask's.
        seq = producer.commit(6500, 255);
        depth.header_.fenceHandle += 4;
        depth.commit(producer);
        auto other_fence = consumer.acquire(6500);
        require(other_fence != nullptr && !other_fence->depth, "depth: another fence");
        expect_no_depth(xrfg::CockpitDepthLookup::fence_mismatch, "another fence");
        depth.header_.fenceHandle -= 4;
        other_fence.reset(); // the ring holds six
        producer.signal(seq);
        // Idle (a heartbeat not fresh at the producer).
        seq = producer.commit(6600, 255);
        depth.header_.flags |= cd::header_flags::idle;
        depth.commit(producer);
        auto idle = consumer.acquire(6600);
        require(idle != nullptr && !idle->depth, "depth: an idle producer");
        expect_no_depth(xrfg::CockpitDepthLookup::idle, "an idle producer");
        depth.header_.flags &= ~cd::header_flags::idle;
        idle.reset(); // the ring holds six
        producer.signal(seq);
        // And paired again.
        seq = producer.commit(6700, 255);
        depth.commit(producer);
        auto again = consumer.acquire(6700);
        require(again != nullptr && again->depth, "depth: paired again");
        producer.signal(seq);
        gpu.wait(again->ready_fence.Get(), again->ready_value);
        require(consumer.stats().depth_misses == 6 && consumer.stats().depth_generations_opened == 1,
            "depth: the misses and the generation opened");
        require(std::find(logged.begin(), logged.end(), 10) != logged.end(), "depth: the textures opened (result=10)");
    }
    require(producer.reader_heartbeat() == 0 && depth.reader_heartbeat() == 0,
        "depth: both heartbeats are cleared when the consumer goes");

    // [ofxr] cockpit_depth off: the depth block is not even opened.
    {
        xrfg::CockpitMaskConsumer consumer;
        require_hresult(consumer.initialize(gpu.device.Get(), {}, test_options(suffix)), "consumer initialize");
        const std::uint64_t seq = producer.commit(6800, 255);
        depth.commit(producer);
        auto frame = consumer.acquire(6800);
        require(frame != nullptr && !frame->depth, "depth off: the mask alone");
        require(consumer.stats().depth_last == xrfg::CockpitDepthLookup::off && depth.reader_heartbeat() == 0,
            "depth off: no depth heartbeat");
        producer.signal(seq);
        gpu.wait(frame->ready_fence.Get(), frame->ready_value);
    }
    std::cout << "cockpit depth: pairing (slot, seq, generation, fence), late commits, idle, both heartbeats\n";
}

// DCS Control (0035): with [ofxr] cockpit_depth but no depth block (the
// export off), masks come as before.
void test_depth_without_block(Gpu& gpu) {
    const std::wstring suffix = test_suffix(L"nodepth");
    FakeProducer producer(gpu, suffix);
    auto options = test_options(suffix);
    options.cockpit_depth = true;
    xrfg::CockpitMaskConsumer consumer;
    require_hresult(consumer.initialize(gpu.device.Get(), {}, options), "consumer initialize");
    const std::uint64_t seq = producer.commit(7000, 255);
    producer.signal(seq);
    auto frame = consumer.acquire(7000);
    require(frame != nullptr && !frame->depth && consumer.stats().depth_last == xrfg::CockpitDepthLookup::no_block,
        "no depth block: the mask alone");
    gpu.wait(frame->ready_fence.Get(), frame->ready_value);
    require(gpu.readback(frame->texture.Get()) == producer.last_pattern_, "no depth block: the mask copy");
    std::cout << "cockpit depth: no depth block, masks as before\n";
}

// DCS Control (0036): a frame's MVs come with its mask when the motion block
// committed them in the mask's slot (same seq and generation; one fence: the
// copy waits once and holds all), proven (jitter_free or includes_jitter, and
// sky_is_infinity), not reset and not late; per eye only where the view is
// valid and its jitter known. Anything else is the frame without MVs, its
// mask as before, counted by reason. The heartbeat is stored in the motion
// block as well, and cleared at the end; without [ofxr] dcs_motion the block
// is not even opened.
void test_motion_pairing_and_heartbeats(Gpu& gpu) {
    const std::wstring suffix = test_suffix(L"motion");
    FakeProducer producer(gpu, suffix);
    FakeMotionProducer motion(gpu, suffix, producer);
    auto options = test_options(suffix);
    options.dcs_motion = true;
    {
        xrfg::CockpitMaskConsumer consumer;
        std::vector<std::int64_t> logged;
        require_hresult(consumer.initialize(gpu.device.Get(),
                            [&logged](std::int64_t code, std::uint64_t, std::uint64_t, std::uint64_t) {
                                logged.push_back(code);
                            },
                            options),
            "consumer initialize");
        std::uint64_t seq = producer.commit(8000, 255);
        motion.commit(producer, 7990);
        auto frame = consumer.acquire(8000);
        require(frame != nullptr && frame->motion && frame->motion_texture != nullptr && frame->motion_class &&
                frame->motion_class_texture != nullptr,
            std::string("motion: a paired frame carries its MVs and classes, last ") +
                std::to_string(static_cast<int>(consumer.stats().motion_last)));
        require(consumer.stats().motion_last == xrfg::CockpitMotionLookup::paired && consumer.stats().motion_paired == 1,
            "motion: reported paired");
        require(frame->motion_previous_display_time == 7990, "motion: the frame the MVs point at (prevDisplayTime)");
        require(producer.reader_heartbeat() != 0 && motion.reader_heartbeat() != 0,
            "motion: the mask's and the motion block's heartbeats are stored");
        const xrfg::D3D12DcsMotionView& right = frame->motion_views[1];
        require(frame->motion_views[0].valid && right.valid && right.x == kMotionViewWidth && right.y == 0 &&
                right.width == kMotionViewWidth && right.height == kMotionAtlasHeight && right.fov_tan[2] == 0.8F,
            "motion: both eyes' rects (the MV grid's own) and tangents");
        require(right.offset_px[0] == 0.0F && right.offset_px[1] == 0.0F,
            "motion: DCS's jitter-free MVs are the true motion as they are");
        // One fence: the copy waits for the mask's seq, then holds all.
        Sleep(50);
        require(frame->ready_fence->GetCompletedValue() < frame->ready_value,
            "motion: the copy waits for the shared fence");
        producer.signal(seq);
        gpu.wait(frame->ready_fence.Get(), frame->ready_value);
        require(gpu.readback_rows(frame->motion_texture.Get(), kMotionAtlasWidth * 4U, kMotionAtlasHeight) ==
                motion.pattern_,
            "motion: the MV copy holds the slot");
        require(gpu.readback_rows(frame->motion_class_texture.Get(), kMotionAtlasWidth, kMotionAtlasHeight) ==
                motion.classes_pattern_,
            "motion: the class copy holds the slot");
        require(gpu.readback(frame->texture.Get()) == producer.last_pattern_, "motion: the mask copy is unchanged");
        gpu.wait(producer.release_fence_.Get(), seq);
        frame.reset();

        // The cases without MVs: the mask alone, counted by reason.
        const auto expect_none = [&](std::int64_t time, std::int64_t previous, std::uint32_t flags,
                                     std::uint32_t view_mask, xrfg::CockpitMotionLookup reason, const char* what,
                                     const std::function<void()>& tamper) {
            const std::uint64_t value = producer.commit(time, 255);
            motion.commit(producer, previous, flags, view_mask);
            tamper();
            auto none = consumer.acquire(time);
            require(none != nullptr && !none->motion, std::string("motion: ") + what + " gives the mask alone");
            require(consumer.stats().motion_last == reason, std::string("motion: ") + what + " is not reported");
            producer.signal(value);
            gpu.wait(none->ready_fence.Get(), none->ready_value);
        };
        const auto nothing = [] {};
        const std::uint32_t proven = FakeMotionProducer::kProven;
        expect_none(8100, 8000, proven | cmv::slot_flags::reset, 3U, xrfg::CockpitMotionLookup::reset, "a reset",
            nothing);
        expect_none(8200, 8100, proven | cmv::slot_flags::late_commit, 3U, xrfg::CockpitMotionLookup::late_commit,
            "a late commit", nothing);
        expect_none(8300, 8200, proven & ~cmv::slot_flags::jitter_free, 3U, xrfg::CockpitMotionLookup::unproven,
            "neither jitter flag (flags clear)", nothing);
        expect_none(8400, 8300, proven & ~cmv::slot_flags::sky_is_infinity, 3U, xrfg::CockpitMotionLookup::unproven,
            "no sky_is_infinity", nothing);
        expect_none(8500, 0, proven, 3U, xrfg::CockpitMotionLookup::reset, "no previous frame", nothing);
        expect_none(8600, 8500, proven, 0U, xrfg::CockpitMotionLookup::no_view, "no valid view", nothing);
        expect_none(8700, 8600, proven, 3U, xrfg::CockpitMotionLookup::no_view, "jitter unknown in both eyes", [&] {
            for (auto& view : motion.header_.slot[motion.header_.newestSlot].view) {
                view.jitterPrevPx[0] = std::numeric_limits<float>::quiet_NaN();
            }
            motion.publish();
        });
        expect_none(8800, 8700, proven, 3U, xrfg::CockpitMotionLookup::unpaired, "another seq", [&] {
            motion.header_.slot[motion.header_.newestSlot].seq += 7;
            motion.publish();
        });
        expect_none(8900, 8800, proven, 3U, xrfg::CockpitMotionLookup::fence_mismatch, "another fence", [&] {
            motion.header_.fenceHandle += 4;
            motion.publish();
            motion.header_.fenceHandle -= 4;
        });
        expect_none(9000, 8900, proven, 3U, xrfg::CockpitMotionLookup::generation_mismatch, "another generation", [&] {
            motion.header_.generation += 1;
            motion.publish();
            motion.header_.generation -= 1;
        });
        // F10: DCS draws no MVs, so the mask slot has no motion slot.
        {
            motion.publish(); // the header goes on (its generation as the mask's)
            const std::uint64_t value = producer.commit(9100, 255);
            auto none = consumer.acquire(9100);
            require(none != nullptr && !none->motion &&
                    consumer.stats().motion_last == xrfg::CockpitMotionLookup::unpaired,
                "motion: a frame without a motion slot (F10) gives the mask alone");
            producer.signal(value);
            gpu.wait(none->ready_fence.Get(), none->ready_value);
        }

        // Partial: one eye's MVs; the other eye's jitter unknown.
        seq = producer.commit(9200, 255);
        motion.commit(producer, 9100, FakeMotionProducer::kProven | cmv::slot_flags::partial, 1U);
        auto left = consumer.acquire(9200);
        require(left != nullptr && left->motion && left->motion_views[0].valid && !left->motion_views[1].valid,
            "motion: a partial slot gives the valid eye's MVs alone");
        producer.signal(seq);
        gpu.wait(left->ready_fence.Get(), left->ready_value);
        left.reset();
        seq = producer.commit(9300, 255);
        motion.commit(producer, 9200);
        motion.header_.slot[motion.header_.newestSlot].view[1].jitterCurPx[1] =
            std::numeric_limits<float>::quiet_NaN();
        motion.publish();
        auto one = consumer.acquire(9300);
        require(one != nullptr && one->motion && one->motion_views[0].valid && !one->motion_views[1].valid,
            "motion: an eye with its jitter unknown is not used");
        producer.signal(seq);
        gpu.wait(one->ready_fence.Get(), one->ready_value);
        one.reset();
        // includes_jitter instead of jitter_free: the true motion is
        // mv - (jitterPrev - jitterCur).
        seq = producer.commit(9400, 255);
        motion.commit(producer, 9300,
            (FakeMotionProducer::kProven & ~cmv::slot_flags::jitter_free) | cmv::slot_flags::includes_jitter);
        auto jittered = consumer.acquire(9400);
        require(jittered != nullptr && jittered->motion &&
                std::abs(jittered->motion_views[0].offset_px[0] - 0.35F) < 1.0e-6F &&
                std::abs(jittered->motion_views[0].offset_px[1] + 0.575F) < 1.0e-6F,
            "motion: with includes_jitter the jitter delta is taken off");
        producer.signal(seq);
        gpu.wait(jittered->ready_fence.Get(), jittered->ready_value);
        jittered.reset();
        const auto stats = consumer.stats();
        require(stats.motion_paired == 4 && stats.motion_resets == 2 && stats.motion_late == 1 &&
                stats.motion_unproven == 2 && stats.motion_no_view == 2 && stats.motion_unpaired == 2 &&
                stats.motion_partial == 2 && stats.motion_other == 2 && stats.motion_generations_opened == 1,
            "motion: the frames counted by reason");
        require(std::find(logged.begin(), logged.end(), 13) != logged.end(), "motion: the textures opened (result=13)");
    }
    require(producer.reader_heartbeat() == 0 && motion.reader_heartbeat() == 0,
        "motion: both heartbeats are cleared when the consumer goes");

    // [ofxr] dcs_motion off: the motion block is not even opened.
    {
        xrfg::CockpitMaskConsumer consumer;
        require_hresult(consumer.initialize(gpu.device.Get(), {}, test_options(suffix)), "consumer initialize");
        const std::uint64_t seq = producer.commit(9500, 255);
        motion.commit(producer, 9400);
        auto frame = consumer.acquire(9500);
        require(frame != nullptr && !frame->motion, "motion off: the mask alone");
        require(consumer.stats().motion_last == xrfg::CockpitMotionLookup::off && motion.reader_heartbeat() == 0,
            "motion off: no motion heartbeat");
        producer.signal(seq);
        gpu.wait(frame->ready_fence.Get(), frame->ready_value);
    }
    // With it but no motion block (the export off): masks as before.
    {
        const std::wstring lone = test_suffix(L"nomotion");
        FakeProducer alone(gpu, lone);
        auto lone_options = test_options(lone);
        lone_options.dcs_motion = true;
        xrfg::CockpitMaskConsumer consumer;
        require_hresult(consumer.initialize(gpu.device.Get(), {}, lone_options), "consumer initialize");
        const std::uint64_t seq = alone.commit(9600, 255);
        alone.signal(seq);
        auto frame = consumer.acquire(9600);
        require(frame != nullptr && !frame->motion &&
                consumer.stats().motion_last == xrfg::CockpitMotionLookup::no_block,
            "no motion block: the mask alone");
        gpu.wait(frame->ready_fence.Get(), frame->ready_value);
        require(gpu.readback(frame->texture.Get()) == alone.last_pattern_, "no motion block: the mask copy");
    }
    std::cout << "dcs motion: pairing (slot, seq, generation, fence), copies, jitter flags, reset, late, unproven, "
                 "partial, NaN jitter, F10, heartbeats, [ofxr] dcs_motion\n";
}

// DCS Control (0128): [ofxr] dcs_motion_focus against a revision 4 producer
// (focus views 2 / 3, the depth plane): taken only with the key, with the
// focus view's jitter proven, from a producer that publishes them; the depth
// plane copied with the MVs under the one wait; a plane shared after the
// generation was opened opens that generation again once, and only once.
void test_motion_focus_revision4(Gpu& gpu) {
    const std::wstring suffix = test_suffix(L"motionfocus");
    FakeProducer producer(gpu, suffix);
    FakeMotionProducer motion(gpu, suffix, producer);
    motion.make_depth_planes();
    const std::uint32_t proven_view = cmv::view_flags::jitter_proven | cmv::view_flags::depth_plane;
    std::int64_t time = 20000;
    const auto acquire = [&](xrfg::CockpitMaskConsumer& consumer, std::uint32_t view_flags, bool depth,
                             std::uint32_t revision = 4U) {
        const std::uint64_t seq = producer.commit(time, 255);
        motion.commit(producer, time - 10);
        motion.commit_focus(view_flags, depth, revision);
        auto frame = consumer.acquire(time);
        time += 100;
        producer.signal(seq);
        require(frame != nullptr, "motion focus: a frame");
        gpu.wait(frame->ready_fence.Get(), frame->ready_value);
        return frame;
    };
    // The key off: a revision 4 producer's focus views and plane are left out.
    {
        auto options = test_options(suffix);
        options.dcs_motion = true;
        xrfg::CockpitMaskConsumer consumer;
        require_hresult(consumer.initialize(gpu.device.Get(), {}, options), "consumer initialize");
        auto frame = acquire(consumer, proven_view, true);
        require(frame->motion && frame->motion_views[0].valid && !frame->motion_focus_views[0].valid &&
                !frame->motion_focus_views[1].valid && !frame->motion_depth,
            "motion focus off: the periphery's MVs alone, as before");
        require(consumer.stats().motion_focus_paired == 0 && consumer.stats().motion_depth_paired == 0,
            "motion focus off: nothing counted");
    }
    auto options = test_options(suffix);
    options.dcs_motion = true;
    options.dcs_motion_focus = true;
    {
        xrfg::CockpitMaskConsumer consumer;
        require_hresult(consumer.initialize(gpu.device.Get(), {}, options), "consumer initialize");
        // Focus views with their jitter proven and the depth plane.
        auto frame = acquire(consumer, proven_view, true);
        const xrfg::D3D12DcsMotionView& right = frame->motion_focus_views[1];
        require(frame->motion && frame->motion_focus_views[0].valid && right.valid && right.x == 0 &&
                right.y == kMotionAtlasHeight / 2U && right.width == kMotionAtlasWidth &&
                right.height == kMotionAtlasHeight / 2U && right.depth && frame->motion_depth &&
                frame->motion_depth_texture != nullptr,
            "motion focus: both focus views (their rects) and the depth plane");
        require(gpu.readback_rows(frame->motion_depth_texture.Get(), kMotionAtlasWidth * 2U, kMotionAtlasHeight) ==
                motion.depth_pattern_,
            "motion focus: the depth copy holds the slot's plane");
        require(gpu.readback_rows(frame->motion_texture.Get(), kMotionAtlasWidth * 4U, kMotionAtlasHeight) ==
                motion.pattern_,
            "motion focus: the MV copy holds the slot");
        frame.reset();
        // Jitter not proven on the focus views: the periphery's MVs alone.
        frame = acquire(consumer, cmv::view_flags::depth_plane, true);
        require(frame->motion && frame->motion_views[0].valid && !frame->motion_focus_views[0].valid &&
                !frame->motion_depth && consumer.stats().motion_focus_refused >= 1,
            "motion focus: unproven focus jitter refused");
        frame.reset();
        // Focus views without the plane in this slot.
        frame = acquire(consumer, cmv::view_flags::jitter_proven, true);
        require(frame->motion_focus_views[0].valid && !frame->motion_focus_views[0].depth && !frame->motion_depth,
            "motion focus: a view without depth_plane has no depth");
        frame.reset();
        // An older producer (revision 3 with the flag set: view_record says none).
        frame = acquire(consumer, proven_view, true, 3U);
        require(frame->motion && !frame->motion_focus_views[0].valid && !frame->motion_depth,
            "motion focus: a revision 3 producer gives the periphery alone");
        frame.reset();
        // The producer's focus views off (flag clear, held set kept).
        {
            const std::uint64_t seq = producer.commit(time, 255);
            motion.commit(producer, time - 10);
            motion.header_.flags &= ~(cmv::header_flags::focus_views | cmv::header_flags::depth_plane);
            motion.header_.revision = 4U;
            motion.publish();
            frame = consumer.acquire(time);
            time += 100;
            producer.signal(seq);
            require(frame != nullptr && frame->motion && !frame->motion_focus_views[0].valid && !frame->motion_depth,
                "motion focus: the producer's option off gives the periphery alone");
            gpu.wait(frame->ready_fence.Get(), frame->ready_value);
            frame.reset();
        }
        require(consumer.stats().motion_generations_opened == 1,
            "motion focus: one generation opened through every case");
    }
    // A plane shared only after the generation was opened: opened again once.
    {
        motion.header_.flags &= ~cmv::header_flags::depth_plane;
        motion.header_.depthFormat = 0;
        std::fill(std::begin(motion.header_.depthTextureHandle), std::end(motion.header_.depthTextureHandle), 0ULL);
        xrfg::CockpitMaskConsumer consumer;
        require_hresult(consumer.initialize(gpu.device.Get(), {}, options), "consumer initialize");
        auto frame = acquire(consumer, cmv::view_flags::jitter_proven, false);
        require(frame->motion_focus_views[0].valid && !frame->motion_depth &&
                consumer.stats().motion_generations_opened == 1,
            "motion focus: the focus views without a plane");
        frame.reset();
        for (int pass = 0; pass < 3; ++pass) {
            frame = acquire(consumer, proven_view, true);
            require(frame->motion_depth && frame->motion_focus_views[1].depth,
                "motion focus: the plane once shared");
            frame.reset();
        }
        require(consumer.stats().motion_generations_opened == 2,
            "motion focus: a plane shared later opens the generation once more, and only once");
    }
    std::cout << "dcs motion focus: revision 4 focus views and depth plane, key off, unproven jitter, no plane, "
                 "revision 3, producer option off, late plane\n";
}

// DCS Control (0034): the cockpit's parallax between two real frames
// (xrfg::cockpit_parallax_pixels) and the focus edge's move
// (xrfg::focus_edge_motion_pixels).
void test_parallax_and_focus_math() {
    const auto within = [](float a, float b, float tolerance) { return std::abs(a - b) <= tolerance; };
    xrfg::Pose previous{};
    xrfg::Pose current{};
    // Tangents -1..1 over 1000 px: 500 px per unit of tangent.
    const std::array<float, 4> square{-1.0F, 1.0F, 1.0F, -1.0F};
    require(xrfg::cockpit_parallax_pixels(previous, current, square, 1000.0F, 1000.0F) == 0.0F,
        "parallax: none for a still head");
    current.position.x = 0.003F;
    require(within(xrfg::cockpit_parallax_pixels(previous, current, square, 1000.0F, 1000.0F),
                0.003F * 500.0F / 0.6F, 1.0e-3F),
        "parallax: 3 mm across the view axis at 0.6 m");
    current.position = {0.0F, -0.002F, 0.0F};
    require(within(xrfg::cockpit_parallax_pixels(previous, current, square, 1000.0F, 1000.0F),
                0.002F * 500.0F / 0.6F, 1.0e-3F),
        "parallax: vertical as well");
    // 0.1 mm: under the 0.5 px the rule allows.
    current.position = {0.0001F, 0.0F, 0.0F};
    require(xrfg::cockpit_parallax_pixels(previous, current, square, 1000.0F, 1000.0F) <
            xrfg::kCockpitParallaxLimitPixels,
        "parallax: a tenth of a millimetre is under the limit");
    // Along the axis: the widest tangent's corner moves the most.
    current.position = {0.0F, 0.0F, -0.003F};
    require(within(xrfg::cockpit_parallax_pixels(previous, current, square, 1000.0F, 1000.0F),
                0.003F * std::sqrt(2.0F) * 500.0F / 0.6F, 1.0e-2F),
        "parallax: along the view axis, at the widest corner");
    // In the current view's own frame: turned 90 degrees about y, a move
    // along tracking x is along its axis.
    const float half = std::sqrt(0.5F);
    current.orientation = {0.0F, half, 0.0F, half};
    current.position = {0.003F, 0.0F, 0.0F};
    require(within(xrfg::cockpit_parallax_pixels(previous, current, square, 1000.0F, 1000.0F),
                0.003F * std::sqrt(2.0F) * 500.0F / 0.6F, 1.0e-2F),
        "parallax: the translation is taken in the current view's frame");
    // R68's neck pivot: 100 deg/s with the eyes 9 cm from the yaw axis is
    // 0.157 m/s, 3.49 mm a pair in 2X at 90 Hz; at 46 px/deg (2636 px per
    // unit of tangent at the centre) that is 15.3 px at 0.6 m.
    current = {};
    current.position.x = 0.157F * 0.0222F;
    require(within(xrfg::cockpit_parallax_pixels(previous, current, square, 5272.0F, 5272.0F), 15.3F, 0.2F),
        "parallax: R68's 15 px for a 100 deg/s turn");
    require(xrfg::cockpit_parallax_pixels(previous, current, {1.0F, -1.0F, 1.0F, -1.0F}, 1000.0F, 1000.0F) == 0.0F,
        "parallax: an unusable view gives none");

    const std::array<float, 4> identity{0.0F, 0.0F, 0.0F, 1.0F};
    const std::array<float, 4> inset{-0.3F, 0.3F, 0.3F, -0.3F};
    require(xrfg::focus_edge_motion_pixels(inset, inset, identity, square, 1000.0F, 1000.0F) == 0.0F,
        "focus: an inset that stayed has not moved");
    const std::array<float, 4> moved{-0.29F, 0.31F, 0.3F, -0.3F};
    require(within(xrfg::focus_edge_motion_pixels(inset, moved, identity, square, 1000.0F, 1000.0F), 5.0F, 1.0e-2F),
        "focus: the gaze moved the inset by 0.01 (5 px)");
    // The head turned 1 degree with the gaze still: the same inset in each
    // frame's own tangents, moved on the pre-warped pair.
    const float angle = 0.5F * 3.14159265F / 180.0F;
    const std::array<float, 4> turned{0.0F, std::sin(angle), 0.0F, std::cos(angle)};
    require(xrfg::focus_edge_motion_pixels(inset, inset, turned, square, 1000.0F, 1000.0F) >
            xrfg::kFocusEdgeMovedPixels,
        "focus: a head turn moves the inset on the pre-warped pair");
    std::cout << "cockpit mask: the parallax and focus edge figures\n";
}

// `[ofxr] cockpit_mask`: 1 on, missing or anything else off; and
// `nvidia_occlusion_aware` takes 1.
// DCS Control (0057): its 2 and 3 read as 0, parallel_eye_synthesis's 2 as
// 0, and the removed keys (fast_composition, content_time_fraction,
// slot_content_time) in an old ini change nothing.
void test_ini() {
    const auto directory = std::filesystem::temp_directory_path() /
        (L"ofxr-cockpit-mask-" + std::to_wstring(GetCurrentProcessId()));
    std::filesystem::create_directories(directory);
    const auto write = [&](const char* text) {
        std::ofstream(directory / L"ofxr_bridge.ini", std::ios::trunc) << text;
    };
    write("[ofxr]\nbackend=nvidia\n");
    const bool missing = xrfg::implicit_layer::read_cockpit_mask(directory);
    // Foveated layers: [ofxr] foveated_periphery_flow_scale, 50, 75 or 100;
    // anything else, and a missing key, is 0 (the session's scale).
    const std::uint32_t periphery_scale_missing =
        xrfg::implicit_layer::read_foveated_periphery_flow_scale(directory);
    write("[ofxr]\nfoveated_periphery_flow_scale=100\n");
    const std::uint32_t periphery_scale_full =
        xrfg::implicit_layer::read_foveated_periphery_flow_scale(directory);
    write("[ofxr]\nfoveated_periphery_flow_scale=75\n");
    const std::uint32_t periphery_scale_three_quarter =
        xrfg::implicit_layer::read_foveated_periphery_flow_scale(directory);
    write("[ofxr]\nfoveated_periphery_flow_scale=60\n");
    const std::uint32_t periphery_scale_other =
        xrfg::implicit_layer::read_foveated_periphery_flow_scale(directory);
    require(periphery_scale_missing == 0 && periphery_scale_full == 100 &&
            periphery_scale_three_quarter == 75 && periphery_scale_other == 0,
        "ini: foveated_periphery_flow_scale is 50, 75 or 100, otherwise the session's");
    // Foveated layers: [ofxr] foveated_uncovered_alpha, a ramp width in
    // pixels: 0 when missing or negative, at most 64.
    const std::uint32_t uncovered_missing = xrfg::implicit_layer::read_foveated_uncovered_alpha(directory);
    write("[ofxr]\nfoveated_uncovered_alpha=16\n");
    const std::uint32_t uncovered_set = xrfg::implicit_layer::read_foveated_uncovered_alpha(directory);
    write("[ofxr]\nfoveated_uncovered_alpha=500\n");
    const std::uint32_t uncovered_large = xrfg::implicit_layer::read_foveated_uncovered_alpha(directory);
    write("[ofxr]\nfoveated_uncovered_alpha=-3\n");
    const std::uint32_t uncovered_negative = xrfg::implicit_layer::read_foveated_uncovered_alpha(directory);
    require(uncovered_missing == 0 && uncovered_set == 16 && uncovered_large == 64 && uncovered_negative == 0,
        "ini: foveated_uncovered_alpha is a width of 0..64 pixels, 0 when missing");
    write("[ofxr]\nbackend=nvidia\n");
    // DCS Control (0034): and [ofxr] lazy_synthetic_slot, on unless 0.
    const bool lazy_missing = xrfg::implicit_layer::read_lazy_synthetic_slot(directory);
    // DCS Control (0035): and [ofxr] cockpit_depth, off unless 1.
    const bool depth_missing = xrfg::implicit_layer::read_cockpit_depth(directory);
    write("[ofxr]\ncockpit_depth=1\n");
    const bool depth_on = xrfg::implicit_layer::read_cockpit_depth(directory);
    write("[ofxr]\ncockpit_depth=0\n");
    const bool depth_off = xrfg::implicit_layer::read_cockpit_depth(directory);
    // DCS Control (0036): and [ofxr] dcs_motion, off unless 1.
    const bool motion_missing = xrfg::implicit_layer::read_dcs_motion(directory);
    write("[ofxr]\ndcs_motion=1\n");
    const bool motion_on = xrfg::implicit_layer::read_dcs_motion(directory);
    write("[ofxr]\ndcs_motion=0\n");
    const bool motion_off = xrfg::implicit_layer::read_dcs_motion(directory);
    // DCS Control (0049): and [ofxr] hud_symbology, off unless 1.
    const bool hud_missing = xrfg::implicit_layer::read_hud_symbology(directory);
    write("[ofxr]\nhud_symbology=1\n");
    const bool hud_on = xrfg::implicit_layer::read_hud_symbology(directory);
    write("[ofxr]\nhud_symbology=0\n");
    const bool hud_off = xrfg::implicit_layer::read_hud_symbology(directory);
    require(!hud_missing && hud_on && !hud_off && !xrfg::implicit_layer::read_hud_symbology({}),
        "ini: hud_symbology is 1 on, off otherwise");
    // DCS Control (0082): and [ofxr] cursor_follow_mouse, off unless 1 (a
    // key of a detection not yet flown: an ini without it keeps the search
    // that takes the best score).
    write("[ofxr]\nsmooth_cursor=1\n");
    const bool follow_missing = xrfg::implicit_layer::read_cursor_follow_mouse(directory);
    write("[ofxr]\ncursor_follow_mouse=1\n");
    const bool follow_on = xrfg::implicit_layer::read_cursor_follow_mouse(directory);
    write("[ofxr]\ncursor_follow_mouse=0\n");
    const bool follow_off = xrfg::implicit_layer::read_cursor_follow_mouse(directory);
    require(!follow_missing && follow_on && !follow_off &&
            !xrfg::implicit_layer::read_cursor_follow_mouse({}),
        "ini: cursor_follow_mouse is 1 on, off otherwise");
    // DCS Control (0038): and [ofxr] parallel_eye_synthesis, 0 unless 1.
    const std::uint32_t parallel_missing = xrfg::implicit_layer::read_parallel_eye_synthesis(directory);
    write("[ofxr]\nparallel_eye_synthesis=1\n");
    const std::uint32_t parallel_on = xrfg::implicit_layer::read_parallel_eye_synthesis(directory);
    write("[ofxr]\nparallel_eye_synthesis=2\n");
    const std::uint32_t parallel_chained = xrfg::implicit_layer::read_parallel_eye_synthesis(directory);
    write("[ofxr]\nparallel_eye_synthesis=3\n");
    const std::uint32_t parallel_bad = xrfg::implicit_layer::read_parallel_eye_synthesis(directory);
    write("[ofxr]\nparallel_eye_synthesis=0\n");
    const std::uint32_t parallel_off = xrfg::implicit_layer::read_parallel_eye_synthesis(directory);
    // DCS Control (0057): an old ini with the removed keys on.
    write("[ofxr]\ncockpit_mask=1\nnvidia_occlusion_aware=1\nfast_composition=1\ncontent_time_fraction=1\n"
          "slot_content_time=1\n");
    const bool on = xrfg::implicit_layer::read_cockpit_mask(directory);
    const auto level = xrfg::implicit_layer::read_nvidia_occlusion_aware(directory);
    write("[ofxr]\nnvidia_occlusion_aware=2\n");
    const auto level_two = xrfg::implicit_layer::read_nvidia_occlusion_aware(directory);
    write("[ofxr]\nnvidia_occlusion_aware=3\n");
    const auto level_three = xrfg::implicit_layer::read_nvidia_occlusion_aware(directory);
    write("[ofxr]\ncockpit_mask=0\nnvidia_occlusion_aware=4\nfast_composition=0\nlazy_synthetic_slot=0\n");
    const bool off = xrfg::implicit_layer::read_cockpit_mask(directory);
    const auto out_of_range = xrfg::implicit_layer::read_nvidia_occlusion_aware(directory);
    const bool lazy_off = xrfg::implicit_layer::read_lazy_synthetic_slot(directory);
    require(lazy_missing && !lazy_off, "ini: lazy_synthetic_slot is on unless 0");
    // DCS Control (0034): [ofxr] cockpit_parallax_limit, 0.5 px unless a
    // usable number is given (0: the gate off).
    const float limit_missing = xrfg::implicit_layer::read_cockpit_parallax_limit(directory);
    write("[ofxr]\ncockpit_parallax_limit=2.5\n");
    const float limit_set = xrfg::implicit_layer::read_cockpit_parallax_limit(directory);
    write("[ofxr]\ncockpit_parallax_limit=0\n");
    const float limit_off = xrfg::implicit_layer::read_cockpit_parallax_limit(directory);
    write("[ofxr]\ncockpit_parallax_limit=fast\n");
    const float limit_bad = xrfg::implicit_layer::read_cockpit_parallax_limit(directory);
    write("[ofxr]\ncockpit_parallax_limit=-1\n");
    const float limit_negative = xrfg::implicit_layer::read_cockpit_parallax_limit(directory);
    require(limit_missing == 0.5F && limit_set == 2.5F && limit_off == 0.0F && limit_bad == 0.5F &&
            limit_negative == 0.5F && xrfg::implicit_layer::read_cockpit_parallax_limit({}) == 0.5F,
        "ini: cockpit_parallax_limit");
    std::error_code ignored;
    std::filesystem::remove_all(directory, ignored);
    require(!missing && on && !off && !xrfg::implicit_layer::read_cockpit_mask({}),
        "ini: cockpit_mask is 1 on, off otherwise");
    require(level == 1 && level_two == 0 && level_three == 0 && out_of_range == 0,
        "ini: nvidia_occlusion_aware takes 1, 2 and 3 read as 0"); // DCS Control (0057)
    require(!depth_missing && depth_on && !depth_off && !xrfg::implicit_layer::read_cockpit_depth({}),
        "ini: cockpit_depth is 1 on, off otherwise"); // DCS Control (0035)
    require(!motion_missing && motion_on && !motion_off && !xrfg::implicit_layer::read_dcs_motion({}),
        "ini: dcs_motion is 1 on, off otherwise"); // DCS Control (0036)
    require(parallel_missing == 0 && parallel_on == 1 && parallel_chained == 0 && parallel_bad == 0 &&
            parallel_off == 0 && xrfg::implicit_layer::read_parallel_eye_synthesis({}) == 0,
        "ini: parallel_eye_synthesis is 1, 0 otherwise"); // DCS Control (0057): 2 is gone
    std::cout << "cockpit mask: [ofxr] cockpit_mask and nvidia_occlusion_aware=1 read\n";
}

// HUD fix: what the frame generation log is told of it (hud_fix_report.hpp).
void test_hud_fix_records() {
    using Record = std::array<std::uint64_t, 4>;
    std::vector<Record> told;
    xrfg::HudFixReport report;
    xrfg::HudFixTeller teller;
    const auto tell = [&](int state, std::uint64_t now) {
        told.clear();
        teller.tell(report, state, now, [&told](std::int64_t result, std::uint64_t a, std::uint64_t b, std::uint64_t c) {
            told.push_back({static_cast<std::uint64_t>(result), a, b, c});
        });
        return told;
    };
    using Records = std::vector<Record>;
    constexpr std::uint64_t size = (320ULL << 32U) | 320ULL; // 100 tiles
    const auto draw = [&report](std::uint32_t bits, std::uint32_t tiles) {
        report.pairs.fetch_add(1);
        report.images.fetch_add(2);
        report.looked(320, 320, bits, tiles);
    };
    require(tell(1, 0).empty(), "hud fix records: nothing without frame generation");
    report.told(true, true, false);
    require(tell(-1, 0).empty(), "hud fix records: nothing before the ini is read");
    require(tell(0, 0) == Records{{1280, 3, 0, 0}}, "hud fix records: the session's start");
    require(tell(0, 100000).empty(), "hud fix records: nothing while it is off");
    require(tell(1, 100000).empty(), "hud fix records: on, nothing drawn yet");
    draw(1, 10);
    require(tell(1, 100250) == Records{{1281, 2, 1, 0}}, "hud fix records: the first images");
    draw(0, 0);
    require(tell(1, 105000).empty(), "hud fix records: not before five seconds");
    require(tell(1, 105250) == Records{{1282, 4, 2, 0}, {1283, size, 2, 500ULL | (500ULL << 16U) | (50ULL << 48U)}},
        "hud fix records: what it did");
    draw(2, 100);
    require(tell(1, 135000).empty(), "hud fix records: then every half minute");
    require(tell(0, 135100) == Records{{1282, 2, 1, 0}, {1283, size, 1, 1000ULL | (1000ULL << 32U) | (1000ULL << 48U)}},
        "hud fix records: and when it is turned off");
    require(tell(0, 200000).empty(), "hud fix records: nothing new, nothing told");
    // Another session, another watcher too: not the images of the one before.
    draw(1, 10);
    report.told(true, false, true);
    teller = {};
    require(tell(1, 300000) == Records{{1280, 5, 1, 0}}, "hud fix records: another session's start");
    require(tell(1, 300250).empty(), "hud fix records: the images of the session before are not its own");
    draw(1, 10);
    require(tell(1, 300500) == Records{{1281, 2, 1, 0}}, "hud fix records: its own first images");
}

// DCS Control (0066): the [ofxr] section in one read (the live watcher's)
// gives what the per-key readers give for the same file, ANSI or UTF-16 with
// a BOM (DCS Control's), comments and spacing included; a missing file or
// section gives nothing to take in; start-only keys come back as their text.
void test_live_ini_section() {
    using xrfg::implicit_layer::ConfiguredNvidiaInputScale;
    using xrfg::implicit_layer::ConfiguredNvidiaPerformancePreset;
    const auto directory = std::filesystem::temp_directory_path() /
        (L"ofxr-live-ini-" + std::to_wstring(GetCurrentProcessId()));
    std::filesystem::create_directories(directory);
    const auto path = directory / L"ofxr_bridge.ini";
    const auto write = [&](const char* text) { std::ofstream(path, std::ios::trunc) << text; };
    const auto write_utf16 = [&](const wchar_t* text) {
        std::ofstream stream(path, std::ios::binary | std::ios::trunc);
        stream.write("\xFF\xFE", 2);
        stream.write(reinterpret_cast<const char*>(text),
            static_cast<std::streamsize>(std::wcslen(text) * sizeof(wchar_t)));
    };
    const auto same_as_readers = [&](const char* what) {
        const auto section = xrfg::implicit_layer::read_ofxr_section(directory);
        const auto options = xrfg::implicit_layer::read_nvidia_options(directory);
        require(section.found, what);
        require(section.nvidia.preset == options.preset && section.nvidia.input_scale == options.input_scale &&
                section.nvidia.bidirectional == options.bidirectional &&
                section.occlusion_aware == xrfg::implicit_layer::read_nvidia_occlusion_aware(directory),
            what);
        return section;
    };
    std::error_code ignored;
    std::filesystem::remove(path, ignored);
    require(!xrfg::implicit_layer::read_ofxr_section(directory).found, "live ini: a missing file gives nothing");
    require(!xrfg::implicit_layer::read_ofxr_section({}).found, "live ini: no directory gives nothing");
    write("[overlay]\nposition=off\n");
    require(!xrfg::implicit_layer::read_ofxr_section(directory).found, "live ini: no [ofxr] section gives nothing");
    // DCS Control's layout: comments between the keys, one naming another value.
    write("[ofxr]\nenabled=1\n; nvidia_preset=slow nvidia_input_scale=100\nbackend=nvidia\nnvidia_preset=fast\n"
          "nvidia_input_scale=75\nnvidia_bidirectional=1\nnvidia_occlusion_aware=0\nhud_symbology=1\n"
          "[diagnostics]\nlogging_enabled=1\n");
    auto section = same_as_readers("live ini: as the readers (fast, 75, bidirectional)");
    require(section.nvidia.preset == ConfiguredNvidiaPerformancePreset::fast &&
            section.nvidia.input_scale == ConfiguredNvidiaInputScale::three_quarter && section.nvidia.bidirectional &&
            section.occlusion_aware == 0,
        "live ini: fast, 75, bidirectional, occlusion 0");
    require(section.start_only[0] == L"1" && section.start_only[1] == L"nvidia" && section.start_only[8] == L"1" &&
            section.start_only[2].empty(),
        "live ini: start-only keys as text, missing ones empty");
    // Spacing, case, an unusable scale (full, as the reader), occlusion 1.
    write("[OFXR]\n  NVIDIA_PRESET = Slow \nnvidia_input_scale = 60\nnvidia_bidirectional=0\nnvidia_occlusion_aware=1\n");
    section = same_as_readers("live ini: as the readers (spacing, 60)");
    require(section.nvidia.preset == ConfiguredNvidiaPerformancePreset::slow &&
            section.nvidia.input_scale == ConfiguredNvidiaInputScale::full && section.occlusion_aware == 1,
        "live ini: slow, an unusable scale is full, occlusion 1");
    // Missing keys: the readers' defaults (medium, 50, one-way, 0); occlusion 2 is 0.
    write("[ofxr]\nnvidia_occlusion_aware=2\nnvidia_input_scale=x\n");
    section = same_as_readers("live ini: as the readers (defaults)");
    require(section.nvidia.preset == ConfiguredNvidiaPerformancePreset::medium &&
            section.nvidia.input_scale == ConfiguredNvidiaInputScale::full && !section.nvidia.bidirectional &&
            section.occlusion_aware == 0,
        "live ini: defaults; a text scale reads 0 (full), occlusion 2 reads 0");
    write("[ofxr]\nenabled=1\n");
    section = same_as_readers("live ini: as the readers (no flow keys)");
    require(section.nvidia.input_scale == ConfiguredNvidiaInputScale::half, "live ini: a missing scale is 50");
    // UTF-16 LE with a BOM, as DCS Control writes it.
    write_utf16(L"[ofxr]\r\nbackend=fidelityfx\r\nnvidia_preset=medium\r\nnvidia_input_scale=50\r\n"
                L"nvidia_bidirectional=1\r\nnvidia_occlusion_aware=1\r\ncursor_templates=C:\\DCS W\u00e9rld\\bin\r\n");
    section = same_as_readers("live ini: as the readers (UTF-16)");
    require(section.nvidia.input_scale == ConfiguredNvidiaInputScale::half && section.nvidia.bidirectional &&
            section.occlusion_aware == 1 && section.start_only[1] == L"fidelityfx" &&
            section.start_only[13] == L"C:\\DCS W\u00e9rld\\bin",
        "live ini: UTF-16 values, a non-ASCII path kept");
    // DCS Control (0104): the quality keys, one bit each, as read_fg_quality reads them.
    write("[ofxr]\ndcs_motion_sky_occlusion=1\nnvidia_edge_choice=0\ndcs_motion_mask_band=1\nnot_a_known_key_test_only=1\n");
    section = same_as_readers("live ini: as the readers (quality keys)");
    // (0282: cockpit_head_mesh is on where the key is missing.)
    require(section.fg_quality == (xrfg::kFgQualitySkyOcclusion | xrfg::kFgQualityMaskBand | xrfg::kFgQualityHeadMesh) &&
            xrfg::implicit_layer::read_fg_quality(directory) == section.fg_quality,
        "live ini: the quality keys' bits");
    // DCS Control (0141): sharp_composition, a bit of the same set outside kFgQualityAll.
    write("[ofxr]\nsharp_composition=1\ndcs_motion_cover=1\n");
    section = same_as_readers("live ini: as the readers (sharp_composition)");
    require(section.fg_quality ==
                (xrfg::kFgQualitySharpComposition | xrfg::kFgQualityCover | xrfg::kFgQualityHeadMesh) &&
            xrfg::implicit_layer::read_fg_quality(directory) == section.fg_quality &&
            (xrfg::kFgQualitySharpComposition & xrfg::kFgQualityAll) == 0U,
        "live ini: sharp_composition's bit");
    // DCS Control (0260): flow_input_fill, likewise.
    write("[ofxr]\nflow_input_fill=1\n");
    section = same_as_readers("live ini: as the readers (flow_input_fill)");
    require(section.fg_quality == (xrfg::kFgQualityFlowInputFill | xrfg::kFgQualityHeadMesh) &&
            xrfg::implicit_layer::read_fg_quality(directory) == section.fg_quality &&
            (xrfg::kFgQualityFlowInputFill & xrfg::kFgQualityAll) == 0U,
        "live ini: flow_input_fill's bit");
    // DCS Control (0261): flow_input_srgb, likewise.
    write("[ofxr]\nflow_input_srgb=1\nflow_input_fill=0\n");
    section = same_as_readers("live ini: as the readers (flow_input_srgb)");
    require(section.fg_quality == (xrfg::kFgQualityFlowInputSrgb | xrfg::kFgQualityHeadMesh) &&
            xrfg::implicit_layer::read_fg_quality(directory) == section.fg_quality &&
            (xrfg::kFgQualityFlowInputSrgb & xrfg::kFgQualityAll) == 0U,
        "live ini: flow_input_srgb's bit");
    // HUD fix: hud_fix, likewise, the tenth.
    write("[ofxr]\nhud_fix=1\ndcs_motion_sky_occlusion=1\n");
    section = same_as_readers("live ini: as the readers (hud_fix)");
    require(section.fg_quality == (xrfg::kFgQualityHudFix | xrfg::kFgQualitySkyOcclusion | xrfg::kFgQualityHeadMesh) &&
            xrfg::implicit_layer::read_fg_quality(directory) == section.fg_quality &&
            (xrfg::kFgQualityHudFix & xrfg::kFgQualityAll) == 0U,
        "live ini: hud_fix's bit");
    // DCS Control (0282): cockpit_head_mesh, off only by 0.
    write("[ofxr]\ncockpit_head_mesh=0\n");
    section = same_as_readers("live ini: as the readers (cockpit_head_mesh)");
    require(section.fg_quality == 0U && xrfg::implicit_layer::read_fg_quality(directory) == 0U &&
            (xrfg::kFgQualityHeadMesh & xrfg::kFgQualityAll) == 0U,
        "live ini: cockpit_head_mesh=0");
    // DCS Control (0140): the 2X/3X keys the session polls, as their readers; a
    // file that cannot be read, an empty one or one without [ofxr] gives
    // found=false, which the poll skips instead of taking 2X, adaptive off.
    write("[ofxr]\ntriple_frame_gen=1\nadaptive_frame_gen=1\n");
    section = xrfg::implicit_layer::read_ofxr_section(directory);
    require(section.found && section.triple_frame_gen && section.adaptive_frame_gen &&
            section.triple_frame_gen == xrfg::implicit_layer::read_triple_frame_gen(directory) &&
            section.adaptive_frame_gen == xrfg::implicit_layer::read_adaptive_frame_gen(directory),
        "live ini: triple and adaptive on, as the readers");
    write("[ofxr]\ntriple_frame_gen=0\nenabled=1\n");
    section = xrfg::implicit_layer::read_ofxr_section(directory);
    require(section.found && !section.triple_frame_gen && !section.adaptive_frame_gen &&
            !xrfg::implicit_layer::read_adaptive_frame_gen(directory),
        "live ini: triple 0, adaptive missing is off");
    write("");
    require(!xrfg::implicit_layer::read_ofxr_section(directory).found, "live ini: an empty file gives nothing");
    {
        // Held without sharing, as a scanner or a replace can hold it: the
        // per-key readers fall back to 0 here, the section read to nothing.
        write("[ofxr]\ntriple_frame_gen=1\nadaptive_frame_gen=1\n");
        const HANDLE held = CreateFileW(path.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr);
        require(held != INVALID_HANDLE_VALUE, "live ini: the file can be held");
        const auto during = xrfg::implicit_layer::read_ofxr_section(directory);
        CloseHandle(held);
        require(!during.found && !during.triple_frame_gen && !during.adaptive_frame_gen,
            "live ini: a file that cannot be opened gives nothing to take");
    }
    // The parser alone: the first of a repeated key, quotes, '#' comments.
    static constexpr wchar_t buffer[] = L"nvidia_preset=fast\0nvidia_preset=slow\0# nvidia_input_scale=75\0"
                                        L"nvidia_input_scale=\"75\"\0backend='nvidia'\0=x\0novalue\0";
    section = xrfg::implicit_layer::parse_ofxr_section(std::wstring_view(buffer, std::size(buffer) - 1));
    require(section.found && section.nvidia.preset == ConfiguredNvidiaPerformancePreset::fast &&
            section.start_only[1] == L"nvidia",
        "live ini: the first repeated key, quotes stripped");
    require(xrfg::implicit_layer::parse_ofxr_section(std::wstring_view(L"; x=1\0", 6)).found == false,
        "live ini: comments alone are no section");
    std::filesystem::remove_all(directory, ignored);
    std::cout << "cockpit mask: [ofxr] read whole for the live keys, as the readers\n";
}

// DCS Control (0043): a mask header no longer usable retires the depth and
// motion sets with the mask's (not kept until the next pairing, none while
// the export is off), each kept while a copy may still read it, and dropped
// once the copies complete even without another acquire (drop_idle, called
// on every xrEndFrame, generation on or off).
// DCS Control (0044): but the export off with the same generation (the
// producer keeps its textures, fences and handles while off) keeps all three
// sets opened, with nothing paired or copied, and on again they pair without
// being imported again (every import grows the process's dedicated usage for
// good); a generation change or another adapter retires them.
void test_inactive_header_keeps_sets(Gpu& gpu) {
    const std::wstring suffix = test_suffix(L"retireall");
    FakeProducer producer(gpu, suffix);
    FakeDepthProducer depth(gpu, suffix, producer);
    FakeMotionProducer motion(gpu, suffix, producer);
    auto options = test_options(suffix);
    options.cockpit_depth = true;
    options.dcs_motion = true;
    xrfg::CockpitMaskConsumer consumer;
    require_hresult(consumer.initialize(gpu.device.Get(), {}, options), "consumer initialize");
    const auto commit = [&](std::int64_t time) {
        const std::uint64_t value = producer.commit(time, 255);
        depth.commit(producer);
        motion.commit(producer, time - 10);
        return value;
    };
    const auto set_active = [&](bool active) {
        if (active) {
            producer.header_.flags |= cm::header_flags::active;
            depth.header_.flags |= cd::header_flags::active;
            motion.header_.flags |= cmv::header_flags::active;
        } else {
            producer.header_.flags &= ~cm::header_flags::active;
            depth.header_.flags &= ~cd::header_flags::active;
            motion.header_.flags &= ~cmv::header_flags::active;
        }
    };
    const auto drop_all = [&](const char* step) {
        const ULONGLONG deadline = GetTickCount64() + 10000;
        xrfg::CockpitMaskConsumerStats now = consumer.stats();
        while (now.sets_retired != 0 && GetTickCount64() <= deadline) {
            Sleep(5);
            consumer.drop_idle();
            now = consumer.stats();
        }
        require(now.sets_retired == 0, std::string(step) + ": the retired sets dropped once their copies completed");
        return now;
    };
    std::uint64_t seq = commit(9000);
    auto frame = consumer.acquire(9000);
    require(frame != nullptr && frame->depth && frame->motion, "inactive keeps: mask, depth and motion paired");
    require(consumer.stats().sets_opened == 3 && consumer.stats().sets_retired == 0,
        "inactive keeps: three sets opened");
    // The copy waits for the producer's fence: still outstanding.
    Sleep(50);
    require(frame->ready_fence->GetCompletedValue() < frame->ready_value, "inactive keeps: the copy is outstanding");

    // The export goes off, the same generation; a slot that matches a frame
    // is still in the headers: nothing paired, nothing copied.
    set_active(false);
    commit(9100);
    xrfg::CockpitMaskConsumerStats before = consumer.stats();
    require(consumer.acquire(9100) == nullptr && consumer.stats().last == xrfg::CockpitMaskLookup::header_unusable,
        "inactive keeps: an inactive header gives no mask");
    xrfg::CockpitMaskConsumerStats stats = consumer.stats();
    require(stats.sets_opened == 3 && stats.sets_retired == 0 && stats.inactive_kept == before.inactive_kept + 1,
        "inactive keeps: the three sets stay opened (opened " + std::to_string(stats.sets_opened) + ", retired " +
            std::to_string(stats.sets_retired) + ")");
    require(stats.paired == before.paired && stats.depth_paired == before.depth_paired &&
            stats.motion_paired == before.motion_paired,
        "inactive keeps: nothing copied from an inactive block");
    consumer.drop_idle();
    require(consumer.stats().sets_opened == 3 && consumer.stats().sets_dropped == 0,
        "inactive keeps: drop_idle keeps the opened sets");

    // On again, the same generation: paired without another import.
    set_active(true);
    producer.signal(seq);
    gpu.wait(frame->ready_fence.Get(), frame->ready_value);
    frame.reset();
    seq = commit(9200);
    auto again = consumer.acquire(9200);
    require(again != nullptr && again->depth && again->motion, "inactive keeps: paired again once active");
    stats = consumer.stats();
    require(stats.generations_opened == 1 && stats.depth_generations_opened == 1 &&
            stats.motion_generations_opened == 1 && stats.sets_opened == 3,
        "inactive keeps: no set imported again for the same generation");
    producer.signal(seq);
    gpu.wait(again->ready_fence.Get(), again->ready_value);
    again.reset();

    // Off, then on with a new generation: the old sets retired, kept while a
    // copy may still read them, dropped without another acquire.
    set_active(false);
    producer.publish();
    require(consumer.acquire(9250) == nullptr && consumer.stats().sets_opened == 3,
        "inactive keeps: off again, still kept");
    producer.make_resources();
    depth.header_.generation = motion.header_.generation = producer.header_.generation;
    depth.header_.fenceHandle = motion.header_.fenceHandle = producer.header_.fenceHandle;
    set_active(true);
    seq = commit(9300);
    auto fresh = consumer.acquire(9300);
    require(fresh != nullptr && fresh->depth && fresh->motion, "inactive keeps: the new generation paired");
    stats = consumer.stats();
    require(stats.generations_opened == 2 && stats.depth_generations_opened == 2 &&
            stats.motion_generations_opened == 2 && stats.sets_opened == 3,
        "inactive keeps: a generation change imports every set again");
    const std::uint64_t dropped = stats.sets_dropped;
    stats = drop_all("generation change");
    require(stats.sets_dropped == dropped + 3,
        "inactive keeps: the old generation's three sets dropped (dropped " +
            std::to_string(stats.sets_dropped - dropped) + ")");

    // Another adapter retires all three at once (DCS Control (0043)).
    producer.header_.adapterLuid ^= 1U;
    producer.publish();
    require(consumer.acquire(9400) == nullptr &&
            consumer.stats().last == xrfg::CockpitMaskLookup::adapter_mismatch,
        "inactive keeps: another adapter");
    stats = consumer.stats();
    require(stats.sets_opened == 0 && stats.sets_retired == 3,
        "inactive keeps: another adapter retires the three sets");
    producer.signal(seq);
    gpu.wait(fresh->ready_fence.Get(), fresh->ready_value);
    fresh.reset();
    drop_all("another adapter");
    std::cout << "cockpit mask: the export off with the same generation keeps the sets, a new one drops them\n";
}

// DCS Control (0132): with Pupil shift on, DCS renders with the pupil shift
// layer's shifted FOV and the layer below receives the image with the
// runtime's original one (Local\DcsVrPupilFov_v1): a frame's tangents are
// relabelled from the first to the second, per view (the mask's eyes and the
// MVs' from views 0 / 1, the focus insets from views 2 / 3), for the frame's
// own display time only. Unchanged without the block, without an entry for
// that time, with the layer changing nothing (enabled 0), from another
// process, and for an identity pair.
void test_pupil_fov_relabel(Gpu& gpu) {
    namespace pf = dcsvr_pupil_fov;
    const std::wstring suffix = test_suffix(L"pupil");
    FakeProducer producer(gpu, suffix);
    FakeMotionProducer motion(gpu, suffix, producer);
    auto options = test_options(suffix);
    options.dcs_motion = true;
    xrfg::CockpitMaskConsumer consumer;
    require_hresult(consumer.initialize(gpu.device.Get(), {}, options), "consumer initialize");
    constexpr float kShift = 0.003F;
    const std::array<float, 4> periphery{-1.0F, 1.0F, 0.8F, -0.8F}; // FakeProducer's views 0 / 1
    const std::array<float, 4> focus = producer.focus_tan_;
    const std::array<float, 4> periphery_original{
        periphery[0] - kShift, periphery[1] - kShift, periphery[2], periphery[3]};
    const std::array<float, 4> focus_original{focus[0] - kShift, focus[1] - kShift, focus[2], focus[3]};
    const auto close_to = [](const std::array<float, 4>& a, const std::array<float, 4>& b) {
        for (int k = 0; k < 4; ++k) {
            if (!(std::fabs(a[k] - b[k]) <= 1.0e-5F)) {
                return false;
            }
        }
        return true;
    };
    std::int64_t time = 9000;
    const auto acquire = [&](const char* what) {
        ++time;
        const std::uint64_t seq = producer.commit(time, 255, 15U);
        motion.commit(producer, time - 1);
        auto frame = consumer.acquire(time);
        require(frame != nullptr && frame->views[0].valid && frame->views[1].valid && frame->focus[0].valid &&
                frame->motion && frame->motion_views[0].valid,
            std::string("pupil relabel: ") + what + ": a paired frame with its focus views and MVs");
        producer.signal(seq);
        gpu.wait(frame->ready_fence.Get(), frame->ready_value);
        return frame;
    };
    const auto unchanged = [&](const char* what) {
        const std::uint64_t before = consumer.stats().pupil_relabelled;
        auto frame = acquire(what);
        require(frame->views[0].fov_tan == periphery && frame->views[1].fov_tan == periphery &&
                frame->focus[0].fov_tan == focus && frame->motion_views[0].fov_tan == periphery &&
                consumer.stats().pupil_relabelled == before,
            std::string("pupil relabel: ") + what + " changes the tangents");
    };
    unchanged("no block");

    const std::wstring name = std::wstring(pf::block_name) + suffix;
    HANDLE mapping = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0,
        static_cast<DWORD>(sizeof(pf::Block)), name.c_str());
    require(mapping != nullptr, "pupil relabel: CreateFileMappingW");
    auto* block = static_cast<pf::Block*>(MapViewOfFile(mapping, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(pf::Block)));
    require(block != nullptr, "pupil relabel: MapViewOfFile");
    auto& seq = *reinterpret_cast<std::atomic<std::uint64_t>*>(&block->seq);
    const auto angles = [](const std::array<float, 4>& tangents, float* out) {
        for (int k = 0; k < 4; ++k) {
            out[k] = std::atan(tangents[k]);
        }
    };
    // The entry for `display_time`: per view what DCS rendered with (the
    // producer's tangents) and the original, written under the seqlock.
    const auto write = [&](std::int64_t display_time, bool shift, std::uint32_t enabled, std::uint32_t pid) {
        seq.fetch_add(1, std::memory_order_acq_rel);
        block->magic = pf::magic_value;
        block->version = pf::version_value;
        block->size = sizeof(pf::Block);
        block->enabled = enabled;
        block->writerPid = pid;
        block->ringSize = pf::ring_size;
        pf::Entry& entry = block->entries[block->writeCount % pf::ring_size];
        entry = {};
        entry.displayTime = display_time;
        entry.viewCount = 4;
        entry.flags = (shift ? pf::entry_flags::pupil : 0U) | pf::entry_flags::submitted;
        for (int view = 0; view < 4; ++view) {
            const bool is_focus = view >= 2;
            const auto& rendered = is_focus ? focus : periphery;
            angles(rendered, entry.views[view].shiftedFov);
            angles(shift ? (is_focus ? focus_original : periphery_original) : rendered, entry.views[view].originalFov);
            entry.views[view].orientationDelta[3] = 1.0F;
        }
        ++block->writeCount;
        block->newestDisplayTime = display_time;
        seq.fetch_add(1, std::memory_order_acq_rel);
    };
    const DWORD self = GetCurrentProcessId();

    write(time + 1, true, 1U, self);
    {
        auto frame = acquire("a shifted pair");
        std::cout << "cockpit mask pupil relabel: left eye tangents " << frame->views[0].fov_tan[0] << ", "
                  << frame->views[0].fov_tan[1] << " (DCS's " << periphery[0] << ", " << periphery[1]
                  << ", submitted " << periphery_original[0] << ", " << periphery_original[1] << ")\n";
        require(close_to(frame->views[0].fov_tan, periphery_original) && close_to(frame->views[1].fov_tan, periphery_original),
            "pupil relabel: the mask's tangents are DCS's FOV's, not the submitted one's");
        require(close_to(frame->focus[0].fov_tan, focus_original) && close_to(frame->focus[1].fov_tan, focus_original),
            "pupil relabel: the focus insets' tangents are DCS's FOV's, not the submitted one's");
        require(close_to(frame->motion_views[0].fov_tan, periphery_original) &&
                close_to(frame->motion_views[1].fov_tan, periphery_original),
            "pupil relabel: the MVs' tangents are DCS's FOV's, not the submitted one's");
        require(consumer.stats().pupil_relabelled == 1, "pupil relabel: the frame is not counted");
        // The same display time again (another swapchain): the same frame.
        require(consumer.acquire(time) == frame && close_to(frame->views[0].fov_tan, periphery_original),
            "pupil relabel: the frame asked for again is relabelled twice");
    }
    write(time + 7, true, 1U, self);
    unchanged("an entry for another display time");
    write(time + 1, false, 1U, self);
    unchanged("an identity pair");
    write(time + 1, true, 0U, self);
    unchanged("a block with enabled 0");
    write(time + 1, true, 1U, self + 1U);
    unchanged("another process's block");
    UnmapViewOfFile(block);
    CloseHandle(mapping);
    std::cout << "cockpit mask: tangents relabelled from DCS's FOV to the submitted one by the pupil shift layer's"
                 " pair for the frame\n";
}

#include "hud_symbology_tests.inc" // DCS Control (0049)
#include "head_mesh_tests.inc" // DCS Control (0282)
#include "head_mesh_tiles.inc"

}  // namespace

int main() {
    try {
        // DCS Control (0230): the HUD helmet bench alone (label bench).
        char* bench = nullptr;
        std::size_t bench_length = 0;
        if (_dupenv_s(&bench, &bench_length, "XRFG_TEST_HUD_HELMET_BENCH") == 0 && bench != nullptr) {
            const bool on = bench[0] == '1';
            std::free(bench);
            if (on) {
                return run_hud_helmet_bench();
            }
        }
        // DCS Control (0282): the head-mesh pass's bench, and its tests alone: 1 on the NVIDIA card and its flow, 0 on WARP.
        if (char one[8]{}; getenv_s(&bench_length, one, "XRFG_TEST_HEAD_MESH_BENCH") == 0 && one[0] == '1') {
            return head_mesh_on_nvidia(bench_head_mesh);
        }
        if (char one[8]{}; getenv_s(&bench_length, one, "XRFG_TEST_HEAD_MESH_NVIDIA") == 0 && bench_length != 0) {
            if (one[0] == '1') {
                return head_mesh_on_nvidia([](Gpu& card) {
                    test_head_mesh_tiles(card);
                    test_head_mesh_with(card, xrfg::D3D12OpticalFlowBackend::nvidia, "NVIDIA");
                });
            }
            Gpu alone;
            test_head_mesh_tiles(alone);
            test_head_mesh(alone);
            return 0;
        }
        test_ini();
        test_hud_fix_records();
        test_live_ini_section(); // DCS Control (0066)
        test_parallax_and_focus_math(); // DCS Control (0034)
        test_rects_and_motion_backoff(); // DCS Control (0040)
        test_foveated_cursor_positions(); // foveated layers, round 4
        Gpu gpu;
        test_head_mesh_tiles(gpu); // DCS Control (0282)
        test_head_mesh(gpu);
        test_missing_block_retries_once_a_second(gpu);
        test_open_failure_backs_off(gpu); // DCS Control (0097)
        test_pairing_gpu_wait_release_and_heartbeat(gpu);
        test_miss_record(); // DCS Control (0143)
        test_heartbeat_is_throttled(gpu);
        test_focus_views_and_counters(gpu); // DCS Control (0034)
        test_focus_view_texels(gpu); // foveated layers
        test_queue_wait_ledger(gpu); // foveated layers
        test_queue_wait_reached(gpu); // DCS Control (0151)
        test_flow_gate_order(gpu); // DCS Control (0155)
        test_foveated_link(gpu); // foveated layers, round 4
        test_depth_pairing_and_heartbeats(gpu); // DCS Control (0035)
        test_depth_without_block(gpu); // DCS Control (0035)
        test_motion_pairing_and_heartbeats(gpu); // DCS Control (0036)
        test_motion_focus_revision4(gpu); // DCS Control (0128)
        test_pupil_fov_relabel(gpu); // DCS Control (0132)
        test_stall_stops_the_heartbeat(gpu);
        test_stall_recovers(gpu); // DCS Control (0040)
        test_end_drains_release_signals(gpu); // DCS Control (0040)
        test_stale_heartbeat_releases_held_slots(gpu); // DCS Control (0041)
        test_copy_failures_release(gpu); // DCS Control (0041)
        test_copy_timers(gpu); // DCS Control (0156)
        test_inactive_header_at_open(gpu); // DCS Control (0041)
        test_wrapped_rects(gpu); // DCS Control (0040)
        test_inactive_header_keeps_sets(gpu); // DCS Control (0043), (0044)
        test_hud_symbology(gpu); // DCS Control (0049)
        std::cout << "cockpit mask consumer tests passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "cockpit mask consumer test failed: " << error.what() << '\n';
        return 1;
    }
}
