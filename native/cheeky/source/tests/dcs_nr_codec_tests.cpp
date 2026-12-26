// DCS Control: the DLSS-NR codec (nr_codec_shader.hpp) as DCS Control ships it, on WARP and on the hardware adapter.
// 1. The embedded bytecode (d3d_shaders.hpp, which the build uses; it never compiles HLSL) is compiled from the
//    current codec source: scripts/cheeky-source.ps1 regenerates it.
// 2. The shipped encode and decode (one load at working scale 1, where the bilinear weights are 1, 0, 0, 0) are
//    bit-identical to upstream's unconditional four-load lerp (the same source with the early-out removed) on random
//    and edge-case inputs: HDR and SDR, the default 0.75 (exact and inexact ratios), the 32-texel floor, with and
//    without the edge fade; at scale 1 within 1 fp16 ULP or 1/1023 (the texel, not upstream's near-zero blend).
// 3. With the brightness match off (NrBrightnessMatch=0) the decode writes the same bits as before the match existed.
// 4. The brightness match (MatchMain): synthetic frames whose DLSS 5 output is darker or brighter by a known gain are
//    brought back within 0.5 %; equal brightness changes nothing; the gain is bounded to 0.9..1.1; it is steady, glides
//    at its rate without overshoot, keeps its value over a black frame and snaps on a cut with an NR history reset; per
//    channel with mode 2. On the hardware GPU it prints the match pass's and the decode's GPU time at the focus size.
// 5. Colours above paper white (HDR): a model that changes nothing gives the original back at every working scale, in
//    the decode and in the brightness match; the decode before this (by luminance) fails the same checks. Unclipped
//    pixels at working scale 1 keep their values; below scale 1 the result is never negative and is nearer to the
//    full-size result than the old decode at the edges of bright areas.
// 6. The game's exposure (NrGameExposure, dcs_nr_exposure.hpp): off, or without a value, every pass writes the bits it
//    wrote before; on, the model gets the same picture by day, at dusk and at night, the decode gives the scene back in
//    its own units with the value the encode used, and the brightness match works at every exposure; the value glides,
//    snaps on a cut, keeps the last one over a missing or unusable texture, and is the same for every view of a frame.
// --stereo [dll]: only the decode shader inside the Cheeky runtime of the profiles without Quad Views
//    (scripts/cheeky-stereo-runtime.py; default stereo/ beside this program, exit code 77 when it is not there): the
//    same picture as the shipped decode, on lights above paper white too.
// --match runs only 4, --colour only 5 (after the bytecode check). --sampled also measures the rejected alternative: the decode's proxy/neural reads as one filtered fetch each
// (SampleLevel through a linear clamp sampler). It prints its error against the loads and the decode's GPU time,
// and asserts nothing.
#include "nr_codec_shader.hpp"
#include "d3d_shaders.hpp"
#include "dcs_nr_exposure.hpp"

#include <d3d12.h>
#include <d3dcompiler.h>
#include <dxgi1_6.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>
#include <memory>
#include <random>
#include <stdexcept>
#include <string>
#include <tuple>
#include <vector>

namespace {
using Microsoft::WRL::ComPtr;
using cheeky::foveated_dlss::CodecConstants;

void check(HRESULT hr, const char* what) {
    if (FAILED(hr)) {
        char text[256]{};
        std::snprintf(text, sizeof(text), "%s failed: 0x%08X", what, static_cast<unsigned>(hr));
        throw std::runtime_error(text);
    }
}
void require(bool value, const std::string& message) {
    if (!value) throw std::runtime_error(message);
}

std::uint16_t to_half(float value) {
    std::uint32_t bits{};
    std::memcpy(&bits, &value, sizeof(bits));
    const std::uint32_t sign = (bits >> 16U) & 0x8000U;
    const std::int32_t exponent = static_cast<std::int32_t>((bits >> 23U) & 0xFFU) - 127 + 15;
    std::uint32_t mantissa = bits & 0x7FFFFFU;
    if (exponent <= 0) {
        if (exponent < -10) return static_cast<std::uint16_t>(sign);
        mantissa |= 0x800000U;
        const auto shift = static_cast<std::uint32_t>(14 - exponent);
        const std::uint32_t half_mantissa = mantissa >> shift;
        const std::uint32_t rest = mantissa & ((1U << shift) - 1U), halfway = 1U << (shift - 1U);
        return static_cast<std::uint16_t>(sign | (half_mantissa + (rest > halfway || (rest == halfway && (half_mantissa & 1U)))));
    }
    if (exponent >= 31) return static_cast<std::uint16_t>(sign | 0x7BFFU); // 65504, never inf
    std::uint32_t half = sign | (static_cast<std::uint32_t>(exponent) << 10U) | (mantissa >> 13U);
    const std::uint32_t rest = mantissa & 0x1FFFU;
    if (rest > 0x1000U || (rest == 0x1000U && (half & 1U))) ++half;
    return static_cast<std::uint16_t>(std::min<std::uint32_t>(half, sign | 0x7BFFU));
}
// One fp16 ULP at |value|.
double half_ulp(double value) {
    const double magnitude = std::fabs(value);
    if (magnitude < std::ldexp(1.0, -14)) return std::ldexp(1.0, -24);
    return std::ldexp(1.0, static_cast<int>(std::floor(std::log2(magnitude))) - 10);
}

// Shader variants, from the shipped source.
// before_match: the decode as it was before the brightness match (no gain multiply, its own arithmetic inline), so
// the match off is proven to write the same bits as before.
// luminance: the HDR colour as it was: the model's colour scaled to the scene's luminance.
// additive: upstream's f94ec4d9, the model's change added at every working scale (compared, not shipped).
// fixed_white: paper white as it was before the game's exposure: the constant, nothing read.
enum class Variant { shipped, upstream, sampled, before_match, luminance, additive, fixed_white };
std::string variant_source(Variant variant) {
    std::string text = cheeky::foveated_dlss::nr_codec_shader;
    const auto replace_all = [&](const std::string& from, const std::string& to, int expected) {
        int count{};
        for (std::size_t at = text.find(from); at != std::string::npos; at = text.find(from, at + to.size())) {
            text.replace(at, from.size(), to);
            ++count;
        }
        require(count == expected, "Codec source changed: anchor '" + from + "' found " + std::to_string(count) + " times");
    };
    if (variant == Variant::before_match) {
        replace_all("    const float4 processed = float4(DcsCodecProcessed(original_sample.rgb, proxy_sample.rgb, neural_sample.rgb) *\n"
            "        DcsMatchGain(), original_sample.a);\n",
            "    if (HdrMode == 0) {\n"
            "        const float4 processed = float4(lerp(original_sample.rgb, neural_sample.rgb,\n"
            "            TransferStrength * ColorStrength), original_sample.a);\n"
            "        Output0[SourceBase + dispatch_id.xy] = lerp(original_sample, processed, foveation_weight);\n"
            "        return;\n"
            "    }\n"
            "    const float3 original = max(\n"
            "        original_sample.rgb / max(PaperWhiteScale, 0.0001),\n"
            "        0.0\n"
            "    );\n"
            "    const float3 proxy = SrgbDecode(proxy_sample.rgb);\n"
            "    const float3 neural = SrgbDecode(neural_sample.rgb);\n"
            "    const float3 upgraded = UpgradeToneMap(original, proxy, neural);\n"
            "    const float3 decoded = lerp(original, upgraded, ColorStrength) * PaperWhiteScale;\n"
            "    const float4 processed = float4(max(decoded, 0.0), original_sample.a);\n", 1);
    } else if (variant == Variant::upstream) {
        // Upstream lerps all four loads unconditionally; the shipped code skips three at working scale 1, where the
        // weights are 1, 0, 0, 0.
        replace_all("[branch] if (any(ProxySize != SourceSize))", "if (true)", 1);
        replace_all("[branch] if (any(ProxySize != RegionSize))", "if (true)", 2);
    } else if (variant == Variant::luminance || variant == Variant::additive) {
        replace_all("    const float3 below = neural * (original / max(proxy, 1.0e-20));  // proxy > original >= 0\n"
            "    const float3 above = neural + (original - proxy);\n"
            "    return lerp(original, original < proxy ? below : above, TransferStrength);\n",
            variant == Variant::additive ? "    return original + (neural - proxy) * TransferStrength;\n" :
            "    float original_y = Luminance(original);\n"
            "    float proxy_y = Luminance(proxy);\n"
            "    float neural_y = Luminance(neural);\n"
            "    float ratio;\n"
            "    if (original_y < proxy_y) {\n"
            "        ratio = proxy_y > 0.0 ? original_y / proxy_y : 0.0;\n"
            "    } else {\n"
            "        float new_y = neural_y + max(0.0, original_y - proxy_y);\n"
            "        ratio = neural_y > 0.0 ? new_y / neural_y : 0.0;\n"
            "    }\n"
            "    return lerp(original, max(neural * ratio, 0.0), TransferStrength);\n", 1);
    } else if (variant == Variant::fixed_white) {
        replace_all("    if ((ExposureFlags & 1U) == 0U) return white;\n"
            "    const uint2 state = ExposureState.Load2(0);\n"
            "    return state.y == 1U ? white * asfloat(state.x) : white;\n", "    return white;\n", 1);
    } else if (variant == Variant::sampled) {
        text = "SamplerState DcsLinearClamp : register(s0);\n" + text;
        for (const char* source : {"Source1", "Source2"}) {
            const std::string signature = std::string("float4 Load") + source + "Bilinear(float2 position, uint2 dimensions) {";
            replace_all(signature, signature + "\n    return " + source +
                ".SampleLevel(DcsLinearClamp, (position + 0.5) / float2(dimensions), 0.0);", 1);
        }
    }
    return text;
}

ComPtr<ID3DBlob> compile(Variant variant, const char* entry) {
    const auto text = variant_source(variant);
    ComPtr<ID3DBlob> code, errors;
    const HRESULT hr = D3DCompile(text.data(), text.size(), nullptr, nullptr, nullptr, entry, "cs_5_1",
        D3DCOMPILE_OPTIMIZATION_LEVEL3, 0U, &code, &errors);
    if (FAILED(hr) && errors) std::fprintf(stderr, "%s\n", static_cast<const char*>(errors->GetBufferPointer()));
    check(hr, "D3DCompile");
    return code;
}

struct Gpu {
    ComPtr<ID3D12Device> device;
    ComPtr<ID3D12CommandQueue> queue;
    ComPtr<ID3D12CommandAllocator> allocator;
    ComPtr<ID3D12GraphicsCommandList> list;
    ComPtr<ID3D12Fence> fence;
    std::uint64_t fence_value{};
    HANDLE event{};
    ComPtr<ID3D12RootSignature> root;
    // [variant][0 encode, 1 decode]
    ComPtr<ID3D12PipelineState> pipelines[3][2];
    ComPtr<ID3D12PipelineState> match, decode_before_match;  // brightness match
    ComPtr<ID3D12PipelineState> decode_luminance, match_luminance, decode_additive;  // HDR colour, the other forms
    ComPtr<ID3D12PipelineState> exposure, encode_fixed, decode_fixed, match_fixed;  // the game's exposure
    std::string name;
    bool hardware{};

    void submit_and_wait() {
        check(list->Close(), "Close");
        ID3D12CommandList* lists[]{list.Get()};
        queue->ExecuteCommandLists(1U, lists);
        check(queue->Signal(fence.Get(), ++fence_value), "Signal");
        check(fence->SetEventOnCompletion(fence_value, event), "SetEventOnCompletion");
        WaitForSingleObject(event, INFINITE);
        check(device->GetDeviceRemovedReason(), "Device removed");
        check(allocator->Reset(), "Allocator reset");
        check(list->Reset(allocator.Get(), nullptr), "List reset");
    }
};

// dlss_nr.cpp's root signature (SRV t0-t2, UAV u0-u2, 44 constants, root UAV u3) plus s0 for the --sampled probe.
void create_pipelines(Gpu& gpu, bool sampled) {
    D3D12_DESCRIPTOR_RANGE ranges[2]{};
    ranges[0] = {D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 3U, 0U, 0U, 0U};
    ranges[1] = {D3D12_DESCRIPTOR_RANGE_TYPE_UAV, 3U, 0U, 0U, 0U};
    D3D12_ROOT_PARAMETER parameters[4]{};
    parameters[0].ParameterType = parameters[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    parameters[0].DescriptorTable = {1U, &ranges[0]};
    parameters[1].DescriptorTable = {1U, &ranges[1]};
    parameters[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    parameters[2].Constants.Num32BitValues = 44U;
    parameters[3].ParameterType = D3D12_ROOT_PARAMETER_TYPE_UAV;
    parameters[3].Descriptor.ShaderRegister = 3U;
    D3D12_STATIC_SAMPLER_DESC sampler{};
    sampler.Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR;
    sampler.AddressU = sampler.AddressV = sampler.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    sampler.MaxLOD = D3D12_FLOAT32_MAX;
    sampler.ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
    D3D12_ROOT_SIGNATURE_DESC desc{4U, parameters, 1U, &sampler, D3D12_ROOT_SIGNATURE_FLAG_NONE};
    ComPtr<ID3DBlob> serialized, errors;
    check(D3D12SerializeRootSignature(&desc, D3D_ROOT_SIGNATURE_VERSION_1, &serialized, &errors), "Serialize root");
    check(gpu.device->CreateRootSignature(0U, serialized->GetBufferPointer(), serialized->GetBufferSize(),
        IID_PPV_ARGS(&gpu.root)), "Root signature");
    for (const auto variant : {Variant::shipped, Variant::upstream, Variant::sampled}) {
        if (variant == Variant::sampled && !sampled) continue;
        for (int stage = 0; stage < 2; ++stage) {
            const auto code = compile(variant, stage == 0 ? "EncodeMain" : "DecodeMain");
            D3D12_COMPUTE_PIPELINE_STATE_DESC pipeline{};
            pipeline.pRootSignature = gpu.root.Get();
            pipeline.CS = {code->GetBufferPointer(), code->GetBufferSize()};
            check(gpu.device->CreateComputePipelineState(&pipeline,
                IID_PPV_ARGS(&gpu.pipelines[static_cast<int>(variant)][stage])), "Pipeline");
        }
    }
    for (auto [pipeline_out, variant, entry] : {std::tuple{std::addressof(gpu.match), Variant::shipped, "MatchMain"},
            std::tuple{std::addressof(gpu.decode_before_match), Variant::before_match, "DecodeMain"},
            std::tuple{std::addressof(gpu.decode_luminance), Variant::luminance, "DecodeMain"},
            std::tuple{std::addressof(gpu.match_luminance), Variant::luminance, "MatchMain"},
            std::tuple{std::addressof(gpu.decode_additive), Variant::additive, "DecodeMain"},
            std::tuple{std::addressof(gpu.exposure), Variant::shipped, "ExposureMain"},
            std::tuple{std::addressof(gpu.encode_fixed), Variant::fixed_white, "EncodeMain"},
            std::tuple{std::addressof(gpu.decode_fixed), Variant::fixed_white, "DecodeMain"},
            std::tuple{std::addressof(gpu.match_fixed), Variant::fixed_white, "MatchMain"}}) {
        const auto code = compile(variant, entry);
        D3D12_COMPUTE_PIPELINE_STATE_DESC pipeline{};
        pipeline.pRootSignature = gpu.root.Get();
        pipeline.CS = {code->GetBufferPointer(), code->GetBufferSize()};
        check(gpu.device->CreateComputePipelineState(&pipeline, IID_PPV_ARGS(pipeline_out->GetAddressOf())), "Pipeline");
    }
}

ComPtr<ID3D12Resource> texture(Gpu& gpu, std::uint32_t width, std::uint32_t height, DXGI_FORMAT format,
    D3D12_RESOURCE_FLAGS flags, D3D12_RESOURCE_STATES state) {
    D3D12_HEAP_PROPERTIES heap{D3D12_HEAP_TYPE_DEFAULT};
    D3D12_RESOURCE_DESC desc{};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    desc.Width = width; desc.Height = height; desc.DepthOrArraySize = 1U; desc.MipLevels = 1U;
    desc.Format = format; desc.SampleDesc.Count = 1U; desc.Flags = flags;
    ComPtr<ID3D12Resource> resource;
    check(gpu.device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, state, nullptr,
        IID_PPV_ARGS(&resource)), "Texture");
    return resource;
}
ComPtr<ID3D12Resource> buffer(Gpu& gpu, std::uint64_t size, D3D12_HEAP_TYPE type) {
    D3D12_HEAP_PROPERTIES heap{type};
    D3D12_RESOURCE_DESC desc{};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    desc.Width = size; desc.Height = 1U; desc.DepthOrArraySize = 1U; desc.MipLevels = 1U;
    desc.SampleDesc.Count = 1U; desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    ComPtr<ID3D12Resource> resource;
    check(gpu.device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc,
        type == D3D12_HEAP_TYPE_UPLOAD ? D3D12_RESOURCE_STATE_GENERIC_READ : D3D12_RESOURCE_STATE_COPY_DEST,
        nullptr, IID_PPV_ARGS(&resource)), "Buffer");
    return resource;
}
void barrier(ID3D12GraphicsCommandList* list, ID3D12Resource* resource, D3D12_RESOURCE_STATES before,
    D3D12_RESOURCE_STATES after) {
    D3D12_RESOURCE_BARRIER value{};
    value.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    value.Transition = {resource, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, before, after};
    list->ResourceBarrier(1U, &value);
}

void upload(Gpu& gpu, ID3D12Resource* destination, const std::vector<std::uint16_t>& texels) {
    const auto desc = destination->GetDesc();
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{};
    UINT64 total{};
    gpu.device->GetCopyableFootprints(&desc, 0U, 1U, 0U, &footprint, nullptr, nullptr, &total);
    auto staging = buffer(gpu, total, D3D12_HEAP_TYPE_UPLOAD);
    std::uint8_t* mapped{};
    check(staging->Map(0U, nullptr, reinterpret_cast<void**>(&mapped)), "Map upload");
    const auto width = static_cast<std::size_t>(desc.Width);
    for (std::uint32_t y = 0; y < desc.Height; ++y)
        std::memcpy(mapped + footprint.Offset + static_cast<std::size_t>(y) * footprint.Footprint.RowPitch,
            texels.data() + y * width * 4U, width * 8U);
    staging->Unmap(0U, nullptr);
    D3D12_TEXTURE_COPY_LOCATION to{destination, D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX};
    D3D12_TEXTURE_COPY_LOCATION from{staging.Get(), D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT};
    from.PlacedFootprint = footprint;
    barrier(gpu.list.Get(), destination, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COPY_DEST);
    gpu.list->CopyTextureRegion(&to, 0U, 0U, 0U, &from, nullptr);
    barrier(gpu.list.Get(), destination, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    gpu.submit_and_wait();
}

std::vector<float> readback(Gpu& gpu, ID3D12Resource* source) {
    const auto desc = source->GetDesc();
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{};
    UINT64 total{};
    gpu.device->GetCopyableFootprints(&desc, 0U, 1U, 0U, &footprint, nullptr, nullptr, &total);
    auto staging = buffer(gpu, total, D3D12_HEAP_TYPE_READBACK);
    D3D12_TEXTURE_COPY_LOCATION from{source, D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX};
    D3D12_TEXTURE_COPY_LOCATION to{staging.Get(), D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT};
    to.PlacedFootprint = footprint;
    barrier(gpu.list.Get(), source, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE);
    gpu.list->CopyTextureRegion(&to, 0U, 0U, 0U, &from, nullptr);
    barrier(gpu.list.Get(), source, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    gpu.submit_and_wait();
    const auto width = static_cast<std::size_t>(desc.Width);
    std::vector<float> values(width * desc.Height * 4U);
    std::uint8_t* mapped{};
    check(staging->Map(0U, nullptr, reinterpret_cast<void**>(&mapped)), "Map readback");
    for (std::uint32_t y = 0; y < desc.Height; ++y)
        std::memcpy(values.data() + y * width * 4U,
            mapped + footprint.Offset + static_cast<std::size_t>(y) * footprint.Footprint.RowPitch, width * 16U);
    staging->Unmap(0U, nullptr);
    return values;
}

enum class Pattern { random, checker, stripes, gradient, tiny, saturated, count };
const char* pattern_name(Pattern pattern) {
    constexpr const char* names[]{"random", "checker", "stripes", "gradient", "tiny", "saturated"};
    return names[static_cast<int>(pattern)];
}
std::vector<std::uint16_t> fill(std::uint32_t width, std::uint32_t height, Pattern pattern, float scale,
    std::mt19937& random) {
    std::uniform_real_distribution<float> unit(0.0F, 1.0F);
    std::vector<std::uint16_t> texels(static_cast<std::size_t>(width) * height * 4U);
    for (std::uint32_t y = 0; y < height; ++y)
        for (std::uint32_t x = 0; x < width; ++x)
            for (std::uint32_t c = 0; c < 4U; ++c) {
                float value{};
                switch (pattern) {
                case Pattern::random: value = unit(random); break;
                case Pattern::checker: value = ((x + y + c) & 1U) ? 1.0F : 0.0F; break;
                case Pattern::stripes: value = ((x / 3U + c) & 1U) ? 1.0F : 0.0F; break;
                case Pattern::gradient: value = static_cast<float>(x * 4U + c) / static_cast<float>(width * 4U); break;
                case Pattern::tiny: value = unit(random) * 1.0e-4F; break;
                case Pattern::saturated: value = ((x ^ y) & 2U) ? 1.0F : unit(random) * 0.01F; break;
                case Pattern::count: break;
                }
                texels[(static_cast<std::size_t>(y) * width + x) * 4U + c] = to_half(value * scale);
            }
    return texels;
}

// The brightness match state as dlss_nr.cpp creates it: 16 bytes, UAV, zero, COMMON.
ComPtr<ID3D12Resource> match_state(Gpu& gpu) {
    D3D12_HEAP_PROPERTIES heap{D3D12_HEAP_TYPE_DEFAULT};
    D3D12_RESOURCE_DESC desc{};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    desc.Width = 16U; desc.Height = 1U; desc.DepthOrArraySize = 1U; desc.MipLevels = 1U;
    desc.SampleDesc.Count = 1U; desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
    ComPtr<ID3D12Resource> resource;
    check(gpu.device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_COMMON,
        nullptr, IID_PPV_ARGS(&resource)), "Match state");
    return resource;
}

// One codec dispatch: t0-t2 and u0-u2 as in dlss_nr.cpp (encode: game colour -> original copy, proxy;
// decode: original copy, proxy, neural -> game colour; u2 the brightness match state).
struct Binding {
    ComPtr<ID3D12DescriptorHeap> heap, cpu_heap;
    std::vector<ID3D12Resource*> uavs;
    ComPtr<ID3D12Resource> state;
    std::shared_ptr<cheeky::dcsvr::DcsNrExposure> exposure;  // u3, the game's exposure (NrGameExposure)
};
Binding bind(Gpu& gpu, std::initializer_list<ID3D12Resource*> srvs, std::initializer_list<ID3D12Resource*> uavs,
    ComPtr<ID3D12Resource> state = nullptr) {
    Binding b;
    b.state = state ? state : match_state(gpu);
    D3D12_DESCRIPTOR_HEAP_DESC heap{D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, 6U, D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE};
    check(gpu.device->CreateDescriptorHeap(&heap, IID_PPV_ARGS(&b.heap)), "Descriptor heap");
    D3D12_DESCRIPTOR_HEAP_DESC cpu{D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, 2U, D3D12_DESCRIPTOR_HEAP_FLAG_NONE};
    check(gpu.device->CreateDescriptorHeap(&cpu, IID_PPV_ARGS(&b.cpu_heap)), "CPU heap");
    const auto step = gpu.device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    auto handle = b.heap->GetCPUDescriptorHandleForHeapStart();
    D3D12_SHADER_RESOURCE_VIEW_DESC srv{};
    srv.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
    srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    srv.Texture2D.MipLevels = 1U;
    for (auto* resource : srvs) { gpu.device->CreateShaderResourceView(resource, &srv, handle); handle.ptr += step; }
    D3D12_UNORDERED_ACCESS_VIEW_DESC uav{};
    uav.Format = DXGI_FORMAT_R32G32B32A32_FLOAT;
    uav.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
    auto cpu_handle = b.cpu_heap->GetCPUDescriptorHandleForHeapStart();
    for (auto* resource : uavs) {
        gpu.device->CreateUnorderedAccessView(resource, nullptr, &uav, handle);
        gpu.device->CreateUnorderedAccessView(resource, nullptr, &uav, cpu_handle);
        handle.ptr += step; cpu_handle.ptr += step;
        b.uavs.push_back(resource);
    }
    D3D12_UNORDERED_ACCESS_VIEW_DESC state_uav{};
    state_uav.Format = DXGI_FORMAT_R32_TYPELESS;
    state_uav.ViewDimension = D3D12_UAV_DIMENSION_BUFFER;
    state_uav.Buffer.NumElements = 4U;
    state_uav.Buffer.Flags = D3D12_BUFFER_UAV_FLAG_RAW;
    gpu.device->CreateUnorderedAccessView(b.state.Get(), nullptr, &state_uav, handle);
    return b;
}
void record(Gpu& gpu, Binding& b, ID3D12PipelineState* pipeline, const CodecConstants& constants,
    std::uint32_t dispatch_width, std::uint32_t dispatch_height) {
    ID3D12DescriptorHeap* heaps[]{b.heap.Get()};
    gpu.list->SetDescriptorHeaps(1U, heaps);
    gpu.list->SetComputeRootSignature(gpu.root.Get());
    gpu.list->SetPipelineState(pipeline);
    const auto step = gpu.device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    auto handle = b.heap->GetGPUDescriptorHandleForHeapStart();
    gpu.list->SetComputeRootDescriptorTable(0U, handle);
    handle.ptr += 3U * step;
    gpu.list->SetComputeRootDescriptorTable(1U, handle);
    gpu.list->SetComputeRoot32BitConstants(2U, 44U, &constants, 0U);
    gpu.list->SetComputeRootUnorderedAccessView(3U,
        (b.exposure ? b.exposure->state.Get() : b.state.Get())->GetGPUVirtualAddress());
    gpu.list->Dispatch((dispatch_width + 15U) / 16U, (dispatch_height + 15U) / 16U, 1U);
}
std::vector<std::vector<float>> run(Gpu& gpu, Binding& b, ID3D12PipelineState* pipeline, const CodecConstants& constants,
    std::uint32_t dispatch_width, std::uint32_t dispatch_height) {
    // A sentinel first, so a texel a variant skipped cannot match by accident.
    const float sentinel[4]{-7.0F, -7.0F, -7.0F, -7.0F};
    ID3D12DescriptorHeap* heaps[]{b.heap.Get()};
    gpu.list->SetDescriptorHeaps(1U, heaps);
    const auto step = gpu.device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    for (std::size_t i = 0; i < b.uavs.size(); ++i) {
        auto shader_visible = b.heap->GetGPUDescriptorHandleForHeapStart();
        shader_visible.ptr += (3U + i) * step;
        auto cpu = b.cpu_heap->GetCPUDescriptorHandleForHeapStart();
        cpu.ptr += i * step;
        gpu.list->ClearUnorderedAccessViewFloat(shader_visible, cpu, b.uavs[i], sentinel, 0U, nullptr);
        D3D12_RESOURCE_BARRIER uav_barrier{};
        uav_barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
        uav_barrier.UAV.pResource = b.uavs[i];
        gpu.list->ResourceBarrier(1U, &uav_barrier);
    }
    record(gpu, b, pipeline, constants, dispatch_width, dispatch_height);
    gpu.submit_and_wait();
    std::vector<std::vector<float>> outputs;
    for (auto* resource : b.uavs) outputs.push_back(readback(gpu, resource));
    return outputs;
}

struct Difference {
    double max_abs{}, max_ulps{}, max_abs_unit{};
    double max_tolerance{}; // per value min(fp16 ULPs, |d| x 1023): <= 1 is within 1 ULP or 1/1023
    std::size_t differing{};
};
Difference compare(const std::vector<float>& reference, const std::vector<float>& candidate) {
    Difference result;
    require(reference.size() == candidate.size(), "Output sizes differ");
    for (std::size_t i = 0; i < reference.size(); ++i) {
        if (std::memcmp(&reference[i], &candidate[i], sizeof(float)) == 0) continue;
        ++result.differing;
        require(std::isfinite(reference[i]) && std::isfinite(candidate[i]), "Non-finite decode output");
        const double difference = std::fabs(static_cast<double>(reference[i]) - candidate[i]);
        result.max_abs = std::max(result.max_abs, difference);
        result.max_ulps = std::max(result.max_ulps, difference / half_ulp(reference[i]));
        result.max_tolerance = std::max(result.max_tolerance,
            std::min(difference / half_ulp(reference[i]), difference * 1023.0));
        if (std::fabs(reference[i]) <= 1.0F) result.max_abs_unit = std::max(result.max_abs_unit, difference);
    }
    return result;
}

double time_ms(Gpu& gpu, Binding& b, ID3D12PipelineState* pipeline, const CodecConstants& constants,
    std::uint32_t dispatch_width, std::uint32_t dispatch_height) {
    D3D12_QUERY_HEAP_DESC query_desc{D3D12_QUERY_HEAP_TYPE_TIMESTAMP, 2U, 0U};
    ComPtr<ID3D12QueryHeap> queries;
    check(gpu.device->CreateQueryHeap(&query_desc, IID_PPV_ARGS(&queries)), "Query heap");
    auto results = buffer(gpu, 16U, D3D12_HEAP_TYPE_READBACK);
    std::uint64_t frequency{};
    check(gpu.queue->GetTimestampFrequency(&frequency), "Timestamp frequency");
    std::vector<double> samples;
    for (int iteration = 0; iteration < 61; ++iteration) {
        gpu.list->EndQuery(queries.Get(), D3D12_QUERY_TYPE_TIMESTAMP, 0U);
        record(gpu, b, pipeline, constants, dispatch_width, dispatch_height);
        gpu.list->EndQuery(queries.Get(), D3D12_QUERY_TYPE_TIMESTAMP, 1U);
        gpu.list->ResolveQueryData(queries.Get(), D3D12_QUERY_TYPE_TIMESTAMP, 0U, 2U, results.Get(), 0U);
        gpu.submit_and_wait();
        std::uint64_t* ticks{};
        check(results->Map(0U, nullptr, reinterpret_cast<void**>(&ticks)), "Map timestamps");
        if (iteration > 0) samples.push_back(static_cast<double>(ticks[1] - ticks[0]) * 1000.0 / static_cast<double>(frequency));
        results->Unmap(0U, nullptr);
    }
    std::sort(samples.begin(), samples.end());
    return samples[samples.size() / 2U];
}

Gpu make_gpu(IDXGIAdapter1* adapter, bool hardware, bool sampled) {
    Gpu gpu;
    gpu.hardware = hardware;
    DXGI_ADAPTER_DESC1 desc{};
    adapter->GetDesc1(&desc);
    char name[128]{};
    WideCharToMultiByte(CP_UTF8, 0, desc.Description, -1, name, sizeof(name) - 1, nullptr, nullptr);
    gpu.name = name;
    check(D3D12CreateDevice(adapter, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&gpu.device)), "D3D12CreateDevice");
    D3D12_COMMAND_QUEUE_DESC queue{};
    check(gpu.device->CreateCommandQueue(&queue, IID_PPV_ARGS(&gpu.queue)), "Queue");
    check(gpu.device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&gpu.allocator)), "Allocator");
    check(gpu.device->CreateCommandList(0U, D3D12_COMMAND_LIST_TYPE_DIRECT, gpu.allocator.Get(), nullptr,
        IID_PPV_ARGS(&gpu.list)), "List");
    check(gpu.device->CreateFence(0U, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&gpu.fence)), "Fence");
    gpu.event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    create_pipelines(gpu, sampled);
    return gpu;
}

int run_adapter(Gpu& gpu, bool sampled) {
    std::printf("Adapter: %s%s\n", gpu.name.c_str(), gpu.hardware ? "" : " (WARP)");
    std::mt19937 random(1234U);
    const auto srv = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
    const auto uav = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
    const auto fp16 = DXGI_FORMAT_R16G16B16A16_FLOAT, fp32 = DXGI_FORMAT_R32G32B32A32_FLOAT;
    const auto writable = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
    // Region -> working size: scale 1, 0.75 exact (multiple of 4), 0.75 inexact, the 32-texel floor (upsampling),
    // a narrow region, and a full focus view on hardware.
    std::vector<std::pair<std::uint32_t, std::uint32_t>> sizes{{192U, 192U}, {256U, 192U}, {257U, 193U},
        {253U, 190U}, {40U, 32U}, {24U, 32U}, {100U, 33U}};
    if (gpu.hardware) sizes.push_back({1764U, 1323U});
    int failures{};
    Difference sampled_worst, sampled_worst_exact_ratio;
    for (const auto& [region, proxy] : sizes) {
        // The game's colour is larger than the region, which starts at an offset (the encode's sub-rectangle).
        const std::uint32_t base_x = 7U, base_y = 3U, game_width = region + 16U, game_height = region + 8U;
        auto game = texture(gpu, game_width, game_height, fp16, D3D12_RESOURCE_FLAG_NONE, srv);
        auto original = texture(gpu, region, region, fp16, D3D12_RESOURCE_FLAG_NONE, srv);
        auto proxy_texture = texture(gpu, proxy, proxy, fp16, D3D12_RESOURCE_FLAG_NONE, srv);
        auto neural = texture(gpu, proxy, proxy, fp16, D3D12_RESOURCE_FLAG_NONE, srv);
        auto copy_out = texture(gpu, region, region, fp32, writable, uav);
        auto proxy_out = texture(gpu, proxy, proxy, fp32, writable, uav);
        auto decoded = texture(gpu, region, region, fp32, writable, uav);
        auto encode = bind(gpu, {game.Get(), game.Get(), game.Get()}, {copy_out.Get(), proxy_out.Get()});
        auto decode = bind(gpu, {original.Get(), proxy_texture.Get(), neural.Get()}, {decoded.Get(), decoded.Get()});
        for (int p = 0; p < static_cast<int>(Pattern::count); ++p) {
            const auto pattern = static_cast<Pattern>(p);
            upload(gpu, game.Get(), fill(game_width, game_height, pattern, 64.0F, random));
            upload(gpu, proxy_texture.Get(), fill(proxy, proxy, pattern, 1.0F, random));
            upload(gpu, neural.Get(), fill(proxy, proxy, pattern == Pattern::checker ? Pattern::stripes : pattern, 1.0F, random));
            for (const bool hdr : {false, true}) {
                CodecConstants constants{};
                constants.size[0] = constants.size[1] = region;
                constants.source_size[0] = constants.source_size[1] = region;
                constants.source_base[0] = base_x; constants.source_base[1] = base_y;
                constants.proxy_size[0] = constants.proxy_size[1] = proxy;
                constants.paper_white_scale = hdr ? 2.5F : 1.0F;
                constants.transfer_strength = constants.color_strength = 1.0F;
                constants.hdr_mode = hdr ? 1U : 0U;
                constants.region_size[0] = constants.region_size[1] = region;
                constants.foveation_width = constants.foveation_height = 1.0F;
                constants.foveation_roundness = 1.0F;
                // Encode (it ignores the HDR flag for its copy, not for its proxy).
                const auto dispatch = std::max(region, proxy);
                const auto encode_shipped = run(gpu, encode, gpu.pipelines[0][0].Get(), constants, dispatch, dispatch);
                const auto encode_upstream = run(gpu, encode, gpu.pipelines[1][0].Get(), constants, dispatch, dispatch);
                for (std::size_t i = 0; i < 2U; ++i) {
                    const auto difference = compare(encode_upstream[i], encode_shipped[i]);
                    if (difference.differing) {
                        std::printf("  FAIL encode region=%u working=%u %s %s output%zu: %zu values differ (max|d|=%.3g)\n",
                            region, proxy, hdr ? "HDR" : "SDR", pattern_name(pattern), i, difference.differing, difference.max_abs);
                        ++failures;
                    }
                }
                // Decode, over an original from the same pattern family (scene-referred up to 64 in HDR).
                upload(gpu, original.Get(), fill(region, region, Pattern::random, hdr ? 64.0F : 1.0F, random));
                for (const float feather : {0.0F, 0.45F}) {
                    constants.source_base[0] = constants.source_base[1] = 0U;
                    constants.foveation_feather = feather;
                    const auto decode_shipped = run(gpu, decode, gpu.pipelines[0][1].Get(), constants, dispatch, dispatch);
                    const auto decode_upstream = run(gpu, decode, gpu.pipelines[1][1].Get(), constants, dispatch, dispatch);
                    // Brightness match off (MatchMode 0): the same bits as the decode before the match existed.
                    const auto decode_before = run(gpu, decode, gpu.decode_before_match.Get(), constants, dispatch, dispatch);
                    if (std::memcmp(decode_before[0].data(), decode_shipped[0].data(), decode_before[0].size() * sizeof(float)) != 0) {
                        std::printf("  FAIL decode region=%u working=%u %s %s feather=%.2f: match off differs from the decode "
                            "before the match\n", region, proxy, hdr ? "HDR" : "SDR", pattern_name(pattern), feather);
                        ++failures;
                    }
                    const auto difference = compare(decode_upstream[0], decode_shipped[0]);
                    for (const float value : decode_shipped[0]) require(value != -7.0F, "Decode skipped a pixel");
                    // At working scale 1 the shipped decode reads the texel itself; upstream's position math
                    // ((x + 0.5) * P / R - 0.5 with the GPU's approximate division) can leave a fraction of a few
                    // 1e-7 there and blend that much of the neighbour. Each within 1 fp16 ULP or 1/1023; else bit-identical.
                    if (region == proxy && difference.differing && difference.max_tolerance <= 1.0) {
                        std::printf("  decode region=%u working=%u (scale 1) %s %s: %zu values differ by max|d|=%.3g "
                            "(%.4f/1023), each within 1 fp16 ULP or 1/1023 of upstream's near-zero-weight blend\n",
                            region, proxy, hdr ? "HDR" : "SDR", pattern_name(pattern), difference.differing,
                            difference.max_abs, difference.max_abs * 1023.0);
                    } else if (difference.differing) {
                        std::printf("  FAIL decode region=%u working=%u %s %s feather=%.2f: %zu values differ (max|d|=%.3g)\n",
                            region, proxy, hdr ? "HDR" : "SDR", pattern_name(pattern), feather, difference.differing,
                            difference.max_abs);
                        ++failures;
                    }
                    if (!sampled) continue;
                    const auto decode_sampled = run(gpu, decode, gpu.pipelines[2][1].Get(), constants, dispatch, dispatch);
                    const auto probe = compare(decode_upstream[0], decode_sampled[0]);
                    auto& worst = region * 3U == proxy * 4U ? sampled_worst_exact_ratio : sampled_worst;
                    worst.max_abs = std::max(worst.max_abs, probe.max_abs);
                    worst.max_ulps = std::max(worst.max_ulps, probe.max_ulps);
                    worst.max_abs_unit = std::max(worst.max_abs_unit, probe.max_abs_unit);
                    worst.differing += probe.differing;
                }
            }
        }
        if (gpu.hardware && region == 1764U) {
            CodecConstants constants{};
            constants.size[0] = constants.size[1] = constants.source_size[0] = constants.source_size[1] = region;
            constants.proxy_size[0] = constants.proxy_size[1] = proxy;
            constants.paper_white_scale = 2.5F; constants.transfer_strength = constants.color_strength = 1.0F;
            constants.hdr_mode = 1U;
            constants.region_size[0] = constants.region_size[1] = region;
            constants.foveation_width = constants.foveation_height = 1.0F;
            constants.foveation_roundness = 1.0F; constants.foveation_feather = 0.45F;
            const auto dispatch = std::max(region, proxy);
            // A warm-up, then alternating rounds, so clock changes show up instead of favouring one variant.
            static_cast<void>(time_ms(gpu, decode, gpu.pipelines[1][1].Get(), constants, dispatch, dispatch));
            for (int round = 0; round < 3; ++round) {
                const double encode_upstream = time_ms(gpu, encode, gpu.pipelines[1][0].Get(), constants, dispatch, dispatch);
                const double encode_shipped = time_ms(gpu, encode, gpu.pipelines[0][0].Get(), constants, dispatch, dispatch);
                const double decode_upstream = time_ms(gpu, decode, gpu.pipelines[1][1].Get(), constants, dispatch, dispatch);
                const double decode_shipped = time_ms(gpu, decode, gpu.pipelines[0][1].Get(), constants, dispatch, dispatch);
                const double decode_sampled = sampled
                    ? time_ms(gpu, decode, gpu.pipelines[2][1].Get(), constants, dispatch, dispatch) : 0.0;
                std::printf("  GPU time 1764x1764, working 1323x1323, round %d (median of 60): encode upstream %.4f ms, "
                    "shipped %.4f ms; decode upstream %.4f ms, shipped %.4f ms", round, encode_upstream, encode_shipped,
                    decode_upstream, decode_shipped);
                if (sampled) std::printf(", filtered fetch %.4f ms", decode_sampled);
                std::printf("\n");
            }
        }
    }
    if (sampled) {
        std::printf("  filtered-fetch decode vs four loads, 0.75 exact ratios: max|d|=%.3g, values<=1: %.3g (%.2f/1023), %.2f fp16 ULP\n",
            sampled_worst_exact_ratio.max_abs, sampled_worst_exact_ratio.max_abs_unit,
            sampled_worst_exact_ratio.max_abs_unit * 1023.0, sampled_worst_exact_ratio.max_ulps);
        std::printf("  filtered-fetch decode vs four loads, other ratios: max|d|=%.3g, values<=1: %.3g (%.2f/1023), %.2f fp16 ULP\n",
            sampled_worst.max_abs, sampled_worst.max_abs_unit, sampled_worst.max_abs_unit * 1023.0, sampled_worst.max_ulps);
    }
    return failures;
}

// ---- Brightness match (MatchMain, NrBrightnessMatch): synthetic frames whose DLSS 5 output is darker by a known gain.
float srgb_encode(float value) {
    value = std::clamp(value, 0.0F, 1.0F);
    return value <= 0.0031308F ? 12.92F * value : 1.055F * std::pow(value, 1.0F / 2.4F) - 0.055F;
}
std::array<float, 4> read_state(Gpu& gpu, ID3D12Resource* state) {
    auto staging = buffer(gpu, 16U, D3D12_HEAP_TYPE_READBACK);
    gpu.list->CopyBufferRegion(staging.Get(), 0U, state, 0U, 16U);
    gpu.submit_and_wait();
    std::array<float, 4> values{};
    void* mapped{};
    check(staging->Map(0U, nullptr, &mapped), "Map state");
    std::memcpy(values.data(), mapped, 16U);
    staging->Unmap(0U, nullptr);
    return values;
}
struct MatchFrame {
    std::uint32_t region{}, proxy{};
    ComPtr<ID3D12Resource> original, proxy_texture, neural, decoded;
    Binding binding;
    std::vector<float> original_values;  // what was uploaded, before fp16 rounding
};
MatchFrame match_frame(Gpu& gpu, std::uint32_t region, std::uint32_t proxy) {
    MatchFrame f;
    f.region = region; f.proxy = proxy;
    const auto srv = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
    const auto fp16 = DXGI_FORMAT_R16G16B16A16_FLOAT;
    f.original = texture(gpu, region, region, fp16, D3D12_RESOURCE_FLAG_NONE, srv);
    f.proxy_texture = texture(gpu, proxy, proxy, fp16, D3D12_RESOURCE_FLAG_NONE, srv);
    f.neural = texture(gpu, proxy, proxy, fp16, D3D12_RESOURCE_FLAG_NONE, srv);
    f.decoded = texture(gpu, region, region, DXGI_FORMAT_R32G32B32A32_FLOAT, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS,
        D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    f.binding = bind(gpu, {f.original.Get(), f.proxy_texture.Get(), f.neural.Get()}, {f.decoded.Get(), f.decoded.Get()});
    return f;
}
CodecConstants match_constants(const MatchFrame& f, bool hdr, std::uint32_t mode, std::uint32_t flags) {
    CodecConstants c{};
    c.size[0] = c.size[1] = c.source_size[0] = c.source_size[1] = f.region;
    c.proxy_size[0] = c.proxy_size[1] = f.proxy;
    c.paper_white_scale = hdr ? 2.5F : 1.0F;
    c.transfer_strength = c.color_strength = 1.0F;
    c.hdr_mode = hdr ? 1U : 0U;
    c.region_size[0] = c.region_size[1] = f.region;
    c.foveation_width = c.foveation_height = 1.0F;
    c.foveation_roundness = 1.0F; c.foveation_feather = 0.45F;  // round, the default 0.45 edge fade
    c.padding[0] = mode; c.padding[1] = flags;
    return c;
}
// A scene: smooth light-to-dark structure with fine detail, linear 0.04..0.9 of paper white (per channel).
float scene(std::uint32_t x, std::uint32_t y, std::uint32_t c, std::uint32_t size, std::mt19937& random) {
    std::uniform_real_distribution<float> unit(0.0F, 1.0F);
    const float u = (x + 0.5F) / size, v = (y + 0.5F) / size;
    const float base = 0.45F + 0.3F * std::sin(6.0F * u + 1.3F * c) * std::cos(4.0F * v - 0.7F * c);
    return std::clamp(base + 0.04F * (unit(random) - 0.5F), 0.04F, 0.9F);
}
// Uploads the original and the codec inputs of a DLSS 5 frame whose output is the input times `gain` per channel
// (HDR: proxy and neural sRGB-encoded as the encode and the model write them). `black` = an all-black frame.
void upload_scene(Gpu& gpu, MatchFrame& f, bool hdr, std::array<float, 3> gain, std::uint32_t seed, bool black = false) {
    std::mt19937 random(seed);
    const float paper = hdr ? 2.5F : 1.0F;
    std::vector<float> linear(static_cast<std::size_t>(f.region) * f.region * 4U);
    for (std::uint32_t y = 0; y < f.region; ++y)
        for (std::uint32_t x = 0; x < f.region; ++x)
            for (std::uint32_t c = 0; c < 4U; ++c)
                linear[(static_cast<std::size_t>(y) * f.region + x) * 4U + c] = c == 3U ? 1.0F : black ? 0.0F : scene(x, y, c, f.region, random);
    std::vector<std::uint16_t> original(linear.size()), proxy(static_cast<std::size_t>(f.proxy) * f.proxy * 4U), neural(proxy.size());
    f.original_values.resize(linear.size());
    for (std::size_t i = 0; i < linear.size(); ++i) {
        f.original_values[i] = linear[i] * (i % 4U == 3U ? 1.0F : paper);
        original[i] = to_half(f.original_values[i]);
    }
    // The proxy at its own size: the scene's nearest texel (the codec's bilinear reads it back exactly at scale 1).
    for (std::uint32_t y = 0; y < f.proxy; ++y)
        for (std::uint32_t x = 0; x < f.proxy; ++x)
            for (std::uint32_t c = 0; c < 4U; ++c) {
                const auto sx = std::min(f.region - 1U, (x * f.region + f.region / 2U) / f.proxy);
                const auto sy = std::min(f.region - 1U, (y * f.region + f.region / 2U) / f.proxy);
                const float value = linear[(static_cast<std::size_t>(sy) * f.region + sx) * 4U + c];
                const auto at = (static_cast<std::size_t>(y) * f.proxy + x) * 4U + c;
                if (c == 3U) { proxy[at] = neural[at] = to_half(1.0F); continue; }
                proxy[at] = to_half(hdr ? srgb_encode(value) : value);
                neural[at] = to_half(hdr ? srgb_encode(value * gain[c]) : value * gain[c]);
            }
    upload(gpu, f.original.Get(), original);
    upload(gpu, f.proxy_texture.Get(), proxy);
    upload(gpu, f.neural.Get(), neural);
}
// One frame as dlss_nr.cpp records it: the match (one group), a UAV barrier on the state, the decode.
void run_match_frame(Gpu& gpu, MatchFrame& f, const CodecConstants& constants, bool match = true) {
    if (match) {
        record(gpu, f.binding, gpu.match.Get(), constants, 1U, 1U);
        D3D12_RESOURCE_BARRIER uav_barrier{};
        uav_barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
        uav_barrier.UAV.pResource = f.binding.state.Get();
        gpu.list->ResourceBarrier(1U, &uav_barrier);
    }
    record(gpu, f.binding, gpu.pipelines[0][1].Get(), constants, f.region, f.region);
    gpu.submit_and_wait();
}
// Mean output / input (luminance, or one channel) over the fully weighted core (distance <= 0.5 of the round region).
double core_ratio(const MatchFrame& f, const std::vector<float>& decoded, Gpu&, int channel = -1) {
    const auto& original = f.original_values;
    double in{}, out{};
    for (std::uint32_t y = 0; y < f.region; ++y)
        for (std::uint32_t x = 0; x < f.region; ++x) {
            const double dx = 2.0 * (x + 0.5) / f.region - 1.0, dy = 2.0 * (y + 0.5) / f.region - 1.0;
            if (dx * dx + dy * dy > 0.25) continue;
            const auto at = (static_cast<std::size_t>(y) * f.region + x) * 4U;
            const auto value = [&](const std::vector<float>& image) {
                return channel >= 0 ? static_cast<double>(image[at + channel])
                    : 0.2126 * image[at] + 0.7152 * image[at + 1] + 0.0722 * image[at + 2]; };
            in += value(original); out += value(decoded);
        }
    return out / in;
}

int run_match_tests(Gpu& gpu) {
    std::printf("Brightness match on %s%s\n", gpu.name.c_str(), gpu.hardware ? "" : " (WARP)");
    int failures{};
    const auto expect = [&](bool ok, const std::string& what) {
        std::printf("  %s %s\n", ok ? "pass" : "FAIL", what.c_str());
        if (!ok) ++failures;
    };
    char text[256]{};
    // 1. A focus darker by a known gain is brought back within 0.5 % (luminance mode, SDR and HDR, scale 1 and 0.75).
    for (const bool hdr : {false, true})
        for (const auto [region, proxy] : {std::pair{256U, 256U}, std::pair{256U, 192U}})
            for (const float k : {0.95F, 0.97F, 1.04F}) {
                auto f = match_frame(gpu, region, proxy);
                upload_scene(gpu, f, hdr, {k, k, k}, 7U);
                run_match_frame(gpu, f, match_constants(f, hdr, 0U, 0U), false);
                const double off = core_ratio(f, readback(gpu, f.decoded.Get()), gpu);
                run_match_frame(gpu, f, match_constants(f, hdr, 1U, 0U));
                const auto state = read_state(gpu, f.binding.state.Get());
                const double on = core_ratio(f, readback(gpu, f.decoded.Get()), gpu);
                std::snprintf(text, sizeof(text), "%s %ux%u working %u, output x%.2f: disc %.4f -> %.4f, gain %.4f (1/k %.4f)",
                    hdr ? "HDR" : "SDR", region, region, proxy, k, off, on, state[0], 1.0 / k);
                expect(std::fabs(on - 1.0) <= 0.005 && std::fabs(state[0] * k - 1.0) <= 0.005 &&
                    state[0] == state[1] && state[1] == state[2], text);
            }
    // 2. Equal brightness: no change. SDR at scale 1 the gain is exactly 1 and the output the decode's own bits.
    for (const bool hdr : {false, true}) {
        auto f = match_frame(gpu, 256U, 256U);
        upload_scene(gpu, f, hdr, {1.0F, 1.0F, 1.0F}, 11U);
        run_match_frame(gpu, f, match_constants(f, hdr, 0U, 0U), false);
        const auto off = readback(gpu, f.decoded.Get());
        run_match_frame(gpu, f, match_constants(f, hdr, 1U, 0U));
        const auto on = readback(gpu, f.decoded.Get());
        const auto state = read_state(gpu, f.binding.state.Get());
        const bool same = std::memcmp(off.data(), on.data(), off.size() * sizeof(float)) == 0;
        std::snprintf(text, sizeof(text), "%s equal brightness: gain %.7f, output %s", hdr ? "HDR" : "SDR", state[0],
            same ? "bit-identical" : "changed");
        expect(hdr ? std::fabs(state[0] - 1.0F) <= 0.0005F && std::fabs(core_ratio(f, on, gpu) - 1.0) <= 0.0005
                   : state[0] == 1.0F && same, text);
    }
    // 3. Bounded: a far darker or brighter output only gets 1.1 / 0.9.
    for (const float k : {0.7F, 1.4F}) {
        auto f = match_frame(gpu, 256U, 256U);
        upload_scene(gpu, f, false, {k, k, k}, 13U);
        run_match_frame(gpu, f, match_constants(f, false, 1U, 0U));
        const auto state = read_state(gpu, f.binding.state.Get());
        const float bound = k < 1.0F ? 1.1F : 0.9F;
        std::snprintf(text, sizeof(text), "output x%.2f: gain %.6f, bounded at %.1f", k, state[0], bound);
        expect(std::fabs(state[0] - bound) <= 1e-6F, text);
    }
    // 4. Over time: steady, a slow change glides at the rate (no overshoot), a black frame keeps the gain, a cut with an
    //    NR history reset snaps, mode 0 ignores a valid state.
    {
        auto f = match_frame(gpu, 256U, 256U);
        upload_scene(gpu, f, false, {0.95F, 0.95F, 0.95F}, 17U);
        run_match_frame(gpu, f, match_constants(f, false, 1U, 0U));
        const float first = read_state(gpu, f.binding.state.Get())[0];
        float steady_step{};
        for (int i = 0; i < 20; ++i) {
            run_match_frame(gpu, f, match_constants(f, false, 1U, 0U));
            steady_step = std::max(steady_step, std::fabs(read_state(gpu, f.binding.state.Get())[0] - first));
        }
        std::snprintf(text, sizeof(text), "steady scene, 20 frames: gain %.5f, largest change %.2g", first, steady_step);
        expect(steady_step <= 1e-6F, text);
        // The scene's DLSS 5 output turns 0.97 without a reset: 0.05 of the way per frame, monotonic.
        upload_scene(gpu, f, false, {0.97F, 0.97F, 0.97F}, 17U);
        run_match_frame(gpu, f, match_constants(f, false, 1U, 0U));
        const float target = read_state(gpu, f.binding.state.Get())[0];  // after one step
        float previous = target, worst_step{};
        bool monotonic = true;
        for (int i = 0; i < 60; ++i) {
            run_match_frame(gpu, f, match_constants(f, false, 1U, 0U));
            const float gain = read_state(gpu, f.binding.state.Get())[0];
            monotonic = monotonic && gain <= previous && gain >= 1.0F / 0.97F - 0.0002F;
            worst_step = std::max(worst_step, previous - gain);
            previous = gain;
        }
        std::snprintf(text, sizeof(text), "slow change 0.95 -> 0.97 without a reset: %.4f, %.4f after 1 frame, %.4f after 61 "
            "(target %.4f), largest step %.5f, monotonic %s", first, target, previous, 1.0 / 0.97, worst_step,
            monotonic ? "yes" : "no");
        expect(monotonic && worst_step <= 0.05F * (first - 1.0F / 0.97F) + 1e-5F &&
            std::fabs(first - target - 0.05F * (first - 1.0F / 0.97F)) <= 0.0005F &&
            std::fabs(previous * 0.97F - 1.0F) <= 0.002F, text);
        // A black frame (nothing to measure) keeps the gain.
        upload_scene(gpu, f, false, {0.9F, 0.9F, 0.9F}, 19U, true);
        run_match_frame(gpu, f, match_constants(f, false, 1U, 0U));
        const float black = read_state(gpu, f.binding.state.Get())[0];
        std::snprintf(text, sizeof(text), "black frame: gain %.5f kept (was %.5f)", black, previous);
        expect(black == previous, text);
        // A cut (NR history reset): the new scene's gain at once, in one frame.
        upload_scene(gpu, f, false, {0.92F, 0.92F, 0.92F}, 23U);
        run_match_frame(gpu, f, match_constants(f, false, 1U, 1U));
        const float cut = read_state(gpu, f.binding.state.Get())[0];
        run_match_frame(gpu, f, match_constants(f, false, 1U, 0U));
        const float after = read_state(gpu, f.binding.state.Get())[0];
        std::snprintf(text, sizeof(text), "cut with an NR reset to output x0.92: gain %.4f in one frame (1/k %.4f), next "
            "frame %.4f", cut, 1.0 / 0.92, after);
        expect(std::fabs(cut * 0.92F - 1.0F) <= 0.005F && std::fabs(after - cut) <= 1e-5F, text);
        // Mode 0 with a valid gain in the state: the decode's own bits.
        run_match_frame(gpu, f, match_constants(f, false, 0U, 0U), false);
        const auto off = readback(gpu, f.decoded.Get());
        record(gpu, f.binding, gpu.decode_before_match.Get(), match_constants(f, false, 0U, 0U), f.region, f.region);
        gpu.submit_and_wait();
        const auto before = readback(gpu, f.decoded.Get());
        expect(std::memcmp(off.data(), before.data(), off.size() * sizeof(float)) == 0,
            "match off with a valid gain left in the state: the decode before the match, bit for bit");
    }
    // 5. Per channel (mode 2): a colour cast is matched per channel; mode 1 keeps the cast, matches only brightness.
    for (const bool hdr : {false, true}) {
        const std::array<float, 3> cast{0.95F, 1.0F, 1.03F};
        auto f = match_frame(gpu, 256U, 256U);
        upload_scene(gpu, f, hdr, cast, 29U);
        run_match_frame(gpu, f, match_constants(f, hdr, 2U, 0U));
        const auto state = read_state(gpu, f.binding.state.Get());
        const auto decoded = readback(gpu, f.decoded.Get());
        double worst{};
        for (int c = 0; c < 3; ++c) worst = std::max(worst, std::fabs(core_ratio(f, decoded, gpu, c) - 1.0));
        std::snprintf(text, sizeof(text), "%s per channel, cast %.2f/%.2f/%.2f: gains %.4f/%.4f/%.4f, worst channel off by %.4f",
            hdr ? "HDR" : "SDR", cast[0], cast[1], cast[2], state[0], state[1], state[2], worst);
        expect(worst <= 0.005 && std::fabs(state[0] * cast[0] - 1.0F) <= 0.005F &&
            std::fabs(state[1] - 1.0F) <= 0.005F && std::fabs(state[2] * cast[2] - 1.0F) <= 0.005F, text);
    }
    // 6. GPU time on the hardware adapter, at the DCS focus size (1764 region, working 1323): the match pass, and the
    //    decode with the match on against off.
    if (gpu.hardware) {
        auto f = match_frame(gpu, 1764U, 1323U);
        upload_scene(gpu, f, true, {0.95F, 0.95F, 0.95F}, 31U);
        const auto on = match_constants(f, true, 1U, 0U), off = match_constants(f, true, 0U, 0U);
        run_match_frame(gpu, f, on);
        static_cast<void>(time_ms(gpu, f.binding, gpu.match.Get(), on, 1U, 1U));
        for (int round = 0; round < 3; ++round) {
            const double match = time_ms(gpu, f.binding, gpu.match.Get(), on, 1U, 1U);
            const double decode_off = time_ms(gpu, f.binding, gpu.pipelines[0][1].Get(), off, f.region, f.region);
            const double decode_on = time_ms(gpu, f.binding, gpu.pipelines[0][1].Get(), on, f.region, f.region);
            std::printf("  GPU time 1764x1764, working 1323x1323, round %d (median of 60): match %.4f ms, decode %.4f ms "
                "off, %.4f ms on (per view)\n", round, match, decode_off, decode_on);
        }
    }
    return failures;
}

// ---- Colours above paper white (HDR). The scene and the model's picture are linear, 1 = paper white; the proxy is the
// scene clipped at 1 and resampled as the encode does it.
struct Image {
    std::uint32_t size{};
    std::vector<float> texels;  // rgb
    float* at(std::uint32_t x, std::uint32_t y) { return texels.data() + (static_cast<std::size_t>(y) * size + x) * 3U; }
    const float* at(std::uint32_t x, std::uint32_t y) const { return texels.data() + (static_cast<std::size_t>(y) * size + x) * 3U; }
};
float srgb_decode(float value) {
    value = std::clamp(value, 0.0F, 1.0F);
    return value <= 0.04045F ? value / 12.92F : std::pow((value + 0.055F) / 1.055F, 2.4F);
}
// The encode on the CPU: bilinear at the proxy's pixel centres, then sRGB (clipped to 0..1).
Image encode_proxy(const Image& scene, std::uint32_t size) {
    Image proxy{size, std::vector<float>(static_cast<std::size_t>(size) * size * 3U)};
    const float ratio = static_cast<float>(scene.size) / static_cast<float>(size);
    const auto last = static_cast<int>(scene.size) - 1;
    for (std::uint32_t y = 0; y < size; ++y)
        for (std::uint32_t x = 0; x < size; ++x) {
            const float px = (x + 0.5F) * ratio - 0.5F, py = (y + 0.5F) * ratio - 0.5F;
            const float fx = px - std::floor(px), fy = py - std::floor(py);
            const auto x0 = static_cast<int>(std::floor(px)), y0 = static_cast<int>(std::floor(py));
            const auto sample = [&](int sx, int sy) { return scene.at(static_cast<std::uint32_t>(std::clamp(sx, 0, last)),
                static_cast<std::uint32_t>(std::clamp(sy, 0, last))); };
            for (std::uint32_t c = 0; c < 3U; ++c) {
                const float top = sample(x0, y0)[c] * (1.0F - fx) + sample(x0 + 1, y0)[c] * fx;
                const float bottom = sample(x0, y0 + 1)[c] * (1.0F - fx) + sample(x0 + 1, y0 + 1)[c] * fx;
                proxy.at(x, y)[c] = srgb_encode(top * (1.0F - fy) + bottom * fy);
            }
        }
    return proxy;
}
// A pointwise model on the proxy: the red up, the blue down, darker, as a colour correction would.
Image cast_model(const Image& proxy) {
    Image result = proxy;
    for (std::size_t i = 0; i < result.texels.size(); ++i)
        result.texels[i] = std::clamp(result.texels[i] * (i % 3U == 0U ? 1.06F : i % 3U == 1U ? 0.97F : 0.86F), 0.0F, 1.0F);
    return result;
}
std::vector<std::uint16_t> to_texels(const Image& image, float scale) {
    std::vector<std::uint16_t> texels(static_cast<std::size_t>(image.size) * image.size * 4U, to_half(1.0F));
    for (std::size_t i = 0; i < image.texels.size() / 3U; ++i)
        for (std::size_t c = 0; c < 3U; ++c) texels[i * 4U + c] = to_half(image.texels[i * 3U + c] * scale);
    return texels;
}
// Bright saturated lights and a hard bright/dark edge on a dim ground: colours as the scene has them.
Image bright_scene(std::uint32_t size, std::uint32_t seed) {
    constexpr float lights[][3]{{4.0F, 1.0F, 0.5F}, {8.0F, 0.2F, 0.05F}, {0.1F, 6.0F, 0.3F}, {0.0F, 0.0F, 12.0F},
        {40.0F, 30.0F, 2.0F}, {1.2F, 1.1F, 0.9F}, {60.0F, 60.0F, 60.0F}, {1.5F, 0.0F, 0.0F}};
    std::mt19937 random(seed);
    std::uniform_real_distribution<float> unit(0.0F, 1.0F);
    Image image{size, std::vector<float>(static_cast<std::size_t>(size) * size * 3U)};
    for (std::uint32_t y = 0; y < size; ++y)
        for (std::uint32_t x = 0; x < size; ++x) {
            const std::uint32_t cell = x / 16U + (y / 16U) * 5U;
            const bool lit = ((x / 16U) + (y / 16U)) % 2U == 0U;
            for (std::uint32_t c = 0; c < 3U; ++c)
                image.at(x, y)[c] = lit ? lights[cell % 8U][c] * (0.9F + 0.2F * unit(random)) : 0.005F + 0.08F * unit(random);
        }
    return image;
}

int run_colour_tests(Gpu& gpu) {
    std::printf("Colours above paper white on %s%s\n", gpu.name.c_str(), gpu.hardware ? "" : " (WARP)");
    int failures{};
    const auto expect = [&](bool ok, const std::string& what) {
        std::printf("  %s %s\n", ok ? "pass" : "FAIL", what.c_str());
        if (!ok) ++failures;
    };
    char text[320]{};
    constexpr float paper = 2.5F;
    const auto constants_for = [&](const MatchFrame& f, std::uint32_t mode) {
        auto c = match_constants(f, true, mode, 0U);
        c.foveation_feather = 0.0F; c.foveation_roundness = 0.0F;  // the whole region at full weight
        return c;
    };
    const auto decode_with = [&](MatchFrame& f, ID3D12PipelineState* pipeline, std::uint32_t mode = 0U) {
        record(gpu, f.binding, pipeline, constants_for(f, mode), f.region, f.region);
        gpu.submit_and_wait();
        return readback(gpu, f.decoded.Get());
    };
    // Largest relative difference per channel from the original (values below 0.01 against 0.01).
    const auto worst_against = [&](const Image& image, const std::vector<float>& decoded) {
        double worst{};
        for (std::size_t i = 0; i < image.texels.size() / 3U; ++i)
            for (std::size_t c = 0; c < 3U; ++c) {
                const double value = image.texels[i * 3U + c] * paper;
                worst = std::max(worst, std::fabs(decoded[i * 4U + c] - value) / std::max(value, 0.01));
            }
        return worst;
    };
    // 1. A model that changes nothing: the original, at scale 1, 0.75 and 0.5. fp16 rounds the upload by up to 1/2048.
    for (const std::uint32_t proxy_size : {256U, 192U, 128U}) {
        const auto image = bright_scene(256U, 41U);
        auto f = match_frame(gpu, 256U, proxy_size);
        const auto proxy = to_texels(encode_proxy(image, proxy_size), 1.0F);
        upload(gpu, f.original.Get(), to_texels(image, paper));
        upload(gpu, f.proxy_texture.Get(), proxy);
        upload(gpu, f.neural.Get(), proxy);
        const auto shipped = decode_with(f, gpu.pipelines[0][1].Get()), luminance = decode_with(f, gpu.decode_luminance.Get());
        const double now = worst_against(image, shipped), before = worst_against(image, luminance);
        std::snprintf(text, sizeof(text), "unchanged model, working %u of 256: worst channel off by %.5f (by luminance: %.3f)",
            proxy_size, now, before);
        expect(now <= 1.0 / 1024.0 && before > 0.3, text);
        if (proxy_size == 256U) std::printf("    (%.3f, %.3f, %.3f) -> now (%.3f, %.3f, %.3f), by luminance (%.3f, %.3f, %.3f)\n",
            image.texels[0], image.texels[1], image.texels[2], shipped[0] / paper, shipped[1] / paper, shipped[2] / paper,
            luminance[0] / paper, luminance[1] / paper, luminance[2] / paper);
        // The brightness match sees no difference: gain 1 in both modes. By luminance, mode 2 tinted the picture.
        for (const std::uint32_t mode : {1U, 2U}) {
            const auto gain_with = [&](ID3D12PipelineState* pipeline) {
                auto reset = constants_for(f, mode);
                reset.padding[1] = 1U;
                record(gpu, f.binding, pipeline, reset, 1U, 1U);
                gpu.submit_and_wait();
                return read_state(gpu, f.binding.state.Get());
            };
            const auto old_gain = gain_with(gpu.match_luminance.Get()), gain = gain_with(gpu.match.Get());
            const auto spread = [](const std::array<float, 4>& g) { return std::max({std::fabs(g[0] - 1.0F),
                std::fabs(g[1] - 1.0F), std::fabs(g[2] - 1.0F)}); };
            std::snprintf(text, sizeof(text), "unchanged model, working %u, match mode %u: gains %.5f/%.5f/%.5f (by luminance "
                "%.4f/%.4f/%.4f)", proxy_size, mode, gain[0], gain[1], gain[2], old_gain[0], old_gain[1], old_gain[2]);
            expect(spread(gain) <= 0.0005F && (mode == 1U || spread(old_gain) > 0.02F), text);
        }
    }
    // 2. A model that darkens bright areas: the match still brings the focus back to the brightness of its surround.
    for (const std::uint32_t mode : {1U, 2U}) {
        const auto image = bright_scene(256U, 43U);
        auto f = match_frame(gpu, 256U, 256U);
        const auto proxy = encode_proxy(image, 256U);
        auto neural = proxy;
        for (auto& value : neural.texels) value = srgb_encode(srgb_decode(value) * 0.95F);
        upload(gpu, f.original.Get(), to_texels(image, paper));
        upload(gpu, f.proxy_texture.Get(), to_texels(proxy, 1.0F));
        upload(gpu, f.neural.Get(), to_texels(neural, 1.0F));
        // Mean log ratio input / output as the match takes it: of the luminance (mode 1) or per channel (mode 2).
        const auto mean_log = [&](const std::vector<float>& decoded) {
            std::array<double, 3> sum{};
            for (std::size_t i = 0; i < image.texels.size() / 3U; ++i) {
                const float* in = image.texels.data() + i * 3U;
                const float* out = decoded.data() + i * 4U;
                for (std::size_t c = 0; c < 3U; ++c) sum[c] += mode == 2U
                    ? std::log((in[c] * paper + 0.005) / (out[c] + 0.005))
                    : std::log(((0.2126 * in[0] + 0.7152 * in[1] + 0.0722 * in[2]) * paper + 0.005) /
                        (0.2126 * out[0] + 0.7152 * out[1] + 0.0722 * out[2] + 0.005));
            }
            for (auto& value : sum) value = std::exp(value / (static_cast<double>(image.texels.size()) / 3.0));
            return sum;
        };
        const auto off = mean_log(decode_with(f, gpu.pipelines[0][1].Get()));
        record(gpu, f.binding, gpu.match.Get(), constants_for(f, mode), 1U, 1U);
        gpu.submit_and_wait();
        const auto gain = read_state(gpu, f.binding.state.Get());
        const auto on = mean_log(decode_with(f, gpu.pipelines[0][1].Get(), mode));
        const auto spread = [](const std::array<double, 3>& r) { return std::max({std::fabs(r[0] - 1.0), std::fabs(r[1] - 1.0),
            std::fabs(r[2] - 1.0)}); };
        std::snprintf(text, sizeof(text), "output x0.95 with clipped lights, match mode %u: gains %.4f/%.4f/%.4f, input/output "
            "%.4f/%.4f/%.4f -> %.4f/%.4f/%.4f", mode, gain[0], gain[1], gain[2], off[0], off[1], off[2], on[0], on[1], on[2]);
        expect(spread(on) <= 0.01 && spread(on) < 0.4 * spread(off), text);
    }
    // 3. No channel above paper white, working scale 1: the same values as before, within rounding. The fp16 sRGB proxy
    //    rounds a linear value by up to 2.5 fp16 ULP; the old decode averaged that over the channels, so 6 for both.
    {
        Image image{256U, std::vector<float>(256U * 256U * 3U)};
        std::mt19937 random(47U);
        for (std::uint32_t y = 0; y < 256U; ++y)
            for (std::uint32_t x = 0; x < 256U; ++x)
                for (std::uint32_t c = 0; c < 3U; ++c) image.at(x, y)[c] = scene(x, y, c, 256U, random);
        auto f = match_frame(gpu, 256U, 256U);
        const auto proxy = encode_proxy(image, 256U);
        upload(gpu, f.original.Get(), to_texels(image, paper));
        upload(gpu, f.proxy_texture.Get(), to_texels(proxy, 1.0F));
        upload(gpu, f.neural.Get(), to_texels(cast_model(proxy), 1.0F));
        const auto difference = compare(decode_with(f, gpu.decode_luminance.Get()), decode_with(f, gpu.pipelines[0][1].Get()));
        std::snprintf(text, sizeof(text), "nothing above paper white, scale 1: at most %.2f fp16 ULP from the decode before "
            "(max|d|=%.2g of %.1f)", difference.max_ulps, difference.max_abs, paper);
        expect(difference.max_ulps <= 6.0, text);
    }
    // 4. Working scale below 1, a model with a colour cast: nearer to the full-size result than before, never negative.
    {
        const auto image = bright_scene(256U, 53U);
        auto full = match_frame(gpu, 256U, 256U);
        const auto full_proxy = encode_proxy(image, 256U);
        upload(gpu, full.original.Get(), to_texels(image, paper));
        upload(gpu, full.proxy_texture.Get(), to_texels(full_proxy, 1.0F));
        upload(gpu, full.neural.Get(), to_texels(cast_model(full_proxy), 1.0F));
        const auto reference = decode_with(full, gpu.pipelines[0][1].Get());
        for (const std::uint32_t proxy_size : {192U, 128U}) {
            auto f = match_frame(gpu, 256U, proxy_size);
            const auto proxy = encode_proxy(image, proxy_size);
            upload(gpu, f.original.Get(), to_texels(image, paper));
            upload(gpu, f.proxy_texture.Get(), to_texels(proxy, 1.0F));
            upload(gpu, f.neural.Get(), to_texels(cast_model(proxy), 1.0F));
            // Error in display terms (square root of the clipped value), on the dim ground and on the lights.
            const auto measure = [&](const std::vector<float>& decoded) {
                std::array<double, 3> result{};  // rms dark, rms bright, lowest value
                std::array<double, 2> count{};
                for (std::size_t i = 0; i < decoded.size(); ++i) {
                    if (i % 4U == 3U) continue;
                    result[2] = std::min(result[2], static_cast<double>(decoded[i]));
                    const std::size_t kind = reference[i] < 0.1F * paper ? 0U : 1U;
                    const double d = std::sqrt(std::max(decoded[i], 0.0F) / paper) - std::sqrt(std::max(reference[i], 0.0F) / paper);
                    result[kind] += d * d; ++count[kind];
                }
                for (std::size_t kind = 0; kind < 2U; ++kind) result[kind] = std::sqrt(result[kind] / std::max(count[kind], 1.0));
                return result;
            };
            const auto now = measure(decode_with(f, gpu.pipelines[0][1].Get()));
            const auto before = measure(decode_with(f, gpu.decode_luminance.Get()));
            const auto added = measure(decode_with(f, gpu.decode_additive.Get()));
            std::snprintf(text, sizeof(text), "colour cast, working %u of 256, rms error dark/bright: now %.4f/%.4f, by "
                "luminance %.4f/%.4f, upstream's plain sum %.4f/%.4f", proxy_size, now[0], now[1], before[0], before[1],
                added[0], added[1]);
            expect(now[0] <= before[0] && now[1] <= before[1] && now[0] <= added[0] && now[2] >= 0.0, text);
        }
    }
    // 5. Any input: finite and never negative (black, equal, fp16's largest value, unrelated proxy and output).
    {
        auto f = match_frame(gpu, 256U, 192U);
        std::mt19937 random(59U);
        std::uniform_real_distribution<float> unit(0.0F, 1.0F);
        const auto noise = [&](std::uint32_t size, float largest) {
            Image image{size, std::vector<float>(static_cast<std::size_t>(size) * size * 3U)};
            for (auto& value : image.texels) {
                const float pick = unit(random);
                value = pick < 0.2F ? 0.0F : pick < 0.3F ? largest : pick < 0.6F ? unit(random) * 1.0e-4F : unit(random);
            }
            return image;
        };
        bool good = true;
        for (int round = 0; round < 8; ++round) {
            upload(gpu, f.original.Get(), to_texels(noise(256U, 65504.0F), 1.0F));
            upload(gpu, f.proxy_texture.Get(), to_texels(noise(192U, 1.0F), 1.0F));
            upload(gpu, f.neural.Get(), to_texels(noise(192U, 1.0F), 1.0F));
            for (const float value : decode_with(f, gpu.pipelines[0][1].Get())) good = good && std::isfinite(value) && value >= 0.0F;
        }
        expect(good, "unrelated random inputs: every output finite and at least 0");
    }
    return failures;
}

// ---- The game's exposure (NrGameExposure): the buffer and its barriers as dlss_nr.cpp records them.
struct ExposureRig {
    Gpu* gpu{};
    std::shared_ptr<cheeky::dcsvr::DcsNrExposure> exposure;
    ComPtr<ID3D12Resource> texture32, texture16;
    Binding binding;  // ExposureMain declares the codec's tables and reads none of them
};
ExposureRig exposure_rig(Gpu& gpu, MatchFrame& f) {
    ExposureRig rig;
    rig.gpu = &gpu;
    rig.exposure = cheeky::dcsvr::DcsNrExposure::create(gpu.device.Get());
    require(rig.exposure != nullptr && rig.exposure->mapped != nullptr, "Exposure buffer");
    rig.texture32 = texture(gpu, 1U, 1U, DXGI_FORMAT_R32_FLOAT, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_COPY_DEST);
    rig.texture16 = texture(gpu, 1U, 1U, DXGI_FORMAT_R16_FLOAT, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_COPY_DEST);
    f.binding.exposure = rig.exposure;
    rig.binding = f.binding;
    return rig;
}
struct ExposureValue { float value{}; std::uint32_t valid{}; };
ExposureValue read_exposure(ExposureRig& rig) {
    rig.exposure->copy_value = true;
    rig.exposure->begin(rig.gpu->list.Get(), nullptr);
    rig.exposure->finish(rig.gpu->list.Get());
    rig.gpu->submit_and_wait();
    ExposureValue result;
    std::memcpy(&result, rig.exposure->mapped, sizeof(result));
    return result;
}
// One update with the texture holding `bits` (as float32 or float16), or without a texture.
ExposureValue update_exposure(ExposureRig& rig, const void* bits, std::uint32_t size, bool snap, float multiplier = 1.0F) {
    using namespace cheeky::dcsvr;
    auto& gpu = *rig.gpu;
    auto* const source = size == 4U ? rig.texture32.Get() : size == 2U ? rig.texture16.Get() : nullptr;
    ComPtr<ID3D12Resource> staging;
    if (source != nullptr) {
        staging = buffer(gpu, 256U, D3D12_HEAP_TYPE_UPLOAD);
        void* mapped{};
        check(staging->Map(0U, nullptr, &mapped), "Map exposure upload");
        std::memcpy(mapped, bits, size);
        staging->Unmap(0U, nullptr);
        D3D12_TEXTURE_COPY_LOCATION to{source, D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX};
        D3D12_TEXTURE_COPY_LOCATION from{staging.Get(), D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT};
        from.PlacedFootprint = {0U, {source->GetDesc().Format, 1U, 1U, 1U, 256U}};
        gpu.list->CopyTextureRegion(&to, 0U, 0U, 0U, &from, nullptr);
        barrier(gpu.list.Get(), source, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    }
    CodecConstants c{};
    c.exposure_multiplier = multiplier;
    c.exposure_flags = dcs_exposure_use | (source ? dcs_exposure_texel : 0U) | (size == 2U ? dcs_exposure_half : 0U) |
        (snap ? dcs_exposure_snap : 0U);
    rig.exposure->begin(gpu.list.Get(), source);
    record(gpu, rig.binding, gpu.exposure.Get(), c, 1U, 1U);
    rig.exposure->finish(gpu.list.Get());
    if (source) barrier(gpu.list.Get(), source, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COPY_DEST);
    gpu.submit_and_wait();
    return read_exposure(rig);
}
ExposureValue update_exposure(ExposureRig& rig, float exposure, bool snap, float multiplier = 1.0F) {
    return update_exposure(rig, &exposure, 4U, snap, multiplier);
}
// A codec pass that may read the value, between the buffer's barriers.
std::vector<std::vector<float>> run_exposed(ExposureRig& rig, Binding& b, ID3D12PipelineState* pipeline,
    const CodecConstants& constants, std::uint32_t size) {
    rig.exposure->begin(rig.gpu->list.Get(), nullptr);
    record(*rig.gpu, b, pipeline, constants, size, size);
    rig.exposure->finish(rig.gpu->list.Get());
    rig.gpu->submit_and_wait();
    std::vector<std::vector<float>> outputs;
    for (auto* resource : b.uavs) outputs.push_back(readback(*rig.gpu, resource));
    return outputs;
}

int run_exposure_tests(Gpu& gpu) {
    using namespace cheeky::dcsvr;
    std::printf("The game's exposure on %s%s\n", gpu.name.c_str(), gpu.hardware ? "" : " (WARP)");
    int failures{};
    const auto expect = [&](bool ok, const std::string& what) {
        std::printf("  %s %s\n", ok ? "pass" : "FAIL", what.c_str());
        if (!ok) ++failures;
    };
    char text[384]{};
    const auto uav = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
    const auto writable = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
    // 1. What the game's display shows (1 = white), in DCS's units at each exposure: the encode, a model, the decode.
    constexpr float exposures[]{0.8F, 5.85F, 18.5F, 28.8F};  // day, dusk (two flights), night over Kola
    for (const std::uint32_t proxy_size : {256U, 192U}) {
        const auto picture = bright_scene(256U, 61U);
        auto f = match_frame(gpu, 256U, proxy_size);
        auto rig = exposure_rig(gpu, f);
        auto encode_original = texture(gpu, 256U, 256U, DXGI_FORMAT_R32G32B32A32_FLOAT, writable, uav);
        auto encode_proxy_texture = texture(gpu, proxy_size, proxy_size, DXGI_FORMAT_R32G32B32A32_FLOAT, writable, uav);
        auto encode = bind(gpu, {f.original.Get(), f.original.Get(), f.original.Get()},
            {encode_original.Get(), encode_proxy_texture.Get()});
        encode.exposure = rig.exposure;
        auto constants = match_constants(f, true, 0U, 0U);
        constants.paper_white_scale = 1.0F;
        constants.foveation_feather = 0.0F; constants.foveation_roundness = 0.0F;
        std::vector<float> day_proxy, day_changed;
        for (const float e : exposures) {
            upload(gpu, f.original.Get(), to_texels(picture, 1.0F / e));
            const auto set = update_exposure(rig, e, true);
            // Off: the bits of the shader without the exposure, with a valid value left in the buffer.
            auto off = constants, on = constants;
            on.exposure_flags = dcs_exposure_use;
            const auto unexposed = run_exposed(rig, encode, gpu.pipelines[0][0].Get(), off, 256U);
            const auto fixed = run_exposed(rig, encode, gpu.encode_fixed.Get(), off, 256U);
            const auto exposed = run_exposed(rig, encode, gpu.pipelines[0][0].Get(), on, 256U);
            const auto same = [](const std::vector<float>& a, const std::vector<float>& b) {
                return a.size() == b.size() && std::memcmp(a.data(), b.data(), a.size() * sizeof(float)) == 0; };
            const bool encode_off = same(unexposed[1], fixed[1]);
            const auto to_half_all = [](const std::vector<float>& values) {
                std::vector<std::uint16_t> texels(values.size());
                for (std::size_t i = 0; i < values.size(); ++i) texels[i] = to_half(values[i]);
                return texels; };
            const auto mean = [](const std::vector<float>& values) {
                double sum{}; for (std::size_t i = 0; i < values.size(); ++i) if (i % 4U != 3U) sum += values[i];
                return sum / (static_cast<double>(values.size()) * 0.75); };
            // An unchanged model: the scene back.
            upload(gpu, f.proxy_texture.Get(), to_half_all(exposed[1]));
            upload(gpu, f.neural.Get(), to_half_all(exposed[1]));
            const auto back = run_exposed(rig, f.binding, gpu.pipelines[0][1].Get(), on, 256U)[0];
            double worst{};
            for (std::size_t i = 0; i < picture.texels.size() / 3U; ++i)
                for (std::size_t c = 0; c < 3U; ++c) {
                    const double value = picture.texels[i * 3U + c] / e;
                    worst = std::max(worst, std::fabs(back[i * 4U + c] - value) / std::max(value, 0.004 / e));
                }
            const bool decode_off = same(run_exposed(rig, f.binding, gpu.pipelines[0][1].Get(), off, 256U)[0],
                run_exposed(rig, f.binding, gpu.decode_fixed.Get(), off, 256U)[0]);
            // A model with a colour cast: its picture and the change on the display are the day's.
            Image proxy_image{proxy_size, std::vector<float>(static_cast<std::size_t>(proxy_size) * proxy_size * 3U)};
            for (std::size_t i = 0; i < proxy_image.texels.size() / 3U; ++i)
                for (std::size_t c = 0; c < 3U; ++c) proxy_image.texels[i * 3U + c] = exposed[1][i * 4U + c];
            upload(gpu, f.neural.Get(), to_texels(cast_model(proxy_image), 1.0F));
            auto changed = run_exposed(rig, f.binding, gpu.pipelines[0][1].Get(), on, 256U)[0];
            for (std::size_t i = 0; i < changed.size(); ++i) if (i % 4U != 3U) changed[i] *= e;
            if (day_proxy.empty()) { day_proxy = exposed[1]; day_changed = changed; }
            double proxy_off{}, change_off{};
            for (std::size_t i = 0; i < day_proxy.size(); ++i)
                proxy_off = std::max(proxy_off, std::fabs(static_cast<double>(day_proxy[i]) - exposed[1][i]));
            for (std::size_t i = 0; i < day_changed.size(); ++i)
                change_off = std::max(change_off, std::fabs(static_cast<double>(day_changed[i]) - changed[i]) /
                    std::max(static_cast<double>(day_changed[i]), 0.01));
            std::snprintf(text, sizeof(text), "exposure %.2f, working %u of 256: white x%.5f, unchanged model off by %.5f; the "
                "model's picture %.4f/255 from the day's (mean %.3f, unexposed %.3f), its change %.5f", e, proxy_size, set.value,
                worst, proxy_off * 255.0, mean(exposed[1]), mean(unexposed[1]), change_off);
            expect(set.valid == 1U && std::fabs(set.value * e - 1.0F) <= 1.0e-5F && worst <= 1.0 / 900.0 &&
                proxy_off <= 0.5 / 255.0 && change_off <= 0.006, text);
            expect(encode_off && decode_off, "exposure off: encode and decode write the bits they wrote without it");
        }
    }
    // 2. The brightness match at night: the same gain as by day. Without the exposure its measure is lost in its epsilon.
    {
        auto f = match_frame(gpu, 256U, 256U);
        auto rig = exposure_rig(gpu, f);
        std::array<float, 2> gains{};
        for (const std::size_t night : {0U, 1U}) {
            const float e = night ? 28.8F : 0.8F;
            Image picture{256U, std::vector<float>(256U * 256U * 3U)};
            std::mt19937 random(67U);
            for (std::uint32_t y = 0; y < 256U; ++y)
                for (std::uint32_t x = 0; x < 256U; ++x)
                    for (std::uint32_t c = 0; c < 3U; ++c) picture.at(x, y)[c] = 0.3F * scene(x, y, c, 256U, random);
            auto proxy = encode_proxy(picture, 256U), neural = proxy;
            for (auto& value : neural.texels) value = srgb_encode(srgb_decode(value) * 0.95F);
            upload(gpu, f.original.Get(), to_texels(picture, 1.0F / e));
            upload(gpu, f.proxy_texture.Get(), to_texels(proxy, 1.0F));
            upload(gpu, f.neural.Get(), to_texels(neural, 1.0F));
            static_cast<void>(update_exposure(rig, e, true));
            auto c = match_constants(f, true, 1U, 1U);
            c.paper_white_scale = 1.0F;
            const auto off = [&](ID3D12PipelineState* pipeline) {
                static_cast<void>(run_exposed(rig, f.binding, pipeline, c, 1U));
                return read_state(gpu, f.binding.state.Get()); };
            const auto shipped = off(gpu.match.Get()), fixed = off(gpu.match_fixed.Get());
            expect(std::memcmp(shipped.data(), fixed.data(), sizeof(shipped)) == 0,
                "exposure off: the brightness match measures the bits it measured without it");
            c.exposure_flags = dcs_exposure_use;
            static_cast<void>(run_exposed(rig, f.binding, gpu.match.Get(), c, 1U));
            gains[night] = read_state(gpu, f.binding.state.Get())[0];
        }
        std::snprintf(text, sizeof(text), "output x0.95: match gain %.4f by day, %.4f at night (1/0.95 = %.4f)", gains[0],
            gains[1], 1.0 / 0.95);
        expect(std::fabs(gains[0] * 0.95F - 1.0F) <= 0.01F && std::fabs(gains[1] - gains[0]) <= 0.001F, text);
    }
    // 3. The value over time and with textures nobody should trust.
    {
        auto f = match_frame(gpu, 256U, 256U);
        auto rig = exposure_rig(gpu, f);
        const auto fresh = read_exposure(rig);
        expect(fresh.valid == 0U, "a new buffer holds no exposure");
        const auto first = update_exposure(rig, 0.8F, false);
        expect(first.valid == 1U && std::fabs(first.value - 1.25F) <= 1.0e-6F, "the first exposure is taken at once");
        // Night falls in one frame: 2 % a frame, never past it, then steady to the bit.
        ExposureValue value = first;
        float largest = 1.0F; int frames{}; bool monotonic = true;
        const float target = 1.0F / 28.8F;
        while (value.value > target * 1.0001F && frames < 400) {
            const auto next = update_exposure(rig, 28.8F, false);
            monotonic = monotonic && next.value <= value.value && next.value >= target * 0.99999F;
            largest = std::max(largest, value.value / next.value);
            value = next; ++frames;
        }
        const auto steady = update_exposure(rig, 28.8F, false), steady_again = update_exposure(rig, 28.8F, false);
        std::snprintf(text, sizeof(text), "exposure 0.8 -> 28.8 without a cut: %d frames, at most x%.4f a frame, monotonic %s, "
            "then steady %s", frames, largest, monotonic ? "yes" : "no", steady.value == steady_again.value ? "yes" : "no");
        expect(monotonic && largest <= 1.0201F && frames >= 175 && frames <= 190 && steady.value == steady_again.value &&
            std::fabs(steady.value / target - 1.0F) <= 1.0e-5F, text);
        const auto cut = update_exposure(rig, 0.8F, true);
        expect(std::fabs(cut.value - 1.25F) <= 1.0e-6F, "a cut: the new scene's exposure in one frame");
        // Unusable textures keep the value; with a cut there is none, and the next good one is taken at once.
        const float inf = std::numeric_limits<float>::infinity(), nan = std::numeric_limits<float>::quiet_NaN();
        bool kept = true, dropped = true;
        for (const float bad : {0.0F, -0.0F, -3.0F, inf, -inf, nan}) {
            const auto after = update_exposure(rig, bad, false);
            kept = kept && after.valid == 1U && after.value == cut.value;
        }
        const auto missing = update_exposure(rig, nullptr, 0U, false);
        kept = kept && missing.valid == 1U && missing.value == cut.value;
        expect(kept, "zero, negative, infinite, NaN or no texture: the last value stays");
        for (const float bad : {0.0F, nan}) {
            static_cast<void>(update_exposure(rig, 0.8F, true));
            dropped = dropped && update_exposure(rig, bad, true).valid == 0U;
        }
        static_cast<void>(update_exposure(rig, 0.8F, true));
        dropped = dropped && update_exposure(rig, nullptr, 0U, true).valid == 0U;
        expect(dropped, "a cut without a usable exposure: no value");
        {   // No value: the codec's bits are those without the feature.
            upload(gpu, f.original.Get(), to_texels(bright_scene(256U, 71U), 0.05F));
            const auto proxy = to_texels(encode_proxy(bright_scene(256U, 71U), 256U), 1.0F);
            upload(gpu, f.proxy_texture.Get(), proxy);
            upload(gpu, f.neural.Get(), proxy);
            auto c = match_constants(f, true, 0U, 0U);
            const auto without = run_exposed(rig, f.binding, gpu.decode_fixed.Get(), c, 256U)[0];
            c.exposure_flags = dcs_exposure_use;
            const auto with = run_exposed(rig, f.binding, gpu.pipelines[0][1].Get(), c, 256U)[0];
            expect(std::memcmp(without.data(), with.data(), with.size() * sizeof(float)) == 0,
                "on without a value: the decode writes the bits it wrote without the feature");
        }
        const auto next = update_exposure(rig, 18.5F, false);
        expect(next.valid == 1U && std::fabs(next.value * 18.5F - 1.0F) <= 1.0e-5F, "the next usable exposure is taken at once");
        const std::uint16_t half = to_half(18.5F);
        const auto sixteen = update_exposure(rig, &half, 2U, true);
        const auto scaled = update_exposure(rig, 18.5F, true, 0.5F);
        const auto low = update_exposure(rig, 1.0e-9F, true), high = update_exposure(rig, 1.0e9F, true);
        expect(std::fabs(sixteen.value * 18.5F - 1.0F) <= 1.0e-5F && std::fabs(scaled.value * 37.0F - 1.0F) <= 1.0e-5F &&
            low.value == 1024.0F && high.value == 1.0F / 1024.0F,
            "a 16-bit texture, the pre-exposure and scale, and the bounds 1/1024..1024");
    }
    // 4. One frame, one value: only the first view of a frame moves it.
    {
        DcsExposureFrames frames;
        const auto run = [&](std::initializer_list<std::uint64_t> views) {
            std::string result;
            for (const auto view : views) result += frames.begins(view) ? '1' : '0';
            return result; };
        expect(run({1, 2, 1, 2, 1, 2}) == "101010", "two views: the first of each frame moves the exposure");
        expect(run({1, 2, 1, 1, 2, 1, 2}) == "1011010", "a view that misses a frame: at most one move per frame");
        DcsExposureFrames one;
        expect(one.begins(7) && one.begins(7) && one.begins(7), "one view: every frame");
        DcsExposureFrames four;
        std::string pattern;
        for (int frame = 0; frame < 3; ++frame) for (std::uint64_t view = 1; view <= 4; ++view) pattern += four.begins(view) ? '1' : '0';
        expect(pattern == "100010001000", "four views: the first of each frame");
    }
    // 5. GPU time at the focus size: the pass, and the encode and decode with the exposure against without.
    if (gpu.hardware) {
        auto f = match_frame(gpu, 1764U, 1323U);
        upload_scene(gpu, f, true, {0.95F, 0.95F, 0.95F}, 31U);
        auto rig = exposure_rig(gpu, f);
        static_cast<void>(update_exposure(rig, 28.8F, true));
        auto off = match_constants(f, true, 0U, 0U), on = off;
        on.exposure_flags = dcs_exposure_use;
        auto encode_original = texture(gpu, 1764U, 1764U, DXGI_FORMAT_R32G32B32A32_FLOAT, writable, uav);
        auto encode_output = texture(gpu, 1323U, 1323U, DXGI_FORMAT_R32G32B32A32_FLOAT, writable, uav);
        auto encode = bind(gpu, {f.original.Get(), f.original.Get(), f.original.Get()}, {encode_original.Get(), encode_output.Get()});
        encode.exposure = rig.exposure;
        static_cast<void>(time_ms(gpu, f.binding, gpu.pipelines[0][1].Get(), on, f.region, f.region));
        for (int round = 0; round < 3; ++round) {
            const double pass = time_ms(gpu, rig.binding, gpu.exposure.Get(), on, 1U, 1U);
            const double encode_off = time_ms(gpu, encode, gpu.pipelines[0][0].Get(), off, f.region, f.region);
            const double encode_on = time_ms(gpu, encode, gpu.pipelines[0][0].Get(), on, f.region, f.region);
            const double decode_off = time_ms(gpu, f.binding, gpu.pipelines[0][1].Get(), off, f.region, f.region);
            const double decode_on = time_ms(gpu, f.binding, gpu.pipelines[0][1].Get(), on, f.region, f.region);
            std::printf("  GPU time 1764x1764, working 1323x1323, round %d (median of 60): exposure pass %.4f ms, encode %.4f ms "
                "off, %.4f ms on, decode %.4f ms off, %.4f ms on (per view)\n", round, pass, encode_off, encode_on, decode_off, decode_on);
        }
    }
    return failures;
}

// The build embeds d3d_shaders.hpp; it must be the current codec source compiled (scripts/cheeky-source.ps1 regenerates it).
// ---- The runtime of the profiles without Quad Views: Cheeky's release file with DCS Control's decode shader in it.
std::vector<std::uint8_t> stereo_decode(const std::wstring& path) {
    std::vector<std::uint8_t> file;
    if (FILE* stream{}; _wfopen_s(&stream, path.c_str(), L"rb") == 0 && stream) {
        std::uint8_t block[65536];
        for (std::size_t read; (read = std::fread(block, 1U, sizeof(block), stream)) != 0U;) file.insert(file.end(), block, block + read);
        std::fclose(stream);
    }
    if (file.empty()) return {};
    constexpr char mark[] = "Modified by DCS Control: colours above paper white";
    std::vector<std::uint8_t> found;
    int count{};
    for (std::size_t at = 0; at + 32U < file.size(); ++at) {
        if (std::memcmp(file.data() + at, "DXBC", 4U) != 0) continue;
        std::uint32_t size{};
        std::memcpy(&size, file.data() + at + 24U, sizeof(size));
        if (size < 32U || size > file.size() - at) continue;
        const auto begin = file.begin() + static_cast<std::ptrdiff_t>(at), end = begin + size;
        if (std::search(begin, end, mark, mark + sizeof(mark) - 1U) == end) continue;
        found.assign(begin, end);
        ++count;
    }
    require(count == 1, "The stereo runtime holds the corrected decode shader once");
    return found;
}
int run_stereo_tests(Gpu& gpu, const std::vector<std::uint8_t>& code) {
    std::printf("The decode in the runtime of the profiles without Quad Views, on %s%s\n", gpu.name.c_str(), gpu.hardware ? "" : " (WARP)");
    int failures{};
    ComPtr<ID3D12PipelineState> decode;
    D3D12_COMPUTE_PIPELINE_STATE_DESC pipeline{};
    pipeline.pRootSignature = gpu.root.Get();
    pipeline.CS = {code.data(), code.size()};
    check(gpu.device->CreateComputePipelineState(&pipeline, IID_PPV_ARGS(&decode)), "Stereo decode pipeline");
    char text[320]{};
    for (const bool hdr : {true, false})
        for (const std::uint32_t proxy_size : {256U, 192U, 128U}) {
            const float paper = hdr ? 2.5F : 1.0F;
            const auto image = bright_scene(256U, 61U);
            const auto proxy = encode_proxy(image, proxy_size);
            auto f = match_frame(gpu, 256U, proxy_size);
            upload(gpu, f.original.Get(), to_texels(image, paper));
            upload(gpu, f.proxy_texture.Get(), to_texels(proxy, 1.0F));
            const auto run_with = [&](ID3D12PipelineState* state, float feather) {
                auto constants = match_constants(f, hdr, 0U, 0U);
                constants.foveation_feather = feather;
                if (feather == 0.0F) constants.foveation_roundness = 0.0F;  // the whole region at full weight
                record(gpu, f.binding, state, constants, f.region, f.region);
                gpu.submit_and_wait();
                return readback(gpu, f.decoded.Get());
            };
            const auto worst = [&](const std::vector<float>& decoded) {
                double result{};
                for (std::size_t i = 0; i < image.texels.size(); ++i) {
                    const double value = image.texels[i] * paper;
                    result = std::max(result, std::fabs(decoded[i / 3U * 4U + i % 3U] - value) / std::max(value, 0.01));
                }
                return result;
            };
            if (hdr) {
                upload(gpu, f.neural.Get(), to_texels(proxy, 1.0F));
                const double now = worst(run_with(decode.Get(), 0.0F)), before = worst(run_with(gpu.decode_luminance.Get(), 0.0F));
                std::snprintf(text, sizeof(text), "unchanged model, working %u of 256: worst channel off by %.5f (0.5.4's formula: %.3f)",
                    proxy_size, now, before);
                const bool ok = now <= 1.0 / 1024.0 && before > 0.3;
                std::printf("  %s %s\n", ok ? "pass" : "FAIL", text);
                if (!ok) ++failures;
            }
            upload(gpu, f.neural.Get(), to_texels(cast_model(proxy), 1.0F));
            for (const float feather : {0.0F, 0.45F}) {
                const auto difference = compare(run_with(gpu.pipelines[0][1].Get(), feather), run_with(decode.Get(), feather));
                std::snprintf(text, sizeof(text), "%s, colour cast, working %u of 256, edge fade %.2f: %zu values differ from the Quad "
                    "Views build's decode, at most %.2f fp16 ULP", hdr ? "HDR" : "SDR", proxy_size, feather, difference.differing,
                    difference.max_ulps);
                const bool ok = difference.max_ulps <= 1.0;
                std::printf("  %s %s\n", ok ? "pass" : "FAIL", text);
                if (!ok) ++failures;
            }
        }
    return failures;
}

void check_embedded_bytecode() {
    using namespace cheeky::foveated_dlss;
    const auto decode = compile(Variant::shipped, "DecodeMain");
    const auto encode = compile(Variant::shipped, "EncodeMain");
    require(decode->GetBufferSize() == d3d_shaders::nr_decode.size &&
        std::memcmp(decode->GetBufferPointer(), d3d_shaders::nr_decode.data, d3d_shaders::nr_decode.size) == 0,
        "d3d_shaders.hpp nr_decode is not compiled from the current nr_codec_shader.hpp");
    require(encode->GetBufferSize() == d3d_shaders::nr_encode.size &&
        std::memcmp(encode->GetBufferPointer(), d3d_shaders::nr_encode.data, d3d_shaders::nr_encode.size) == 0,
        "d3d_shaders.hpp nr_encode is not compiled from the current nr_codec_shader.hpp");
    const auto match = compile(Variant::shipped, "MatchMain");
    require(match->GetBufferSize() == d3d_shaders::nr_match.size &&
        std::memcmp(match->GetBufferPointer(), d3d_shaders::nr_match.data, d3d_shaders::nr_match.size) == 0,
        "d3d_shaders.hpp nr_match is not compiled from the current nr_codec_shader.hpp");
    const auto exposure = compile(Variant::shipped, "ExposureMain");
    require(exposure->GetBufferSize() == d3d_shaders::nr_exposure.size &&
        std::memcmp(exposure->GetBufferPointer(), d3d_shaders::nr_exposure.data, d3d_shaders::nr_exposure.size) == 0,
        "d3d_shaders.hpp nr_exposure is not compiled from the current nr_codec_shader.hpp");
}
}  // namespace

int main(int argc, char** argv) {
    try {
        const bool sampled = argc > 1 && std::strcmp(argv[1], "--sampled") == 0;
        // --match: only the brightness match tests (and the bytecode check).
        const bool match_only = argc > 1 && std::strcmp(argv[1], "--match") == 0;
        const bool colour_only = argc > 1 && std::strcmp(argv[1], "--colour") == 0;  // only the HDR colour tests
        const bool exposure_only = argc > 1 && std::strcmp(argv[1], "--exposure") == 0;  // only the game's exposure
        const bool stereo_only = argc > 1 && std::strcmp(argv[1], "--stereo") == 0;
        std::vector<std::uint8_t> stereo_code;
        if (stereo_only) {
            wchar_t program[32768]{};
            GetModuleFileNameW(nullptr, program, 32768U);
            std::wstring path(program);
            path = path.substr(0U, path.find_last_of(L"\\/")) + L"\\stereo\\CheekyFoveatedDLSSRuntime.dll";
            if (argc > 2) path.assign(argv[2], argv[2] + std::strlen(argv[2]));
            stereo_code = stereo_decode(path);
            if (stereo_code.empty()) {
                std::puts("SKIP: no stereo runtime here (scripts/cheeky-stereo-runtime.py makes it)");
                return 77;
            }
        }
        const auto run_all = [&](Gpu& gpu) {
            int count{};
            if (stereo_only) return run_stereo_tests(gpu, stereo_code);
            if (!match_only && !colour_only && !exposure_only) count += run_adapter(gpu, sampled);
            if (!colour_only && !exposure_only) count += run_match_tests(gpu);
            if (!match_only && !exposure_only) count += run_colour_tests(gpu);
            if (!match_only && !colour_only) count += run_exposure_tests(gpu);
            return count;
        };
        check_embedded_bytecode();
        ComPtr<IDXGIFactory4> factory;
        check(CreateDXGIFactory2(0U, IID_PPV_ARGS(&factory)), "DXGI factory");
        int failures{};
        ComPtr<IDXGIAdapter1> warp;
        check(factory->EnumWarpAdapter(IID_PPV_ARGS(&warp)), "WARP adapter");
        {
            auto gpu = make_gpu(warp.Get(), false, sampled);
            failures += run_all(gpu);
        }
        ComPtr<IDXGIAdapter1> adapter;
        for (UINT index = 0; factory->EnumAdapters1(index, &adapter) != DXGI_ERROR_NOT_FOUND; ++index, adapter.Reset()) {
            DXGI_ADAPTER_DESC1 desc{};
            adapter->GetDesc1(&desc);
            if ((desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) ||
                FAILED(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_11_0, __uuidof(ID3D12Device), nullptr))) continue;
            auto gpu = make_gpu(adapter.Get(), true, sampled);
            failures += run_all(gpu);
            break;
        }
        if (failures) {
            std::fprintf(stderr, "FAIL: %d codec cases (four-load lerp, decode before the match, brightness match, HDR colour, the game's exposure)\n", failures);
            return 1;
        }
        if (stereo_only) {
            std::puts("PASS: the runtime of the profiles without Quad Views decodes as the Quad Views build does");
            return 0;
        }
        std::puts("PASS: NR codec bytecode current, encode and decode bit-identical to upstream's four-load lerp and, with "
            "the brightness match off, to the decode before it; brightness match within 0.5 %, bounded, stable; colours above "
            "paper white kept; the game's exposure normalised and undone exactly");
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "DCS NR codec test: %s\n", error.what());
        return 1;
    }
}
