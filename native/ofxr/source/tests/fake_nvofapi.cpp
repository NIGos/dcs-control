// A stand-in for NVIDIA's nvofapi64.dll, for tests on the WARP device: a card
// with the input limits the test sets, whose flow is the same everywhere.
#include "fake_nvofapi.hpp"

#include <windows.h>
#include <d3d12.h>
#include <wrl/client.h>

#include <nvOpticalFlowD3D12.h>

#include <algorithm>
#include <cstring>
#include <memory>

namespace {
using Microsoft::WRL::ComPtr;

FakeNvofapi g_fake;

// Every vector, in the engine's 1/32 of an input pixel: 8 right, 4 up.
constexpr std::int16_t kFlow[2]{8 * 32, -4 * 32};

struct Context {
    ComPtr<ID3D12Device> device;
    ComPtr<ID3D12CommandQueue> queue; // the optical-flow engine's
};
struct Buffer {
    Context* context{};
    ComPtr<ID3D12CommandAllocator> allocator;
    ComPtr<ID3D12GraphicsCommandList> fill; // of a flow texture; else null
    ComPtr<ID3D12Resource> upload;
};
Context* context_of(NvOFHandle handle) { return reinterpret_cast<Context*>(handle); }
Buffer* buffer_of(NvOFGPUBufferHandle handle) { return reinterpret_cast<Buffer*>(handle); }

NV_OF_STATUS NVOFAPI create(ID3D12Device* const device, NvOFHandle* handle) {
    auto context = std::make_unique<Context>();
    context->device = device;
    const D3D12_COMMAND_QUEUE_DESC description{D3D12_COMMAND_LIST_TYPE_DIRECT};
    if (FAILED(device->CreateCommandQueue(&description, IID_PPV_ARGS(context->queue.GetAddressOf())))) {
        return NV_OF_ERR_GENERIC;
    }
    ++g_fake.contexts;
    *handle = reinterpret_cast<NvOFHandle>(context.release());
    return NV_OF_SUCCESS;
}
NV_OF_STATUS NVOFAPI init(NvOFHandle, const NV_OF_INIT_PARAMS* parameters) {
    if (parameters->width > g_fake.maximum_width || parameters->height > g_fake.maximum_height) {
        return NV_OF_ERR_INVALID_PARAM;
    }
    ++g_fake.inits;
    g_fake.init_width = parameters->width;
    g_fake.init_height = parameters->height;
    return NV_OF_SUCCESS;
}
NV_OF_STATUS NVOFAPI format_count(NvOFHandle, const NV_OF_BUFFER_USAGE, const NV_OF_MODE, std::uint32_t* const count) {
    *count = 1;
    return NV_OF_SUCCESS;
}
NV_OF_STATUS NVOFAPI format(NvOFHandle, const NV_OF_BUFFER_USAGE usage, const NV_OF_MODE, DXGI_FORMAT* const value) {
    *value = usage == NV_OF_BUFFER_USAGE_INPUT ? DXGI_FORMAT_R8_UNORM
        : usage == NV_OF_BUFFER_USAGE_OUTPUT  ? DXGI_FORMAT_R16G16_SINT
                                              : DXGI_FORMAT_R8_UINT;
    return NV_OF_SUCCESS;
}
bool record_fill(Buffer& buffer, ID3D12Resource* flow, const D3D12_RESOURCE_DESC& texture) {
    ID3D12Device* const device = buffer.context->device.Get();
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT layout{};
    UINT64 bytes = 0;
    device->GetCopyableFootprints(&texture, 0, 1, 0, &layout, nullptr, nullptr, &bytes);
    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = D3D12_HEAP_TYPE_UPLOAD;
    D3D12_RESOURCE_DESC description{};
    description.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    description.Width = bytes;
    description.Height = description.DepthOrArraySize = description.MipLevels = 1;
    description.SampleDesc.Count = 1;
    description.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    std::uint8_t* mapped = nullptr;
    if (FAILED(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &description,
            D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(buffer.upload.GetAddressOf()))) ||
        FAILED(buffer.upload->Map(0, nullptr, reinterpret_cast<void**>(&mapped)))) {
        return false;
    }
    for (UINT row = 0; row < layout.Footprint.Height; ++row) {
        for (UINT column = 0; column < layout.Footprint.Width; ++column) {
            std::memcpy(mapped + std::size_t{row} * layout.Footprint.RowPitch + column * sizeof(kFlow), kFlow,
                sizeof(kFlow));
        }
    }
    buffer.upload->Unmap(0, nullptr);
    if (FAILED(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,
            IID_PPV_ARGS(buffer.allocator.GetAddressOf()))) ||
        FAILED(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, buffer.allocator.Get(), nullptr,
            IID_PPV_ARGS(buffer.fill.GetAddressOf())))) {
        return false;
    }
    D3D12_TEXTURE_COPY_LOCATION from{buffer.upload.Get(), D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT};
    from.PlacedFootprint = layout;
    const D3D12_TEXTURE_COPY_LOCATION to{flow, D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX};
    D3D12_RESOURCE_BARRIER barrier{};
    barrier.Transition = {flow, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, D3D12_RESOURCE_STATE_COMMON,
        D3D12_RESOURCE_STATE_COPY_DEST};
    buffer.fill->ResourceBarrier(1, &barrier);
    buffer.fill->CopyTextureRegion(&to, 0, 0, 0, &from, nullptr);
    std::swap(barrier.Transition.StateBefore, barrier.Transition.StateAfter);
    buffer.fill->ResourceBarrier(1, &barrier);
    return SUCCEEDED(buffer.fill->Close());
}
NV_OF_STATUS NVOFAPI register_resource(NvOFHandle handle, NV_OF_REGISTER_RESOURCE_PARAMS_D3D12* parameters) {
    auto buffer = std::make_unique<Buffer>();
    buffer->context = context_of(handle);
    const D3D12_RESOURCE_DESC description = parameters->resource->GetDesc();
    if (description.Format == DXGI_FORMAT_R16G16_SINT && !record_fill(*buffer, parameters->resource, description)) {
        return NV_OF_ERR_GENERIC;
    }
    buffer->context->queue->Signal(parameters->outputFencePoint.fence, parameters->outputFencePoint.value);
    *parameters->hOFGpuBuffer = reinterpret_cast<NvOFGPUBufferHandle>(buffer.release());
    return NV_OF_SUCCESS;
}
NV_OF_STATUS NVOFAPI unregister_resource(NV_OF_UNREGISTER_RESOURCE_PARAMS_D3D12* parameters) {
    delete buffer_of(parameters->hOFGpuBuffer);
    return NV_OF_SUCCESS;
}
NV_OF_STATUS NVOFAPI execute(NvOFHandle handle, const NV_OF_EXECUTE_INPUT_PARAMS_D3D12* input,
    NV_OF_EXECUTE_OUTPUT_PARAMS_D3D12* output) {
    ID3D12CommandQueue* const queue = context_of(handle)->queue.Get();
    for (std::uint32_t i = 0; i < input->numFencePoints; ++i) {
        queue->Wait(input->fencePoint[i].fence, input->fencePoint[i].value);
    }
    for (const NvOFGPUBufferHandle flow : {output->outputBuffer, output->bwdOutputBuffer}) {
        if (flow != nullptr) {
            ID3D12CommandList* const lists[]{buffer_of(flow)->fill.Get()};
            queue->ExecuteCommandLists(1, lists);
        }
    }
    queue->Signal(output->fencePoint->fence, output->fencePoint->value);
    ++g_fake.executes;
    return NV_OF_SUCCESS;
}
NV_OF_STATUS NVOFAPI destroy(NvOFHandle handle) {
    delete context_of(handle);
    return NV_OF_SUCCESS;
}
NV_OF_STATUS NVOFAPI last_error(NvOFHandle, char text[], std::uint32_t* size) {
    if (text != nullptr && size != nullptr && *size != 0) {
        text[0] = 0;
    }
    return NV_OF_SUCCESS;
}
NV_OF_STATUS NVOFAPI capabilities(NvOFHandle, NV_OF_CAPS capability, std::uint32_t* value, std::uint32_t* size) {
    if (value != nullptr) {
        switch (capability) {
        case NV_OF_CAPS_SUPPORTED_OUTPUT_GRID_SIZES: *value = 4; break;
        case NV_OF_CAPS_WIDTH_MIN:
        case NV_OF_CAPS_HEIGHT_MIN: *value = 32; break;
        case NV_OF_CAPS_WIDTH_MAX: *value = g_fake.maximum_width; break;
        case NV_OF_CAPS_HEIGHT_MAX: *value = g_fake.maximum_height; break;
        default: return NV_OF_ERR_UNSUPPORTED_FEATURE;
        }
    }
    *size = 1;
    return NV_OF_SUCCESS;
}
} // namespace

extern "C" __declspec(dllexport) FakeNvofapi* fake_nvofapi() { return &g_fake; }

// The SDK's header declares it without dllexport.
#pragma comment(linker, "/export:NvOFAPICreateInstanceD3D12")
extern "C" NV_OF_STATUS NVOFAPI NvOFAPICreateInstanceD3D12(
    std::uint32_t, NV_OF_D3D12_API_FUNCTION_LIST* functions) {
    *functions = {create, init, format_count, format, register_resource, unregister_resource, execute, destroy,
        last_error, capabilities};
    return NV_OF_SUCCESS;
}
