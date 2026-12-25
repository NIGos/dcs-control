#include "ngx_abi.hpp"
#include "mock_ngx_parameters.hpp"
#include "../shared/cheeky_gaze_abi.h"
#include <atomic>
#include <cstdio>
#include <algorithm>
#include <d3d12.h>
#include <wrl/client.h>
using namespace cheeky::foveated_dlss;
namespace {
std::atomic<unsigned> creates{}, evaluates{}, releases{};
void* last_warp_parameters{};
unsigned warp_calls{};
CheekyGazeSnapshotV1 fake_gaze{};
using ObserveHandle = void(*)(const NgxHandle*, const NgxParameters*);
ObserveHandle observe_handle{};
using Observe = void(*)(const NgxParameters*);
Observe observe{};
Observe observe_created{};
struct Feature { unsigned id; MockNgxParameters created; NgxHandle* lower{}; };
using Create12 = NgxResult(*)(ID3D12GraphicsCommandList*, unsigned, NgxParameters*, NgxHandle**);
using Evaluate12 = NgxResult(*)(ID3D12GraphicsCommandList*, const NgxHandle*, const NgxParameters*, NgxProgressCallback);
using Evaluate12C = NgxResult(*)(ID3D12GraphicsCommandList*, const NgxHandle*, const NgxParameters*, NgxProgressCallbackC);
using Release12 = NgxResult(*)(NgxHandle*);
Create12 forward_create{};
Evaluate12 forward_evaluate{};
Evaluate12C forward_evaluate_c{};
Release12 forward_release{};
using Create11 = NgxResult(*)(ID3D11DeviceContext*, unsigned, NgxParameters*, NgxHandle**);
using Evaluate11 = NgxResult(*)(ID3D11DeviceContext*, const NgxHandle*, const NgxParameters*, NgxProgressCallback);
using Evaluate11C = NgxResult(*)(ID3D11DeviceContext*, const NgxHandle*, const NgxParameters*, NgxProgressCallbackC);
Create11 forward_create11{};
Evaluate11 forward_evaluate11{};
Evaluate11C forward_evaluate11_c{};
Release12 forward_release11{};
bool fail_evaluation{};
bool copy_nr_color{};
bool copy_sr_color{}, remove_device_next{}; // DCS Control (A1)
std::atomic<bool> in_d3d12_evaluation{}; std::atomic<unsigned> slow_evaluation_ms{}, shutdowns{}; // DCS Control (A1)
void (*observe_shutdown)(){};
bool require_feature_path{};
bool fail_creates{}; std::atomic<unsigned> create_attempts{}; // DCS Control
bool fail_initialization{}, fail_allocation{};
std::atomic<unsigned> initializations{};
unsigned fail_next{};
NgxResult evaluate(const NgxHandle* handle, const NgxParameters* params) {
    ++evaluates;
    if (observe_created) observe_created(&reinterpret_cast<const Feature*>(handle)->created);
    if (observe) observe(params);
    if (observe_handle) observe_handle(handle, params);
    if (fail_next) { --fail_next; return 0xBAD00007U; }
    return fail_evaluation ? 0xBAD00007U : 1U;
}
}
#define EXPORT extern "C" __declspec(dllexport) __declspec(noinline)
EXPORT unsigned CheekyFakeCreates() { return creates.load(); }
EXPORT unsigned NVSDK_NGX_GetSnippetVersion() { return 0x01360900U; }
EXPORT unsigned CheekyFakeEvaluates() { return evaluates.load(); }
EXPORT unsigned CheekyFakeReleases() { return releases.load(); }
EXPORT void CheekyFakeObserve(Observe callback) { observe = callback; }
EXPORT void CheekyFakeObserveHandle(ObserveHandle callback) { observe_handle = callback; }
EXPORT void CheekyFakeGazeSnapshot(const CheekyGazeSnapshotV1* value) { fake_gaze = *value; }
EXPORT unsigned __cdecl CheekyOpenXR_GetGazeSnapshot(unsigned abi, void* output, unsigned size) {
    if (abi != CHEEKY_GAZE_ABI_VERSION || size < sizeof(fake_gaze) || !output) return 0;
    memcpy(output, &fake_gaze, sizeof(fake_gaze)); return 1;
}
EXPORT void __cdecl CheekyOpenXR_SetSimulatedGaze(unsigned) {}
EXPORT void __cdecl CheekyOpenXR_SetSimulationPattern(unsigned) {}
EXPORT void CheekyFakeObserveCreated(Observe callback) { observe_created = callback; }
EXPORT void CheekyFakeFailEvaluations(bool fail) { fail_evaluation = fail; }
EXPORT void CheekyFakeCopyNrColor(bool enabled) { copy_nr_color = enabled; }
EXPORT void CheekyFakeCopySrColor(bool enabled) { copy_sr_color = enabled; }
// DCS Control (A1 review, M1): D3D12 evaluations take this long; whether one runs now; the D3D11 shutdowns.
EXPORT void CheekyFakeSlowEvaluations(unsigned ms) { slow_evaluation_ms = ms; }
EXPORT bool CheekyFakeInEvaluation() { return in_d3d12_evaluation.load(); }
EXPORT void CheekyFakeObserveShutdown(void (*callback)()) { observe_shutdown = callback; }
EXPORT unsigned CheekyFakeShutdowns() { return shutdowns.load(); }
EXPORT NgxResult NVSDK_NGX_D3D11_Shutdown() { ++shutdowns; if (observe_shutdown) observe_shutdown(); return 1U; }
// DCS exit (2026-12-08): the core's Shutdown1 has the status pointer the SDK's static library passes second. The
// driver writes it unconditionally; here only when it is the pointer the test passed (CheekyFakeExpectShutdownStatus),
// so a lost argument fails the check instead of writing through a stray pointer.
std::atomic<std::uint32_t*> shutdown_status{}, expected_shutdown_status{};
std::atomic<void*> shutdown_r8{}, shutdown_r9{}; // the third and fourth register arguments the core got
EXPORT void CheekyFakeExpectShutdownStatus(std::uint32_t* status) { expected_shutdown_status = status; shutdown_status = nullptr; }
EXPORT std::uint32_t* CheekyFakeShutdownStatus() { return shutdown_status.load(); }
EXPORT void* CheekyFakeShutdownArgument(unsigned index) { return index == 3U ? shutdown_r8.load() : shutdown_r9.load(); }
EXPORT NgxResult NVSDK_NGX_D3D11_Shutdown1(ID3D11Device*, std::uint32_t* status, void* a3, void* a4) {
    ++shutdowns; if (observe_shutdown) observe_shutdown();
    shutdown_status = status; shutdown_r8 = a3; shutdown_r9 = a4;
    if (status != nullptr && status == expected_shutdown_status.load()) *status = 0U;
    return 1U;
}
// DCS Control (A1): the next D3D12 evaluation removes its device (ID3D12Device5::RemoveDevice) and fails.
EXPORT void CheekyFakeRemoveDeviceOnNextEvaluation(bool enabled) { remove_device_next = enabled; }
EXPORT void CheekyFakeRequireFeaturePath(bool enabled) { require_feature_path = enabled; }
EXPORT void CheekyFakeFailInitialization(bool fail) { fail_initialization = fail; }
EXPORT void CheekyFakeFailAllocation(bool fail) { fail_allocation = fail; }
EXPORT void CheekyFakeFailCreates(bool fail) { fail_creates = fail; }
EXPORT unsigned CheekyFakeCreateAttempts() { return create_attempts.load(); }
EXPORT unsigned CheekyFakeInitializations() { return initializations.load(); }
EXPORT void CheekyFakeFailNextEvaluations(unsigned count) { fail_next = count; }
// A separately loaded copy acts as the core runtime and deliberately wraps the
// lower handle. Cache these addresses before Cheeky installs its real detours.
EXPORT void CheekyFakeForwardTo(HMODULE lower, bool use_c) {
    forward_create = reinterpret_cast<Create12>(GetProcAddress(lower, "NVSDK_NGX_D3D12_CreateFeature"));
    forward_release = reinterpret_cast<Release12>(GetProcAddress(lower, "NVSDK_NGX_D3D12_ReleaseFeature"));
    forward_evaluate = use_c ? nullptr : reinterpret_cast<Evaluate12>(GetProcAddress(lower, "NVSDK_NGX_D3D12_EvaluateFeature"));
    forward_evaluate_c = use_c ? reinterpret_cast<Evaluate12C>(GetProcAddress(lower, "NVSDK_NGX_D3D12_EvaluateFeature_C")) : nullptr;
}
EXPORT void CheekyFakeForwardDX11To(HMODULE lower) {
    forward_create11 = reinterpret_cast<Create11>(GetProcAddress(lower, "NVSDK_NGX_D3D11_CreateFeature"));
    forward_evaluate11 = reinterpret_cast<Evaluate11>(GetProcAddress(lower, "NVSDK_NGX_D3D11_EvaluateFeature"));
    forward_evaluate11_c = reinterpret_cast<Evaluate11C>(GetProcAddress(lower, "NVSDK_NGX_D3D11_EvaluateFeature_C"));
    forward_release11 = reinterpret_cast<Release12>(GetProcAddress(lower, "NVSDK_NGX_D3D11_ReleaseFeature"));
}
// Only the test fixture exports these stubs. No real AFW binary is executed.
EXPORT void InitDevice() {}
EXPORT void InitFrameWarp() {}
EXPORT void __stdcall EvaluateFrameWarp(void* parameters) { last_warp_parameters = parameters; ++warp_calls; }
EXPORT void* CheekyFakeLastWarpParameters() { return last_warp_parameters; }
EXPORT unsigned CheekyFakeWarpCalls() { return warp_calls; }
// The hook harness loads a second copy as its optional feature-18 runtime.
EXPORT NgxResult NVSDK_NGX_D3D12_Init_Ext(unsigned long long, const wchar_t*, ID3D12Device*, unsigned, const void* common) {
    ++initializations;
    if (fail_initialization) return 0xBAD00002U;
    if (require_feature_path) {
        const auto* info = static_cast<const NgxFeatureCommonInfo*>(common);
        bool found{};
        if (info && info->path_list.paths) {
            for (unsigned i = 0; i < info->path_list.count; ++i) {
                const std::wstring file = std::wstring(info->path_list.paths[i]) + L"\\nvngx_dlss.dll";
                found = found || GetFileAttributesW(file.c_str()) != INVALID_FILE_ATTRIBUTES;
            }
        }
        if (!found) return 0xBAD0000BU;
    }
    wchar_t path[MAX_PATH]{};
    return GetModuleFileNameW(nullptr, path, MAX_PATH) ? 1U : 0xBAD00007U;
}
EXPORT NgxResult NVSDK_NGX_D3D12_AllocateParameters(NgxParameters** out) {
    if (fail_allocation) { *out = nullptr; return 0xBAD00003U; }
    *out = new MockNgxParameters; return 1U;
}
EXPORT NgxResult NVSDK_NGX_D3D12_DestroyParameters(NgxParameters* params) { delete static_cast<MockNgxParameters*>(params); return 1U; }
// Audit 2026-12-08 (M10): 0 D3D12 Shutdown1, 1 D3D11 ReleaseFeature, 2 D3D12 ReleaseFeature; arguments 2-4.
std::atomic<void*> core_arguments[3][3]{};
std::atomic<unsigned> status_calls{}, bad_status_calls{};
std::atomic<bool> strict_status{true};
EXPORT void CheekyFakeStrictStatus(bool on) { strict_status = on; }
bool status_call(void* a2, void* a3, void* a4) {
    ULONG_PTR low{}, high{};
    GetCurrentThreadStackLimits(&low, &high);
    const auto at = reinterpret_cast<ULONG_PTR>(a2);
    const bool good = a3 == nullptr && a4 == nullptr && at >= low && at + 16U <= high && (at & 15U) == 0U &&
        static_cast<std::uint64_t*>(a2)[0] == 0xFFFFFFFFULL && static_cast<std::uint64_t*>(a2)[1] == 0U;
    if (good) { *static_cast<std::uint64_t*>(a2) = 0U; ++status_calls; } else ++bad_status_calls;
    return good;
}
EXPORT unsigned CheekyFakeStatusCalls() { return status_calls.load(); }
EXPORT unsigned CheekyFakeBadStatusCalls() { return bad_status_calls.load(); }
void record_core_arguments(unsigned which, void* a2, void* a3, void* a4) {
    core_arguments[which][0] = a2; core_arguments[which][1] = a3; core_arguments[which][2] = a4;
}
EXPORT void* CheekyFakeCoreArgument(unsigned which, unsigned index) {
    return which < 3U && index >= 2U && index <= 4U ? core_arguments[which][index - 2U].load() : nullptr;
}
EXPORT NgxResult NVSDK_NGX_D3D12_Shutdown1(ID3D12Device*, void* a2, void* a3, void* a4) {
    record_core_arguments(0U, a2, a3, a4);
    if (!status_call(a2, a3, a4) && strict_status.load()) {
        std::fputs("FAIL: the transport's NGX D3D12 Shutdown1 got no status pointer of its own\n", stderr);
        std::fflush(stderr);
        TerminateProcess(GetCurrentProcess(), 0xBAD5U);
    }
    return 1U;
}
EXPORT NgxResult NVSDK_NGX_D3D11_Init(unsigned long long, const wchar_t*, ID3D11Device*, const void*, unsigned) { return 1U; }
EXPORT NgxResult NVSDK_NGX_D3D12_Init(unsigned long long, const wchar_t*, ID3D12Device*, const void*, unsigned) { return 1U; }
EXPORT NgxResult NVSDK_NGX_D3D11_CreateFeature(ID3D11DeviceContext* context, unsigned feature, NgxParameters* params, NgxHandle** out) {
    ++create_attempts;
    if (fail_creates) return 0xBAD00009U;
    NgxHandle* lower{};
    if (forward_create11) {
        const auto result = forward_create11(context, feature, params, &lower);
        if (!ngx_succeeded(result)) return result;
    }
    *out=reinterpret_cast<NgxHandle*>(new Feature{++creates, *static_cast<MockNgxParameters*>(params), lower}); return 1U;
}
EXPORT NgxResult NVSDK_NGX_D3D12_CreateFeature(ID3D12GraphicsCommandList* list, unsigned feature, NgxParameters* params, NgxHandle** out) {
    ++create_attempts;
    if (fail_creates) return 0xBAD00009U;
    NgxHandle* lower{};
    if (forward_create) {
        const auto result = forward_create(list, feature, params, &lower);
        if (!ngx_succeeded(result)) return result;
    }
    *out=reinterpret_cast<NgxHandle*>(new Feature{++creates, *static_cast<MockNgxParameters*>(params), lower}); return 1U;
}
EXPORT NgxResult NVSDK_NGX_D3D11_EvaluateFeature(ID3D11DeviceContext* context, const NgxHandle* handle, const NgxParameters* params, NgxProgressCallback callback) {
    const auto result = evaluate(handle, params);
    return ngx_succeeded(result) && forward_evaluate11 ? forward_evaluate11(context, reinterpret_cast<const Feature*>(handle)->lower, params, callback) : result;
}
EXPORT NgxResult NVSDK_NGX_D3D11_EvaluateFeature_C(ID3D11DeviceContext* context, const NgxHandle* handle, const NgxParameters* params, NgxProgressCallbackC callback) {
    const auto result = evaluate(handle, params);
    return ngx_succeeded(result) && forward_evaluate11_c ? forward_evaluate11_c(context, reinterpret_cast<const Feature*>(handle)->lower, params, callback) : result;
}
EXPORT NgxResult NVSDK_NGX_D3D12_EvaluateFeature(ID3D12GraphicsCommandList* list, const NgxHandle* handle, const NgxParameters* params, NgxProgressCallback callback) {
    struct Running { Running() { in_d3d12_evaluation = true; if (const auto ms = slow_evaluation_ms.load()) Sleep(ms); }
        ~Running() { in_d3d12_evaluation = false; } } running; // DCS Control (A1 review, M1)
    const auto result = evaluate(handle, params);
    if (ngx_succeeded(result) && forward_evaluate)
        return forward_evaluate(list, reinterpret_cast<const Feature*>(handle)->lower, params, callback);
    if (ngx_succeeded(result) && forward_evaluate_c)
        return forward_evaluate_c(list, reinterpret_cast<const Feature*>(handle)->lower, params, nullptr);
    if (remove_device_next) { // DCS Control (A1): the device is removed during this evaluation
        remove_device_next = false;
        Microsoft::WRL::ComPtr<ID3D12Device5> device;
        if (SUCCEEDED(list->GetDevice(IID_PPV_ARGS(&device)))) device->RemoveDevice();
        return 0xBAD00007U;
    }
    if (ngx_succeeded(result) && copy_sr_color) { // DCS Control (A1): SR output = its input, tiled
        ID3D12Resource* color{}; ID3D12Resource* output{};
        params->Get("Color", &color); params->Get("Output", &output);
        if (color && output) {
            const auto in = color->GetDesc(); const auto out = output->GetDesc();
            D3D12_RESOURCE_BARRIER barriers[2]{};
            barriers[0].Type = barriers[1].Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
            barriers[0].Transition = {color, 0, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COPY_SOURCE};
            barriers[1].Transition = {output, 0, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_DEST};
            list->ResourceBarrier(2, barriers);
            D3D12_TEXTURE_COPY_LOCATION destination{}, source{};
            destination.pResource = output; destination.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            source.pResource = color; source.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            for (UINT y = 0; y < out.Height; y += in.Height)
                for (UINT x = 0; x < static_cast<UINT>(out.Width); x += static_cast<UINT>(in.Width)) {
                    const D3D12_BOX box{0U, 0U, 0U, static_cast<UINT>((std::min)(in.Width, out.Width - x)),
                        (std::min)(in.Height, out.Height - y), 1U};
                    list->CopyTextureRegion(&destination, x, y, 0U, &source, &box);
                }
            for (auto& barrier : barriers) std::swap(barrier.Transition.StateBefore, barrier.Transition.StateAfter);
            list->ResourceBarrier(2, barriers);
        }
    }
    if (ngx_succeeded(result) && copy_nr_color) {
        ID3D12Resource* color{}; ID3D12Resource* output{};
        params->Get("DLSSNR.Color", &color); params->Get("DLSSNR.Output", &output);
        if (color && output) {
            D3D12_RESOURCE_BARRIER barriers[2]{};
            barriers[0].Type = barriers[1].Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
            barriers[0].Transition = {color, 0, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COPY_SOURCE};
            barriers[1].Transition = {output, 0, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_DEST};
            list->ResourceBarrier(2, barriers); list->CopyResource(output, color);
            for (auto& barrier : barriers) std::swap(barrier.Transition.StateBefore, barrier.Transition.StateAfter);
            list->ResourceBarrier(2, barriers);
        }
    }
    return result;
}
EXPORT NgxResult NVSDK_NGX_D3D12_EvaluateFeature_C(ID3D12GraphicsCommandList* list, const NgxHandle* handle, const NgxParameters* params, NgxProgressCallbackC callback) {
    const auto result = evaluate(handle, params);
    if (ngx_succeeded(result) && forward_evaluate)
        return forward_evaluate(list, reinterpret_cast<const Feature*>(handle)->lower, params, nullptr);
    if (ngx_succeeded(result) && forward_evaluate_c)
        return forward_evaluate_c(list, reinterpret_cast<const Feature*>(handle)->lower, params, callback);
    return result;
}
EXPORT NgxHandle* CheekyFakeNewFeature() { return reinterpret_cast<NgxHandle*>(new Feature{}); }
EXPORT NgxResult NVSDK_NGX_D3D11_ReleaseFeature(NgxHandle* handle, void* a2, void* a3, void* a4) {
    record_core_arguments(1U, a2, a3, a4);
    static_cast<void>(status_call(a2, a3, a4));
    auto* feature = reinterpret_cast<Feature*>(handle);
    if (forward_release11 && feature->lower) forward_release11(feature->lower);
    ++releases; delete feature; return 1U;
}
EXPORT NgxResult NVSDK_NGX_D3D12_ReleaseFeature(NgxHandle* handle, void* a2, void* a3, void* a4) {
    record_core_arguments(2U, a2, a3, a4);
    auto* feature = reinterpret_cast<Feature*>(handle);
    if (forward_release && feature->lower) forward_release(feature->lower);
    ++releases; delete feature; return 1U;
}

// Dispatchable Vulkan handles are opaque in discovery-only tests; no GPU work.
using CreateVk = NgxResult(*)(void*, unsigned, NgxParameters*, NgxHandle**);
using EvaluateVk = NgxResult(*)(void*, const NgxHandle*, const NgxParameters*, NgxProgressCallback);
CreateVk forward_create_vk{};
EvaluateVk forward_evaluate_vk{};
Release12 forward_release_vk{};
EXPORT void CheekyFakeForwardVulkanTo(HMODULE lower) {
    forward_create_vk = reinterpret_cast<CreateVk>(GetProcAddress(lower, "NVSDK_NGX_VULKAN_CreateFeature"));
    forward_evaluate_vk = reinterpret_cast<EvaluateVk>(GetProcAddress(lower, "NVSDK_NGX_VULKAN_EvaluateFeature"));
    forward_release_vk = reinterpret_cast<Release12>(GetProcAddress(lower, "NVSDK_NGX_VULKAN_ReleaseFeature"));
}
EXPORT NgxResult NVSDK_NGX_VULKAN_CreateFeature(void* cmd, unsigned type, NgxParameters* params, NgxHandle** out) {
    NgxHandle* lower{};
    if (forward_create_vk) {
        const auto result = forward_create_vk(cmd, type, params, &lower);
        if (!ngx_succeeded(result)) return result;
    }
    *out = reinterpret_cast<NgxHandle*>(new Feature{++creates, *static_cast<MockNgxParameters*>(params), lower}); return 1U;
}
EXPORT NgxResult NVSDK_NGX_VULKAN_EvaluateFeature(void* cmd, const NgxHandle* handle, const NgxParameters* params, NgxProgressCallback cb) {
    const auto result = evaluate(handle, params);
    if (ngx_succeeded(result) && forward_evaluate_vk)
        return forward_evaluate_vk(cmd, reinterpret_cast<const Feature*>(handle)->lower, params, cb);
    return result;
}
EXPORT NgxResult NVSDK_NGX_VULKAN_ReleaseFeature(NgxHandle* handle) {
    auto* feature = reinterpret_cast<Feature*>(handle);
    if (forward_release_vk && feature->lower) forward_release_vk(feature->lower);
    ++releases; delete feature; return 1U;
}
