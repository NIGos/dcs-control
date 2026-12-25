// DCS Control: the game's exposure for DLSS 5 (NrGameExposure, default on; dlss_nr.cpp, dcs_nr_exposure.inc).
//
// The DLSS 5 model takes a display picture: sRGB, 0..1. The codec's encode divides DCS's scene-linear colour by paper
// white, clips it and encodes it, and paper white was a constant 1. DCS's colour has the scene's own brightness and
// DCS brings it to the screen with its exposure (its texture holds about 0.8 by day, 18.5 at dusk, 28.8 at night), so
// after sunset the model got a nearly black picture and gave back crushed darks and flicker. Neither the runtime nor
// its parameters have an exposure or a paper white: the picture has to be right.
//
// Paper white is now NrPaperWhiteScale x (pre-exposure / exposure scale) / exposure, the white of DCS's own picture.
// The encode, the brightness match and the decode of a frame read the same word of one GPU buffer, so the decode
// undoes exactly what the encode did. The buffer is shared by every view, and only the first view of a frame moves it:
// both eyes get the same value (DCS updates its exposure in the first view, so the two textures can be a frame apart).
// The value glides, 2 % a frame at most, because a sudden change of its input disturbs the model's history for
// several frames; where the history starts afresh anyway (a cut, a view change) it takes the new exposure at once.
// A frame without a usable exposure (none, zero, negative, not finite) keeps the last one; with no last one, or after
// such a cut, the codec works as without this feature.
#pragma once

#include <d3d12.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>

namespace cheeky::dcsvr {

// CodecConstants::exposure_flags (nr_codec_shader.hpp, ExposureFlags).
inline constexpr std::uint32_t dcs_exposure_use = 1U;     // paper white follows the buffer
inline constexpr std::uint32_t dcs_exposure_texel = 2U;   // ExposureMain: the buffer holds this frame's exposure texel
inline constexpr std::uint32_t dcs_exposure_half = 4U;    // ExposureMain: the texel is a 16-bit float
inline constexpr std::uint32_t dcs_exposure_snap = 8U;    // ExposureMain: take the new exposure at once

// The buffer: bytes 0-7 the value and whether it is one, byte 512 on the game's exposure texel.
inline constexpr std::uint64_t dcs_exposure_texel_offset = 512U; // D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT
inline constexpr std::uint64_t dcs_exposure_buffer_size = 1024U;

// Which evaluation begins a frame: the first one ever, and then the first of a view that has been evaluated since.
class DcsExposureFrames {
public:
    [[nodiscard]] bool begins(const std::uint64_t view) noexcept {
        const auto end = seen_.begin() + static_cast<std::ptrdiff_t>(count_);
        if (count_ != 0U && count_ != seen_.size() && std::find(seen_.begin(), end, view) == end) {
            seen_[count_++] = view;
            return false;
        }
        seen_[0] = view;
        count_ = 1U;
        return true;
    }

private:
    std::array<std::uint64_t, 8> seen_{};
    std::size_t count_{};
};

// Bits of the first channel of an exposure texture the shader can read; 0: not one it can.
[[nodiscard]] constexpr std::uint32_t dcs_exposure_channel_bits(const DXGI_FORMAT format) noexcept {
    switch (format) {
    case DXGI_FORMAT_R32_FLOAT: case DXGI_FORMAT_R32G32_FLOAT: case DXGI_FORMAT_R32G32B32A32_FLOAT: return 32U;
    case DXGI_FORMAT_R16_FLOAT: case DXGI_FORMAT_R16G16_FLOAT: case DXGI_FORMAT_R16G16B16A16_FLOAT: return 16U;
    default: return 0U;
    }
}

struct DcsNrExposure {
    Microsoft::WRL::ComPtr<ID3D12Resource> state;     // COMMON between evaluations
    Microsoft::WRL::ComPtr<ID3D12Resource> readback;  // the value for the log
    const float* mapped{};
    DcsExposureFrames frames;
    std::uint64_t frame_count{};
    bool frame_done{};     // this frame's value is set
    bool restart{true};    // nothing usable kept: the next exposure is taken at once
    bool copy_value{};     // this evaluation copies the value for the log
    std::uint64_t logged{~0ULL};

    DcsNrExposure() = default;
    DcsNrExposure(const DcsNrExposure&) = delete;
    DcsNrExposure& operator=(const DcsNrExposure&) = delete;
    ~DcsNrExposure() { if (mapped != nullptr) readback->Unmap(0U, nullptr); }

    // A new buffer is zero: no exposure yet.
    [[nodiscard]] static std::shared_ptr<DcsNrExposure> create(ID3D12Device* const device) noexcept try {
        auto result = std::make_shared<DcsNrExposure>();
        D3D12_HEAP_PROPERTIES heap{};
        heap.Type = D3D12_HEAP_TYPE_DEFAULT;
        D3D12_RESOURCE_DESC desc{};
        desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        desc.Width = dcs_exposure_buffer_size;
        desc.Height = 1U;
        desc.DepthOrArraySize = 1U;
        desc.MipLevels = 1U;
        desc.SampleDesc.Count = 1U;
        desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
        if (FAILED(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_COMMON,
                nullptr, IID_PPV_ARGS(&result->state)))) return nullptr;
        heap.Type = D3D12_HEAP_TYPE_READBACK;
        desc.Width = 16U;
        desc.Flags = D3D12_RESOURCE_FLAG_NONE;
        void* mapped{};
        if (SUCCEEDED(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc,
                D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&result->readback))) &&
            SUCCEEDED(result->readback->Map(0U, nullptr, &mapped))) result->mapped = static_cast<const float*>(mapped);
        return result;
    } catch (...) { return nullptr; }

    // The first texel of the game's exposure (left in NON_PIXEL_SHADER_RESOURCE) into the buffer, or nothing (null);
    // the buffer is then an unordered access view until finish().
    void begin(ID3D12GraphicsCommandList* const list, ID3D12Resource* const exposure) const noexcept {
        if (exposure == nullptr) {
            barrier(list, state.Get(), D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
            return;
        }
        barrier(list, exposure, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COPY_SOURCE);
        barrier(list, state.Get(), D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_DEST);
        D3D12_TEXTURE_COPY_LOCATION source{}, destination{};
        source.pResource = exposure;
        source.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        destination.pResource = state.Get();
        destination.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        destination.PlacedFootprint = {dcs_exposure_texel_offset,
            {exposure->GetDesc().Format, 1U, 1U, 1U, D3D12_TEXTURE_DATA_PITCH_ALIGNMENT}};
        const D3D12_BOX texel{0U, 0U, 0U, 1U, 1U, 1U};
        list->CopyTextureRegion(&destination, 0U, 0U, 0U, &source, &texel);
        barrier(list, exposure, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        barrier(list, state.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    }
    void finish(ID3D12GraphicsCommandList* const list) noexcept {
        if (copy_value && readback) {
            barrier(list, state.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE);
            list->CopyBufferRegion(readback.Get(), 0U, state.Get(), 0U, 16U);
            barrier(list, state.Get(), D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_COMMON);
        } else {
            barrier(list, state.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COMMON);
        }
        copy_value = false;
    }

private:
    static void barrier(ID3D12GraphicsCommandList* const list, ID3D12Resource* const resource,
        const D3D12_RESOURCE_STATES before, const D3D12_RESOURCE_STATES after) noexcept {
        D3D12_RESOURCE_BARRIER value{};
        value.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        value.Transition = {resource, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, before, after};
        list->ResourceBarrier(1U, &value);
    }
};

}  // namespace cheeky::dcsvr
