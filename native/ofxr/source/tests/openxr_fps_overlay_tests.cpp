#include "xrfg/openxr_fps_overlay.hpp"
#include "xrfg/helmet_view.hpp"
#include <openxr/openxr_platform.h>
#include <windows.h>
#include <dxgi1_6.h>
#include <wrl/client.h>
#include <array>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

using Microsoft::WRL::ComPtr;
namespace {
void check(bool pass, const char* message) { if (!pass) throw std::runtime_error(message); }
void write_position(const std::filesystem::path& ini, const wchar_t* position) {
    // Match the tray's file replacement, not the Win32 profile writer/cache.
    const std::filesystem::path temporary = ini.wstring() + L".tmp";
    {
        std::ofstream stream(temporary, std::ios::binary | std::ios::trunc);
        stream << "[overlay]\r\nposition=";
        for (const wchar_t* c = position; *c; ++c) stream << static_cast<char>(*c);
        stream << "\r\n";
        stream.flush();
        check(static_cast<bool>(stream), "write atomic INI");
    }
    check(MoveFileExW(temporary.c_str(), ini.c_str(),
        MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0, "replace atomic INI");
}
template<class T> T handle(std::uintptr_t value) { return reinterpret_cast<T>(value); }
const auto session = handle<XrSession>(2);
const auto overlay_space = handle<XrSpace>(4);
const auto overlay_chain = handle<XrSwapchain>(5);
ComPtr<ID3D12Device> device;
ComPtr<ID3D12CommandQueue> queue;
ComPtr<ID3D11Device> device11;
std::vector<ComPtr<ID3D12Resource>> textures;
std::vector<ComPtr<ID3D11Texture2D>> textures11;
unsigned created{}, destroyed{}, space_created{}, space_destroyed{}, acquires{}, waits{}, releases{}, ends{};
unsigned acquired_index{}, last_released{}, width{}, height{};
bool timeout_next = true, fail_end{}, unsupported{}, d3d11{};
// DCS Control (0045): an upload made while the runtime's xrEndFrame runs (as
// the presenter's does, on its own thread), from inside the fake one.
xrfg::OpenXrFpsOverlay* upload_inside_end{};
const XrFrameEndInfo* upload_inside_end_info{};
bool upload_inside_end_skipped{};
const XrCompositionLayerBaseHeader* expected_layer{};
const void* expected_next{};
unsigned expected_count{1}, observed_count{};
XrPosef last_pose{};
bool probe{}, bad_format{}, invalid_pose{}, refuse_surface{};
unsigned locations{};
XrTime locate_time=123;
XrPosef locate_base{{0,0,0,1},{-.25f,0,0}};
XrResult XRAPI_CALL locate(XrSpace space, XrSpace reference, XrTime time, XrSpaceLocation* output) {
    check(space == handle<XrSpace>(99) && reference == overlay_space && time == locate_time, "wrong marker source");
    ++locations;
    output->pose = locate_base;
    output->locationFlags = invalid_pose ? 0 : XR_SPACE_LOCATION_POSITION_VALID_BIT | XR_SPACE_LOCATION_ORIENTATION_VALID_BIT;
    return XR_SUCCESS;
}
// DCS Control (0149): an ini source (the layer gives the live watcher's).
xrfg::OverlayIniValues source_values{};
bool source_known{};
unsigned source_calls{};
bool test_ini_source(xrfg::OverlayIniValues& values) noexcept {
    ++source_calls;
    if (!source_known) return false;
    values = source_values;
    return true;
}
void set_source_position(const wchar_t* position) {
    source_values = {};
    for (std::size_t i = 0; position[i] != 0 && i + 1 < source_values.position.size(); ++i)
        source_values.position[i] = position[i];
    const wchar_t off[] = L"off";
    for (std::size_t i = 0; off[i] != 0; ++i) source_values.panel_position[i] = off[i];
    source_values.foveated_layers = 0;
}
XrResult XRAPI_CALL create_space(XrSession, const XrReferenceSpaceCreateInfo* info, XrSpace* output) {
    check(info->referenceSpaceType == XR_REFERENCE_SPACE_TYPE_VIEW && info->poseInReferenceSpace.orientation.w == 1,
          "overlay must own a VIEW space");
    ++space_created; *output = overlay_space; return XR_SUCCESS;
}
XrResult XRAPI_CALL destroy_space(XrSpace space) {
    check(space == overlay_space, "destroyed app space"); ++space_destroyed; return XR_SUCCESS;
}
XrResult XRAPI_CALL formats(XrSession, std::uint32_t capacity, std::uint32_t* count, std::int64_t* output) {
    *count = 1; if (capacity) output[0] = bad_format ? DXGI_FORMAT_UNKNOWN : DXGI_FORMAT_R8G8B8A8_UNORM; return XR_SUCCESS;
}
XrResult XRAPI_CALL properties(XrInstance, XrSystemId, XrSystemProperties* output) {
    output->graphicsProperties = {4096, 4096, 2}; return XR_SUCCESS;
}
XrResult XRAPI_CALL create_chain(XrSession, const XrSwapchainCreateInfo* info, XrSwapchain* output) {
    if (refuse_surface && info->width == 64) return XR_ERROR_LIMIT_REACHED;
    check(info->arraySize == 1 && info->sampleCount == 1 && info->format == DXGI_FORMAT_R8G8B8A8_UNORM,
          "overlay swapchain geometry/format");
    check((info->usageFlags & XR_SWAPCHAIN_USAGE_TRANSFER_DST_BIT) != 0, "upload usage missing");
    width = info->width; height = info->height;
    if (d3d11) {
        textures11.resize(3);
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = width; desc.Height = height; desc.MipLevels = desc.ArraySize = desc.SampleDesc.Count = 1;
        desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        for (auto& texture : textures11) check(SUCCEEDED(device11->CreateTexture2D(&desc, nullptr, &texture)), "D3D11 texture");
    } else {
        textures.resize(3);
        D3D12_HEAP_PROPERTIES heap{}; heap.Type = D3D12_HEAP_TYPE_DEFAULT;
        D3D12_RESOURCE_DESC desc{};
        desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        desc.Width = width; desc.Height = height; desc.DepthOrArraySize = desc.MipLevels = desc.SampleDesc.Count = 1;
        desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
        for (auto& texture : textures) check(SUCCEEDED(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE,
            &desc, D3D12_RESOURCE_STATE_RENDER_TARGET, nullptr, IID_PPV_ARGS(&texture))), "D3D12 texture");
    }
    ++created; *output = overlay_chain; return XR_SUCCESS;
}
XrResult XRAPI_CALL destroy_chain(XrSwapchain chain) {
    check(chain == overlay_chain, "destroyed app swapchain"); ++destroyed; return XR_SUCCESS;
}
XrResult XRAPI_CALL enumerate(XrSwapchain, std::uint32_t capacity, std::uint32_t* count, XrSwapchainImageBaseHeader* output) {
    *count = 3;
    if (capacity) {
        if (d3d11) { auto* images = reinterpret_cast<XrSwapchainImageD3D11KHR*>(output);
            for (unsigned i = 0; i < 3; ++i) images[i].texture = textures11[i].Get();
        } else { auto* images = reinterpret_cast<XrSwapchainImageD3D12KHR*>(output);
            for (unsigned i = 0; i < 3; ++i) images[i].texture = textures[i].Get(); }
    }
    return XR_SUCCESS;
}
XrResult XRAPI_CALL acquire(XrSwapchain, const XrSwapchainImageAcquireInfo*, std::uint32_t* index) {
    acquired_index = acquires++ % 3; *index = acquired_index; return XR_SUCCESS;
}
XrResult XRAPI_CALL wait(XrSwapchain, const XrSwapchainImageWaitInfo* info) {
    check(info->timeout == 0, "overlay adds a blocking image wait"); ++waits;
    if (timeout_next) { timeout_next = false; return XR_TIMEOUT_EXPIRED; } return XR_SUCCESS;
}
XrResult XRAPI_CALL release(XrSwapchain, const XrSwapchainImageReleaseInfo*) {
    ++releases; last_released = acquired_index; return XR_SUCCESS;
}
XrResult XRAPI_CALL end(XrSession, const XrFrameEndInfo* info) {
    ++ends;
    if (auto* const overlay = std::exchange(upload_inside_end, nullptr)) {
        const unsigned before[]{acquires, waits, releases};
        overlay->application_frame(upload_inside_end_info);
        upload_inside_end_skipped =
            acquires == before[0] && waits == before[1] && releases == before[2];
    }
    observed_count = info->layerCount;
    check(info->next == expected_next, "lost frame next chain");
    if (info->layerCount) check(info->layers[0] == expected_layer, "mutated original projection");
    if (info->layerCount > expected_count) {
        check(info->layerCount == expected_count + 1, "wrong layer count");
        const auto* quad = reinterpret_cast<const XrCompositionLayerQuad*>(info->layers[expected_count]);
        check(quad->type == XR_TYPE_COMPOSITION_LAYER_QUAD && quad->space == overlay_space &&
            quad->subImage.swapchain == overlay_chain &&
            quad->eyeVisibility == (probe ? XR_EYE_VISIBILITY_RIGHT : XR_EYE_VISIBILITY_BOTH),
            "invalid overlay quad");
        check(releases > 0 && quad->subImage.imageRect.extent.width == static_cast<int>(width), "unreleased overlay image");
        check(quad->layerFlags == XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT,
              "overlay must blend premultiplied source alpha");
        check(probe ? (width == 64 && height == 64) : width == height * 2, "overlay aspect ratio");
        last_pose = quad->pose;
    }
    if (fail_end) { fail_end = false; return XR_ERROR_RUNTIME_FAILURE; }
    return XR_SUCCESS;
}
XrResult XRAPI_CALL get(XrInstance, const char* name, PFN_xrVoidFunction* output) {
    *output = nullptr;
    if (unsupported) return XR_ERROR_FUNCTION_UNSUPPORTED;
#define FN(n, f) if (std::strcmp(name, n) == 0) { *output = reinterpret_cast<PFN_xrVoidFunction>(f); return XR_SUCCESS; }
    FN("xrCreateReferenceSpace", create_space) FN("xrDestroySpace", destroy_space)
    FN("xrCreateSwapchain", create_chain) FN("xrDestroySwapchain", destroy_chain)
    FN("xrEnumerateSwapchainFormats", formats) FN("xrEnumerateSwapchainImages", enumerate)
    FN("xrAcquireSwapchainImage", acquire) FN("xrWaitSwapchainImage", wait) FN("xrReleaseSwapchainImage", release)
    FN("xrGetSystemProperties", properties)
    FN("xrLocateSpace", locate)
#undef FN
    return XR_ERROR_FUNCTION_UNSUPPORTED;
}

// Test-only GPU readback proves that the production overlay actually uploaded
// its red/green bitmap. Production contains no such readbacks or queue drains.
std::size_t pixel_count(std::uint32_t wanted) {
    if (d3d11) {
        auto desc = D3D11_TEXTURE2D_DESC{}; textures11[last_released]->GetDesc(&desc);
        desc.Usage = D3D11_USAGE_STAGING; desc.BindFlags = 0; desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        ComPtr<ID3D11Texture2D> staging;
        check(SUCCEEDED(device11->CreateTexture2D(&desc, nullptr, &staging)), "staging11");
        ComPtr<ID3D11DeviceContext> context; device11->GetImmediateContext(&context);
        context->CopyResource(staging.Get(), textures11[last_released].Get());
        D3D11_MAPPED_SUBRESOURCE mapped{};
        check(SUCCEEDED(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped)), "map11");
        std::size_t result{};
        for (unsigned y = 0; y < height; ++y) {
            auto* row = reinterpret_cast<const std::uint32_t*>(static_cast<const char*>(mapped.pData) + y * mapped.RowPitch);
            for (unsigned x = 0; x < width; ++x) result += row[x] == wanted;
        }
        context->Unmap(staging.Get(), 0); return result;
    }
    const auto desc = textures[last_released]->GetDesc();
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{}; UINT64 bytes{};
    device->GetCopyableFootprints(&desc, 0, 1, 0, &footprint, nullptr, nullptr, &bytes);
    D3D12_HEAP_PROPERTIES heap{}; heap.Type = D3D12_HEAP_TYPE_READBACK;
    D3D12_RESOURCE_DESC buffer{}; buffer.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    buffer.Width = bytes; buffer.Height = buffer.DepthOrArraySize = buffer.MipLevels = buffer.SampleDesc.Count = 1;
    buffer.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    ComPtr<ID3D12Resource> readback;
    ComPtr<ID3D12CommandAllocator> allocator;
    ComPtr<ID3D12GraphicsCommandList> list;
    ComPtr<ID3D12Fence> fence;
    check(SUCCEEDED(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &buffer,
        D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&readback))), "readback12");
    check(SUCCEEDED(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocator))), "allocator12");
    check(SUCCEEDED(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator.Get(), nullptr, IID_PPV_ARGS(&list))), "list12");
    D3D12_RESOURCE_BARRIER barrier{}; barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    barrier.Transition.pResource = textures[last_released].Get();
    barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_RENDER_TARGET;
    barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE;
    barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    list->ResourceBarrier(1, &barrier);
    D3D12_TEXTURE_COPY_LOCATION source{}, dest{};
    source.pResource = textures[last_released].Get(); source.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    dest.pResource = readback.Get(); dest.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT; dest.PlacedFootprint = footprint;
    list->CopyTextureRegion(&dest, 0, 0, 0, &source, nullptr);
    std::swap(barrier.Transition.StateBefore, barrier.Transition.StateAfter); list->ResourceBarrier(1, &barrier);
    check(SUCCEEDED(list->Close()), "close12");
    ID3D12CommandList* lists[]{list.Get()}; queue->ExecuteCommandLists(1, lists);
    check(SUCCEEDED(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence))), "fence12");
    check(SUCCEEDED(queue->Signal(fence.Get(), 1)), "signal12");
    HANDLE event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    check(event && SUCCEEDED(fence->SetEventOnCompletion(1, event)), "event12");
    check(WaitForSingleObject(event, 60000) == WAIT_OBJECT_0, "GPU readback timed out"); CloseHandle(event);
    void* mapped{}; const D3D12_RANGE range{0, static_cast<SIZE_T>(bytes)};
    check(SUCCEEDED(readback->Map(0, &range, &mapped)), "map12");
    std::size_t result{};
    for (unsigned y = 0; y < height; ++y) {
        const auto* row = reinterpret_cast<const std::uint32_t*>(static_cast<const char*>(mapped) + footprint.Offset + y * footprint.Footprint.RowPitch);
        for (unsigned x = 0; x < width; ++x) result += row[x] == wanted;
    }
    const D3D12_RANGE empty{}; readback->Unmap(0, &empty); return result;
}
}

// 0244: 18 Dec, Xa. Source and display XrTimes and roles in presenter order
// (13126..13149, bridge log 280069..280573). Poses are generated: the trace
// doesn't contain the rig's full projections. The missing pair is n3,n4.
static void xa(const std::filesystem::path& ini, bool gate_busy) {
    struct Slot { XrTime source, display; unsigned role; };
    constexpr Slot burst[] = {
        {381956854683,381956877687,1}, {381979088283,381967970687,2}, {381979088283,381979089287,1},
        {382001314583,381990190887,2}, {382001314583,382001305887,1}, {382023533283,382012426487,2},
        {382023533283,382023535187,1}, {382045748583,382034648787,2}, {382045748583,382045770687,1},
        {382067968783,382056869687,2}, {382067968783,382067967259,1}, {382090204383,382090200587,2},
        {382090204383,382101314087,1}, {382112426683,382112439687,2}, {382112426683,382123550087,1},
        {382134647583,382134646387,2}, {382134647583,382145756187,1}, {382167978483,382156874487,2},
        {382167978483,382167978787,1}, {382190217583,382179092587,2}, {382190217583,382190201287,1},
        {382212424283,382201311887,2}, {382212424283,382212431387,1}, {382234652383,382223544187,2}
    };
    xrfg::OpenXrFpsOverlay overlay(handle<XrInstance>(1),session,1,get,end,
        device.Get(),queue.Get(),device11.Get(),ini,nullptr);
    bool blocked=false;
    overlay.set_runtime_gate([&](const std::function<void()>& fn) {
        if (blocked && gate_busy) return false;
        fn();
        return true;
    });
    struct Frame {
        XrCompositionLayerProjectionView views[2]{};
        XrCompositionLayerProjection layer{XR_TYPE_COMPOSITION_LAYER_PROJECTION};
        const XrCompositionLayerBaseHeader* ptr{};
        XrFrameEndInfo info{XR_TYPE_FRAME_END_INFO};
        XrPosef inverse{};
    } frames[24];
    for (unsigned i=0;i<24;++i) {
        auto& b=frames[i];
        const float half=float(double(burst[i].source-burst[0].source)*1.e-9*75.*3.14159265/360.);
        const XrQuaternionf yaw{0,std::sin(half),0,std::cos(half)};
        b.inverse={{0,-yaw.y,0,yaw.w},{0,0,0}};
        for (int eye=0;eye<2;++eye) {
            auto& v=b.views[eye];
            v.type=XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW;
            v.pose={yaw,xrfg::helmet_view::point({yaw,{}},{eye?.032f:-.032f,0,0})};
            v.fov={-.8f,.8f,.8f,-.8f};
            v.subImage.imageRect.extent={5424,5356};
        }
        b.layer.views=b.views; b.layer.viewCount=2; b.layer.space=handle<XrSpace>(99);
        b.ptr=reinterpret_cast<const XrCompositionLayerBaseHeader*>(&b.layer);
        b.info.layerCount=1; b.info.layers=&b.ptr; b.info.next=expected_next;
        b.info.displayTime=burst[i].source;
    }
    auto sample=[&](unsigned i) {
        locate_time=burst[i].source; locate_base=frames[i].inverse;
        overlay.application_frame(&frames[i].info);
    };
    const unsigned prior=releases, prior_locations=locations;
    sample(0); sample(1);
    unsigned seen=0, missing=0;
    XrPosef last_good{};
    for(unsigned i=0;i<24;++i){
        if (!i) {
            // While n0 is inside downstream end, the application reaches
            // xrEndFrame for the source that will become n3 and n4.
            blocked=true;
            locate_time=burst[3].source; locate_base=frames[3].inverse;
            upload_inside_end=&overlay;
            upload_inside_end_info=&frames[3].info;
        }
        if(i>=3 && i%2 && i+2<24) sample(i+2);
        auto submitted=frames[i].info;
        submitted.displayTime=burst[i].display;
        expected_layer=frames[i].ptr;
        check(overlay.end_frame(&submitted,burst[i].role==2)==XR_SUCCESS,"Xa rejected");
        blocked=false;
        if(observed_count==2) {
            ++seen;
            if (i==2) last_good=last_pose;
            if (i==3 || i==4) check(!std::memcmp(&last_pose,&last_good,sizeof(last_pose)),"held pose changed");
            check(std::abs(last_pose.position.x-(.032f+.125f*std::tan(.8f)))<1.e-6f,"Xa registration");
        } else missing|=1u<<i;
    }
    std::cout << "Xa " << (gate_busy?"gate":"presenting") << " " << seen << "/24 missing mask " << missing << '\n';
    check(seen==24 && releases==prior+1,"Xa blink or re-upload");
    check(locations==prior_locations+12 && upload_inside_end_skipped,"wrong Xa overlap");

    // Future source has no sample in the ring. Both queued halves and a
    // repeat must retain the last VIEW pose, even with no key match at all.
    auto& next=frames[23];
    next.info.displayTime=burst[23].display+11111111;
    for (auto& v:next.views) v.pose.position.x+=.1f;
    const auto held=last_pose;
    for (int path=0;path<3;++path) {
        check(overlay.end_frame(&next.info,path==0,path!=2)==XR_SUCCESS && observed_count==2 &&
            !std::memcmp(&held,&last_pose,sizeof(held)),"no-key hold");
        next.info.displayTime+=11111111;
    }
    // A real locate failure must also hold. Fresh samples then take over.
    invalid_pose=true;
    locate_time=next.info.displayTime;
    overlay.application_frame(&next.info);
    check(locations==prior_locations+13,"invalid sample not attempted");
    check(overlay.end_frame(&next.info,false)==XR_SUCCESS && observed_count==2,"invalid locate blink");
    invalid_pose=false;
    next.info.displayTime+=22222222;
    locate_time=next.info.displayTime;
    overlay.application_frame(&next.info);
    check(overlay.end_frame(&next.info,false)==XR_SUCCESS && observed_count==2 &&
          std::abs(last_pose.position.x-held.position.x)>.05f,"fresh pose did not replace hold");
    check(releases==prior+1,"recovery uploaded another cross");

    xrfg::helmet_view::LastGood cache;
    XrCompositionLayerQuad quad{XR_TYPE_COMPOSITION_LAYER_QUAD};
    quad.space=overlay_space; quad.eyeVisibility=XR_EYE_VISIBILITY_RIGHT;
    quad.subImage.swapchain=overlay_chain; quad.subImage.imageRect.extent={64,64};
    quad.pose=last_pose;
    cache.accept(&next.info,quad,5);
    check(cache.reuse(&next.info,quad,5) && !cache.reuse(&next.info,quad,6),"same handle, new release");
    auto changed=quad;
    changed.eyeVisibility=XR_EYE_VISIBILITY_LEFT;
    check(!cache.reuse(&next.info,changed,5),"held wrong eye");
    next.views[1].fov.angleLeft-=.01f;
    check(!cache.reuse(&next.info,quad,5),"held changed field");
    check(overlay.end_frame(&next.info,false)==XR_SUCCESS && observed_count==1,"wrong field overlay");
    next.views[1].fov=frames[0].views[1].fov;
    next.views[0].pose.position.x+=.01f;
    check(!cache.reuse(&next.info,quad,5),"held across IPD change");
    next.views[0].pose.position.x-=.01f;
    next.layer.space=handle<XrSpace>(100);
    check(!cache.reuse(&next.info,quad,5),"held across space change");
    next.layer.space=handle<XrSpace>(99);
    overlay.suspend();
    check(overlay.end_frame(&next.info,false)==XR_SUCCESS && observed_count==1,"suspended marker");
}

int main(int argc, char** argv) {
    const auto ini = std::filesystem::temp_directory_path() /
        (L"ofxr-overlay-test-" + std::to_wstring(GetCurrentProcessId()) + L".ini");
    try {
        SetEnvironmentVariableA("DCSVR_HELMET_HOTKEY", nullptr);
        d3d11 = argc > 1 && std::string(argv[1]) == "d3d11";
        if (d3d11) {
            check(SUCCEEDED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0,
                D3D11_SDK_VERSION, &device11, nullptr, nullptr)), "WARP D3D11");
        } else {
            ComPtr<IDXGIFactory4> factory; ComPtr<IDXGIAdapter> warp;
            check(SUCCEEDED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))) &&
                SUCCEEDED(factory->EnumWarpAdapter(IID_PPV_ARGS(&warp))), "WARP adapter");
            check(SUCCEEDED(D3D12CreateDevice(warp.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device))), "WARP D3D12");
            D3D12_COMMAND_QUEUE_DESC desc{};
            check(SUCCEEDED(device->CreateCommandQueue(&desc, IID_PPV_ARGS(&queue))), "queue12");
        }
        XrCompositionLayerProjectionView view{XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW};
        view.fov = {-0.8f, 0.8f, 0.8f, -0.8f};
        view.subImage.imageRect.extent = {2688, 2784};
        XrCompositionLayerProjection projection{XR_TYPE_COMPOSITION_LAYER_PROJECTION};
        projection.space = handle<XrSpace>(99); projection.viewCount = 1; projection.views = &view;
        expected_layer = reinterpret_cast<XrCompositionLayerBaseHeader*>(&projection);
        std::array<const XrCompositionLayerBaseHeader*, 2> original{expected_layer, expected_layer};
        XrFrameEndInfo info{XR_TYPE_FRAME_END_INFO}; info.layerCount = 1; info.layers = original.data();
        const XrBaseInStructure extension{XR_TYPE_UNKNOWN}; expected_next = &extension; info.next = expected_next;
        write_position(ini, L"upper_right");
        {
            xrfg::OpenXrFpsOverlay overlay(handle<XrInstance>(1), session, 1, get, end,
                device.Get(), queue.Get(), device11.Get(), ini, nullptr);
            overlay.application_frame(&info);
            check(acquires == 1 && waits == 1 && releases == 0, "timeout ownership violated");
            check(overlay.end_frame(&info, false) == XR_SUCCESS && observed_count == 1, "uninitialized quad submitted");
            std::this_thread::sleep_for(std::chrono::milliseconds(260));
            overlay.application_frame(&info);
            check(acquires == 1 && waits == 2 && releases == 1, "must retry same acquired image after timeout");
            check(overlay.end_frame(&info, false) == XR_SUCCESS && observed_count == 2, "fallback missing overlay");
            check(pixel_count(0xff5050ffu) > 100, "inactive bitmap missing red on GPU");
            check(pixel_count(0) > static_cast<std::size_t>(width) * height / 2,
                  "numeric overlay background must be transparent on GPU");
            check(last_pose.position.x > 0 && last_pose.position.y > 0, "default quadrant");
            check(last_pose.position.x > 0.879f && last_pose.position.x < 0.881f &&
                  last_pose.position.y > 0.779f && last_pose.position.y < 0.781f,
                  "runtime quad must move left and down without changing quadrant");
            const unsigned release_count = releases;
            overlay.application_frame(&info);
            check(releases == release_count, "upload unthrottled");
            check(overlay.end_frame(&info, true) == XR_SUCCESS && overlay.metrics().active, "successful synthetic not active");
            std::this_thread::sleep_for(std::chrono::milliseconds(260));
            overlay.application_frame(&info);
            check(overlay.end_frame(&info, false) == XR_SUCCESS && observed_count == 2, "original loses overlay");
            check(pixel_count(0xff70eb40u) > 100, "active bitmap missing green on GPU");
            XrFrameEndInfo empty = info; empty.layerCount = 0; empty.layers = nullptr;
            const float before_empty = overlay.metrics().submitted_fps;
            check(overlay.end_frame(&empty, true) == XR_SUCCESS && observed_count == 0, "added overlay to shouldRender=false/empty frame");
            check(overlay.metrics().submitted_fps < before_empty + 0.1f, "counted empty synthetic");
            std::this_thread::sleep_for(std::chrono::milliseconds(600));
            fail_end = true;
            check(overlay.end_frame(&info, true) == XR_ERROR_RUNTIME_FAILURE && !overlay.metrics().active, "failed end marked active");
            for (auto name : {L"upper_left", L"lower_left", L"lower_right", L"upper_right", L"off"}) {
                write_position(ini, name);
                std::this_thread::sleep_for(std::chrono::milliseconds(260));
                overlay.application_frame(&info);
                check(overlay.end_frame(&info, false) == XR_SUCCESS, "position frame");
                if (std::wstring(name) == L"off") {
                    check(observed_count == 1, "live Off failed");
                    check(!overlay.marker_placement(), "Off left diagnostic marker enabled");
                }
                else {
                    check(observed_count == 2, "position lost overlay");
                    check(overlay.marker_placement().has_value(), "visible counter has no marker placement");
                    const auto text = std::wstring(name);
                    check((last_pose.position.x < 0) == (text.find(L"left") != text.npos) &&
                          (last_pose.position.y > 0) == (text.find(L"upper") != text.npos), "live quadrant wrong");
                }
            }
            // DCS Control (0149): with an ini source the refresh takes the
            // source's values, not the file's (which says off here), at the
            // next refresh as a file change did; a source with no reading
            // leaves the file to it, as before.
            {
                overlay.set_ini_source(&test_ini_source);
                for (auto name : {L"lower_left", L"upper_left"}) {
                    source_known = true;
                    set_source_position(name);
                    const unsigned calls = source_calls;
                    std::this_thread::sleep_for(std::chrono::milliseconds(260));
                    overlay.application_frame(&info);
                    check(source_calls == calls + 1, "ini source: one read per refresh");
                    check(overlay.end_frame(&info, false) == XR_SUCCESS && observed_count == 2,
                        "ini source: its position, not the file's off");
                    const auto text = std::wstring(name);
                    check((last_pose.position.x < 0) == (text.find(L"left") != text.npos) &&
                          (last_pose.position.y > 0) == (text.find(L"upper") != text.npos),
                        "ini source: quadrant wrong");
                }
                source_known = false;
                std::this_thread::sleep_for(std::chrono::milliseconds(260));
                overlay.application_frame(&info);
                check(overlay.end_frame(&info, false) == XR_SUCCESS && observed_count == 1,
                    "ini source without a reading: the file's off");
                overlay.set_ini_source(nullptr);
            }
            write_position(ini, L"upper_right");
            std::this_thread::sleep_for(std::chrono::milliseconds(260)); overlay.application_frame(&info);
            info.layerCount = expected_count = 2;
            check(overlay.end_frame(&info, false) == XR_SUCCESS && observed_count == 2, "exceeded runtime maxLayerCount");
            overlay.reset_metrics(); check(!overlay.metrics().active && overlay.metrics().submitted_fps == 0, "session reset");
            info.layerCount = expected_count = 1;
            // Asymmetric/narrow FOV catches accidental fallback to the default
            // 90-degree placement. Flipping image storage must not move the quad.
            const auto saved_fov = view.fov;
            view.fov = {-0.65f, 0.55f, 0.42f, -0.61f};
            for (auto name : {L"upper_left", L"upper_right", L"lower_left", L"lower_right"}) {
                write_position(ini, name);
                std::this_thread::sleep_for(std::chrono::milliseconds(260));
                overlay.application_frame(&info);
                check(overlay.end_frame(&info, false) == XR_SUCCESS && observed_count == 2, "normal FOV placement");
                const auto upright_pose = last_pose;
                std::swap(view.fov.angleUp, view.fov.angleDown);
                std::this_thread::sleep_for(std::chrono::milliseconds(260));
                overlay.application_frame(&info);
                check(overlay.end_frame(&info, false) == XR_SUCCESS && observed_count == 2, "inverted FOV placement");
                check(std::abs(last_pose.position.x - upright_pose.position.x) < 1.0e-6f &&
                      std::abs(last_pose.position.y - upright_pose.position.y) < 1.0e-6f &&
                      std::abs(last_pose.position.z - upright_pose.position.z) < 1.0e-6f,
                      "vertical FOV inversion moved the overlay");
                check(view.fov.angleDown > view.fov.angleUp, "overlay reordered the application's FOV");
                std::swap(view.fov.angleUp, view.fov.angleDown);
            }
            view.fov = saved_fov;
            // DCS Control (0077): four views in one projection layer (the
            // runtime's own quad views): the focus views, narrow and off
            // centre, must not move or shrink the overlay.
            {
                write_position(ini, L"upper_right");
                std::this_thread::sleep_for(std::chrono::milliseconds(260));
                overlay.application_frame(&info);
                check(overlay.end_frame(&info, false) == XR_SUCCESS && observed_count == 2, "stereo placement before quad views");
                const auto stereo_pose = last_pose;
                std::array<XrCompositionLayerProjectionView, 4> quad_views{view, view, view, view};
                quad_views[2].fov = {0.10f, 0.42f, 0.35f, 0.05f};
                quad_views[3].fov = {0.08f, 0.40f, 0.35f, 0.05f};
                quad_views[2].subImage.imageRect.extent = quad_views[3].subImage.imageRect.extent = {2440, 1716};
                XrCompositionLayerProjection quad = projection; quad.viewCount = 4; quad.views = quad_views.data();
                const auto* saved_layer = expected_layer;
                expected_layer = reinterpret_cast<XrCompositionLayerBaseHeader*>(&quad);
                std::array<const XrCompositionLayerBaseHeader*, 2> quad_layers{expected_layer, expected_layer};
                XrFrameEndInfo quad_info = info; quad_info.layers = quad_layers.data();
                std::this_thread::sleep_for(std::chrono::milliseconds(260));
                overlay.application_frame(&quad_info);
                check(overlay.end_frame(&quad_info, false) == XR_SUCCESS && observed_count == 2, "quad views placement");
                check(std::abs(last_pose.position.x - stereo_pose.position.x) < 1.0e-6f &&
                      std::abs(last_pose.position.y - stereo_pose.position.y) < 1.0e-6f,
                      "the focus views of a quad-views layer moved the overlay");
                expected_layer = saved_layer;
                std::this_thread::sleep_for(std::chrono::milliseconds(260));
                overlay.application_frame(&info);
                check(overlay.end_frame(&info, false) == XR_SUCCESS && observed_count == 2, "stereo placement after quad views");
            }
            // DCS Control (0045): a refresh due while the runtime's xrEndFrame
            // runs makes no swapchain call; the next refresh uploads.
            std::this_thread::sleep_for(std::chrono::milliseconds(260));
            upload_inside_end = &overlay;
            upload_inside_end_info = &info;
            upload_inside_end_skipped = false;
            check(overlay.end_frame(&info, false) == XR_SUCCESS && upload_inside_end == nullptr &&
                      upload_inside_end_skipped,
                  "an upload made swapchain calls inside the runtime's xrEndFrame");
            const unsigned releases_after_skip = releases;
            std::this_thread::sleep_for(std::chrono::milliseconds(260));
            overlay.application_frame(&info);
            check(releases == releases_after_skip + 1, "the refresh after a skipped upload did not upload");
            check(overlay.end_frame(&info, false) == XR_SUCCESS && observed_count == 2, "overlay lost after a skipped upload");
            write_position(ini, L"upper_right");
            std::this_thread::sleep_for(std::chrono::milliseconds(260));
            overlay.application_frame(&info);
            check(overlay.end_frame(&info, true) == XR_SUCCESS && observed_count == 2, "overlay visible before manual stop");
            const auto uploads_before_stop = releases;
            overlay.suspend();
            check(!overlay.marker_placement(), "manual stop left diagnostic marker enabled");
            check(overlay.end_frame(&info, false) == XR_SUCCESS && observed_count == 1, "manual stop removes quad immediately");
            overlay.reset_metrics();
            std::this_thread::sleep_for(std::chrono::milliseconds(260));
            overlay.application_frame(&info);
            check(overlay.end_frame(&info, false) == XR_SUCCESS && observed_count == 1 && releases == uploads_before_stop,
                  "stopped overlay never uploads/reappears after refresh or metric reset");
        }
        check(created == 1 && destroyed == 1 && space_created == 1 && space_destroyed == 1, "overlay lifetime leak");
        unsupported = true;
        info.layerCount = expected_count = 2;
        {
            xrfg::OpenXrFpsOverlay overlay(handle<XrInstance>(1), session, 1, get, end,
                device.Get(), queue.Get(), device11.Get(), ini, nullptr);
            overlay.application_frame(&info);
            check(overlay.end_frame(&info, false) == XR_SUCCESS && observed_count == 2, "optional API failure broke game");
        }
        check(!locations, "off called xrLocateSpace");
        unsigned step=0;
        for (int cycle=0; cycle<2; ++cycle) {
            check(xrfg::helmet_view::advance(step)==3 && step==1,"whole switch");
            check(xrfg::helmet_view::advance(step)==1 && step==2,"probe switch");
            check(xrfg::helmet_view::advance(step)==1 && step==0,"standard switch");
        }
        unsupported = false;
        probe = true;
        expected_count = info.layerCount = 1;
        info.displayTime = 123;
        std::array eyes{view,view};
        eyes[0].pose = {{0,0,0,1},{.218f,0,0}};
        eyes[1].pose = {{0,0,0,1},{.282f,0,0}};
        projection.views = eyes.data(); projection.viewCount = 2;
        const auto before = eyes;
        SetEnvironmentVariableA("DCSVR_HELMET_HOTKEY", "marker");
        write_position(ini, L"off");
        for (int failure=0; failure<4; ++failure) {
            bad_format = failure == 1;
            invalid_pose = failure == 2;
            refuse_surface = failure == 3;
            xrfg::OpenXrFpsOverlay overlay(handle<XrInstance>(1), session, 1, get, end,
                device.Get(), queue.Get(), device11.Get(), ini, nullptr);
            info.displayTime = 123;
            overlay.application_frame(&info);
            if (failure) {
                check(overlay.end_frame(&info,false)==XR_SUCCESS && observed_count==1, "failed probe changed composition");
                continue;
            }
            const auto uploaded = releases;
            check(pixel_count(0xffffffffu)==188 && pixel_count(0)==4096-188, "marker alpha footprint");
            for (int path=0; path<4; ++path) {
                info.displayTime += 31;
                check(overlay.end_frame(&info,path==2,path!=3)==XR_SUCCESS && observed_count==2, "probe omitted");
                check(std::abs(last_pose.position.x-(.032f+.125f*std::tan(.8f)))<1.e-6f &&
                    last_pose.position.z==-1 && releases==uploaded, "probe moved or re-uploaded");
            }
            check(!std::memcmp(eyes.data(),before.data(),sizeof(eyes)), "app views mutated");
            eyes[1].pose.position.x += .01f;
            check(overlay.end_frame(&info,true)==XR_SUCCESS && observed_count==1,"wrong pose accepted");
            eyes = before;
            info.layerCount = expected_count = 2;
            check(overlay.end_frame(&info,false)==XR_SUCCESS && observed_count==2,"layer limit");
            info.layerCount = expected_count = 1;
            fail_end = true;
            const auto prior = ends;
            check(overlay.end_frame(&info,false)==XR_ERROR_RUNTIME_FAILURE && ends==prior+1,"end retried or masked");
            check(overlay.end_frame(&info,false)==XR_SUCCESS && observed_count==1,"refusal latch");
        }
        refuse_surface=false;
        xa(ini,false);
        xa(ini,true);
        check(created==destroyed && space_created==space_destroyed,"probe leak");
        std::filesystem::remove(ini);
        std::cout << "Overlay " << (d3d11 ? "D3D11" : "D3D12")
                  << " GPU colors, composition, timeout ownership, live controls, counters and lifetime passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n'; std::error_code ignored; std::filesystem::remove(ini, ignored); return 1;
    }
}
