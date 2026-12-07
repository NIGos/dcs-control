// VRAM audit item C, the cheapest experiment (2026-12-07): does ID3D12Device::Evict of a SHARED texture free memory
// while another process still has it open, as OFXR's lazy runtime swapchains are (their images are made by the
// OpenXR runtime on OFXR's D3D12 device, inside DCS.exe, and opened by the compositor process)?
//
// Two processes: this one (the "layer", creator) makes N shared committed textures on its D3D12 device and clears
// them; a child copy of this program (the "compositor", opener) opens them through NT handles with D3D11 (as a D3D11
// compositor would) or D3D12, and touches them on its GPU. Then the layer Evicts them, the child closes them, the
// layer makes them resident again (synchronously, then with ID3D12Device3::EnqueueMakeResident and a fence). After
// every step each process reports DXGI QueryVideoMemoryInfo (local segment, CurrentUsage and Budget) and the parent
// reads the board's memory.used from nvidia-smi. A private case (no opener) runs the same steps for comparison.
//
// Output: one line per step, `step=<name> case=<case> layer_mb=<usage> compositor_mb=<usage> board_mb=<used>
// layer_budget_mb=<budget> ms=<time of the step's call>`, then `verdict ...` lines (see the end of main).
//
// Usage: evictshare.exe [--textures 3] [--width 1952] [--height 1928] [--array 2] [--opener d3d11|d3d12]
//        [--settle-ms 500] [--busy-flag <path>]
// A GPU test: run it only through run.ps1 (quiet.lock, no pilot-busy flag, no DCS). It writes nothing to disk.
#define NOMINMAX
#define _CRT_SECURE_NO_WARNINGS
#include <windows.h>
#include <d3d11_4.h>
#include <d3d12.h>
#include <dxgi1_6.h>
#include <wrl/client.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "d3d12.lib")
#pragma comment(lib, "dxgi.lib")

using Microsoft::WRL::ComPtr;

namespace {

struct Options {
    int textures = 3;
    UINT width = 1952;
    UINT height = 1928;
    UINT array = 2;
    std::string opener = "d3d11";
    int settle_ms = 500;
    std::string busy_flag;
};

double mb(UINT64 bytes) { return static_cast<double>(bytes) / (1024.0 * 1024.0); }

ComPtr<IDXGIAdapter3> pick_adapter() {
    ComPtr<IDXGIFactory6> factory;
    if (FAILED(CreateDXGIFactory2(0, IID_PPV_ARGS(&factory)))) return nullptr;
    ComPtr<IDXGIAdapter1> best;
    SIZE_T best_memory = 0;
    for (UINT i = 0;; ++i) {
        ComPtr<IDXGIAdapter1> adapter;
        if (factory->EnumAdapters1(i, &adapter) == DXGI_ERROR_NOT_FOUND) break;
        DXGI_ADAPTER_DESC1 desc{};
        adapter->GetDesc1(&desc);
        if ((desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) != 0) continue;
        if (desc.DedicatedVideoMemory > best_memory) {
            best_memory = desc.DedicatedVideoMemory;
            best = adapter;
        }
    }
    ComPtr<IDXGIAdapter3> adapter3;
    if (best) best.As(&adapter3);
    return adapter3;
}

DXGI_QUERY_VIDEO_MEMORY_INFO local_info(IDXGIAdapter3* adapter) {
    DXGI_QUERY_VIDEO_MEMORY_INFO info{};
    if (adapter) adapter->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &info);
    return info;
}

// The board's used memory (all processes), from nvidia-smi; -1 when it cannot be read.
double board_used_mb() {
    FILE* pipe = _popen("nvidia-smi --query-gpu=memory.used --format=csv,noheader,nounits 2>nul", "r");
    if (!pipe) return -1;
    char line[128]{};
    double value = -1;
    if (std::fgets(line, sizeof(line), pipe)) value = std::atof(line);
    _pclose(pipe);
    return value;
}

// ---------------------------------------------------------------------------------------------------------------
// The child ("compositor"): reads commands on stdin, answers one line each on stdout.
//   open <d3d11|d3d12> <handle>...   open the NT handles (already duplicated into this process) and touch them
//   report                           -> "usage <MB> <budget MB>"
//   close                            release everything opened
//   quit
int child_main() {
    ComPtr<IDXGIAdapter3> adapter = pick_adapter();
    if (!adapter) { std::printf("error no adapter\n"); std::fflush(stdout); return 1; }
    ComPtr<ID3D11Device> d11;
    ComPtr<ID3D11DeviceContext> d11_context;
    ComPtr<ID3D12Device> d12;
    ComPtr<ID3D12CommandQueue> queue;
    ComPtr<ID3D12CommandAllocator> allocator;
    ComPtr<ID3D12GraphicsCommandList> list;
    ComPtr<ID3D12Fence> fence;
    UINT64 fence_value = 0;
    std::vector<ComPtr<ID3D11Texture2D>> textures11;
    std::vector<ComPtr<ID3D12Resource>> textures12;
    char line[4096];
    while (std::fgets(line, sizeof(line), stdin)) {
        std::string command(line);
        while (!command.empty() && (command.back() == '\n' || command.back() == '\r')) command.pop_back();
        if (command.rfind("open ", 0) == 0) {
            char api[16]{};
            int offset = 0;
            std::sscanf(command.c_str() + 5, "%15s%n", api, &offset);
            const char* cursor = command.c_str() + 5 + offset;
            std::vector<HANDLE> handles;
            unsigned long long value = 0;
            int consumed = 0;
            while (std::sscanf(cursor, " %llx%n", &value, &consumed) == 1) {
                handles.push_back(reinterpret_cast<HANDLE>(static_cast<std::uintptr_t>(value)));
                cursor += consumed;
            }
            bool ok = true;
            if (std::strcmp(api, "d3d11") == 0) {
                if (!d11) {
                    const D3D_FEATURE_LEVEL level = D3D_FEATURE_LEVEL_11_1;
                    ok = SUCCEEDED(D3D11CreateDevice(adapter.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr, 0, &level, 1,
                        D3D11_SDK_VERSION, &d11, nullptr, &d11_context));
                }
                ComPtr<ID3D11Device1> d11_1;
                ok = ok && SUCCEEDED(d11.As(&d11_1));
                for (HANDLE handle : handles) {
                    ComPtr<ID3D11Texture2D> texture;
                    ok = ok && SUCCEEDED(d11_1->OpenSharedResource1(handle, IID_PPV_ARGS(&texture)));
                    CloseHandle(handle);
                    if (texture) textures11.push_back(texture);
                }
                // Touch: one texel of every slice into a staging texture, read back (the GPU used them).
                if (ok && !textures11.empty()) {
                    D3D11_TEXTURE2D_DESC desc{};
                    textures11[0]->GetDesc(&desc);
                    D3D11_TEXTURE2D_DESC staging_desc{1, 1, 1, 1, desc.Format, {1, 0}, D3D11_USAGE_STAGING, 0,
                        D3D11_CPU_ACCESS_READ, 0};
                    ComPtr<ID3D11Texture2D> staging;
                    ok = SUCCEEDED(d11->CreateTexture2D(&staging_desc, nullptr, &staging));
                    for (auto& texture : textures11) {
                        for (UINT slice = 0; ok && slice < desc.ArraySize; ++slice) {
                            const D3D11_BOX box{0, 0, 0, 1, 1, 1};
                            d11_context->CopySubresourceRegion(staging.Get(), 0, 0, 0, 0, texture.Get(), slice, &box);
                            D3D11_MAPPED_SUBRESOURCE mapped{};
                            if (SUCCEEDED(d11_context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped)))
                                d11_context->Unmap(staging.Get(), 0);
                        }
                    }
                }
            } else {
                if (!d12) {
                    ok = SUCCEEDED(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_12_0, IID_PPV_ARGS(&d12)));
                    D3D12_COMMAND_QUEUE_DESC queue_desc{D3D12_COMMAND_LIST_TYPE_DIRECT};
                    ok = ok && SUCCEEDED(d12->CreateCommandQueue(&queue_desc, IID_PPV_ARGS(&queue)));
                    ok = ok && SUCCEEDED(d12->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocator)));
                    ok = ok && SUCCEEDED(d12->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence)));
                }
                for (HANDLE handle : handles) {
                    ComPtr<ID3D12Resource> texture;
                    ok = ok && SUCCEEDED(d12->OpenSharedHandle(handle, IID_PPV_ARGS(&texture)));
                    CloseHandle(handle);
                    if (texture) textures12.push_back(texture);
                }
                // Touch: a 1x1 region copy of slice 0 into a readback buffer, waited on.
                if (ok && !textures12.empty()) {
                    D3D12_HEAP_PROPERTIES readback{D3D12_HEAP_TYPE_READBACK};
                    D3D12_RESOURCE_DESC buffer{D3D12_RESOURCE_DIMENSION_BUFFER, 0, 512, 1, 1, 1, DXGI_FORMAT_UNKNOWN,
                        {1, 0}, D3D12_TEXTURE_LAYOUT_ROW_MAJOR, D3D12_RESOURCE_FLAG_NONE};
                    ComPtr<ID3D12Resource> target;
                    ok = SUCCEEDED(d12->CreateCommittedResource(&readback, D3D12_HEAP_FLAG_NONE, &buffer,
                        D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&target)));
                    ok = ok && SUCCEEDED(allocator->Reset());
                    if (ok && !list) ok = SUCCEEDED(d12->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator.Get(), nullptr, IID_PPV_ARGS(&list)));
                    else if (ok) ok = SUCCEEDED(list->Reset(allocator.Get(), nullptr));
                    for (auto& texture : textures12) {
                        if (!ok) break;
                        D3D12_TEXTURE_COPY_LOCATION dst{target.Get(), D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT};
                        dst.PlacedFootprint.Footprint = {texture->GetDesc().Format, 1, 1, 1, 256};
                        D3D12_TEXTURE_COPY_LOCATION src{texture.Get(), D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX};
                        src.SubresourceIndex = 0;
                        const D3D12_BOX box{0, 0, 0, 1, 1, 1};
                        list->CopyTextureRegion(&dst, 0, 0, 0, &src, &box);
                    }
                    if (ok) {
                        list->Close();
                        ID3D12CommandList* lists[] = {list.Get()};
                        queue->ExecuteCommandLists(1, lists);
                        queue->Signal(fence.Get(), ++fence_value);
                        HANDLE event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
                        fence->SetEventOnCompletion(fence_value, event);
                        WaitForSingleObject(event, 5000);
                        CloseHandle(event);
                    }
                }
            }
            std::printf(ok ? "ok\n" : "error open\n");
        } else if (command == "report") {
            const auto info = local_info(adapter.Get());
            std::printf("usage %.1f %.1f\n", mb(info.CurrentUsage), mb(info.Budget));
        } else if (command == "close") {
            textures11.clear();
            textures12.clear();
            if (d11_context) { d11_context->ClearState(); d11_context->Flush(); }
            std::printf("ok\n");
        } else if (command == "quit") {
            std::printf("ok\n");
            std::fflush(stdout);
            return 0;
        } else {
            std::printf("error unknown\n");
        }
        std::fflush(stdout);
    }
    return 0;
}

// ---------------------------------------------------------------------------------------------------------------
// The parent ("layer").
struct Child {
    PROCESS_INFORMATION process{};
    HANDLE to_child = nullptr;
    HANDLE from_child = nullptr;
    bool start() {
        SECURITY_ATTRIBUTES inherit{sizeof(inherit), nullptr, TRUE};
        HANDLE child_in_read = nullptr, child_out_write = nullptr;
        if (!CreatePipe(&child_in_read, &to_child, &inherit, 0)) return false;
        if (!CreatePipe(&from_child, &child_out_write, &inherit, 0)) return false;
        SetHandleInformation(to_child, HANDLE_FLAG_INHERIT, 0);
        SetHandleInformation(from_child, HANDLE_FLAG_INHERIT, 0);
        wchar_t path[MAX_PATH]{};
        GetModuleFileNameW(nullptr, path, MAX_PATH);
        std::wstring command = L"\"" + std::wstring(path) + L"\" --child";
        STARTUPINFOW startup{sizeof(startup)};
        startup.dwFlags = STARTF_USESTDHANDLES;
        startup.hStdInput = child_in_read;
        startup.hStdOutput = child_out_write;
        startup.hStdError = GetStdHandle(STD_ERROR_HANDLE);
        const BOOL created = CreateProcessW(nullptr, command.data(), nullptr, nullptr, TRUE,
            CREATE_NO_WINDOW | BELOW_NORMAL_PRIORITY_CLASS, nullptr, nullptr, &startup, &process);
        CloseHandle(child_in_read);
        CloseHandle(child_out_write);
        return created != FALSE;
    }
    std::string call(const std::string& command) {
        const std::string line = command + "\n";
        DWORD written = 0;
        WriteFile(to_child, line.data(), static_cast<DWORD>(line.size()), &written, nullptr);
        std::string answer;
        char c = 0;
        DWORD read = 0;
        while (ReadFile(from_child, &c, 1, &read, nullptr) && read == 1 && c != '\n') answer.push_back(c);
        while (!answer.empty() && answer.back() == 13) answer.pop_back(); // the child's stdout is in text mode
        return answer;
    }
    double usage_mb() {
        const std::string answer = call("report");
        double usage = -1, budget = -1;
        std::sscanf(answer.c_str(), "usage %lf %lf", &usage, &budget);
        return usage;
    }
    void stop() {
        if (to_child) { call("quit"); CloseHandle(to_child); to_child = nullptr; }
        if (process.hProcess) {
            WaitForSingleObject(process.hProcess, 5000);
            CloseHandle(process.hProcess);
            CloseHandle(process.hThread);
            process.hProcess = nullptr;
        }
        if (from_child) { CloseHandle(from_child); from_child = nullptr; }
    }
};

struct Layer {
    ComPtr<IDXGIAdapter3> adapter;
    ComPtr<ID3D12Device3> device;
    ComPtr<ID3D12CommandQueue> queue;
    ComPtr<ID3D12CommandAllocator> allocator;
    ComPtr<ID3D12GraphicsCommandList> list;
    ComPtr<ID3D12DescriptorHeap> rtv_heap;
    ComPtr<ID3D12Fence> fence;
    UINT64 fence_value = 0;
    std::vector<ComPtr<ID3D12Resource>> textures;

    bool init() {
        adapter = pick_adapter();
        if (!adapter) return false;
        ComPtr<ID3D12Device> base;
        if (FAILED(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_12_0, IID_PPV_ARGS(&base)))) return false;
        if (FAILED(base.As(&device))) return false;
        D3D12_COMMAND_QUEUE_DESC queue_desc{D3D12_COMMAND_LIST_TYPE_DIRECT};
        return SUCCEEDED(device->CreateCommandQueue(&queue_desc, IID_PPV_ARGS(&queue))) &&
            SUCCEEDED(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocator))) &&
            SUCCEEDED(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence)));
    }
    void wait_idle() {
        queue->Signal(fence.Get(), ++fence_value);
        HANDLE event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        fence->SetEventOnCompletion(fence_value, event);
        WaitForSingleObject(event, 10000);
        CloseHandle(event);
    }
    // N shared committed RGBA8 sRGB textures (the swapchain images' shape), every slice cleared on the GPU.
    bool create(const Options& options, bool shared) {
        textures.clear();
        D3D12_HEAP_PROPERTIES heap{D3D12_HEAP_TYPE_DEFAULT};
        D3D12_RESOURCE_DESC desc{};
        desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        desc.Width = options.width;
        desc.Height = options.height;
        desc.DepthOrArraySize = static_cast<UINT16>(options.array);
        desc.MipLevels = 1;
        desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
        desc.SampleDesc.Count = 1;
        desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET | (shared ? D3D12_RESOURCE_FLAG_ALLOW_SIMULTANEOUS_ACCESS : D3D12_RESOURCE_FLAG_NONE);
        const D3D12_HEAP_FLAGS flags = shared ? D3D12_HEAP_FLAG_SHARED : D3D12_HEAP_FLAG_NONE;
        for (int i = 0; i < options.textures; ++i) {
            ComPtr<ID3D12Resource> texture;
            if (FAILED(device->CreateCommittedResource(&heap, flags, &desc, D3D12_RESOURCE_STATE_RENDER_TARGET,
                    nullptr, IID_PPV_ARGS(&texture)))) return false;
            textures.push_back(texture);
        }
        D3D12_DESCRIPTOR_HEAP_DESC heap_desc{D3D12_DESCRIPTOR_HEAP_TYPE_RTV, 1};
        if (!rtv_heap && FAILED(device->CreateDescriptorHeap(&heap_desc, IID_PPV_ARGS(&rtv_heap)))) return false;
        const D3D12_CPU_DESCRIPTOR_HANDLE rtv = rtv_heap->GetCPUDescriptorHandleForHeapStart();
        for (auto& texture : textures) {
            for (UINT slice = 0; slice < options.array; ++slice) {
                allocator->Reset();
                if (!list) device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator.Get(), nullptr, IID_PPV_ARGS(&list));
                else list->Reset(allocator.Get(), nullptr);
                D3D12_RENDER_TARGET_VIEW_DESC view{};
                view.Format = desc.Format;
                view.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2DARRAY;
                view.Texture2DArray.FirstArraySlice = slice;
                view.Texture2DArray.ArraySize = 1;
                device->CreateRenderTargetView(texture.Get(), &view, rtv);
                const float colour[4] = {0.25f, 0.5f, 0.75f, 1.0f};
                list->ClearRenderTargetView(rtv, colour, 0, nullptr);
                list->Close();
                ID3D12CommandList* lists[] = {list.Get()};
                queue->ExecuteCommandLists(1, lists);
                wait_idle();
            }
        }
        return true;
    }
    std::vector<ID3D12Pageable*> pageables() {
        std::vector<ID3D12Pageable*> out;
        for (auto& texture : textures) out.push_back(texture.Get());
        return out;
    }
};

struct Reporter {
    Layer* layer;
    Child* child;
    int settle_ms;
    double board_before = -1;
    void step(const char* name, const char* case_name, double call_ms) {
        std::this_thread::sleep_for(std::chrono::milliseconds(settle_ms));
        const auto info = local_info(layer->adapter.Get());
        const double compositor = child ? child->usage_mb() : -1;
        std::printf("step=%s case=%s layer_mb=%.1f compositor_mb=%.1f board_mb=%.0f layer_budget_mb=%.1f ms=%.3f\n",
            name, case_name, mb(info.CurrentUsage), compositor, board_used_mb(), mb(info.Budget), call_ms);
        std::fflush(stdout);
    }
};

double elapsed_ms(std::chrono::steady_clock::time_point since) {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - since).count();
}

// One case: create, (open in the child), Evict, (child closes), MakeResident, EnqueueMakeResident.
bool run_case(const Options& options, const char* case_name, bool with_opener) {
    Layer layer;
    if (!layer.init()) { std::printf("error case=%s device\n", case_name); return false; }
    Child child;
    if (with_opener && !child.start()) { std::printf("error case=%s child\n", case_name); return false; }
    Reporter report{&layer, with_opener ? &child : nullptr, options.settle_ms};
    report.step("baseline", case_name, 0);
    auto t = std::chrono::steady_clock::now();
    if (!layer.create(options, with_opener)) { std::printf("error case=%s create\n", case_name); child.stop(); return false; }
    report.step("created", case_name, elapsed_ms(t));
    if (with_opener) {
        std::string command = "open " + options.opener;
        for (auto& texture : layer.textures) {
            HANDLE shared = nullptr;
            if (FAILED(layer.device->CreateSharedHandle(texture.Get(), nullptr, GENERIC_ALL, nullptr, &shared))) {
                std::printf("error case=%s shared handle\n", case_name);
                child.stop();
                return false;
            }
            HANDLE in_child = nullptr;
            DuplicateHandle(GetCurrentProcess(), shared, child.process.hProcess, &in_child, 0, FALSE,
                DUPLICATE_SAME_ACCESS);
            CloseHandle(shared);
            char hex[32];
            std::snprintf(hex, sizeof(hex), " %llx", static_cast<unsigned long long>(reinterpret_cast<std::uintptr_t>(in_child)));
            command += hex;
        }
        const std::string answer = child.call(command);
        if (answer != "ok") { std::printf("error case=%s child open: %s\n", case_name, answer.c_str()); child.stop(); return false; }
        report.step("opened", case_name, 0);
    }
    auto pageables = layer.pageables();
    t = std::chrono::steady_clock::now();
    const HRESULT evicted = layer.device->Evict(static_cast<UINT>(pageables.size()), pageables.data());
    report.step(SUCCEEDED(evicted) ? "evicted" : "evict_failed", case_name, elapsed_ms(t));
    if (with_opener) {
        child.call("close");
        report.step("opener_closed", case_name, 0);
    }
    t = std::chrono::steady_clock::now();
    const HRESULT resident = layer.device->MakeResident(static_cast<UINT>(pageables.size()), pageables.data());
    report.step(SUCCEEDED(resident) ? "made_resident" : "make_resident_failed", case_name, elapsed_ms(t));
    // Again, the asynchronous way: Evict, then EnqueueMakeResident with a fence; the time is until the fence.
    layer.device->Evict(static_cast<UINT>(pageables.size()), pageables.data());
    report.step("evicted_again", case_name, 0);
    t = std::chrono::steady_clock::now();
    const UINT64 value = ++layer.fence_value;
    const HRESULT enqueued = layer.device->EnqueueMakeResident(D3D12_RESIDENCY_FLAG_NONE,
        static_cast<UINT>(pageables.size()), pageables.data(), layer.fence.Get(), value);
    const double enqueue_call_ms = elapsed_ms(t);
    if (SUCCEEDED(enqueued)) {
        HANDLE event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        layer.fence->SetEventOnCompletion(value, event);
        WaitForSingleObject(event, 10000);
        CloseHandle(event);
    }
    std::printf("enqueue_make_resident case=%s call_ms=%.3f until_fence_ms=%.3f hr=0x%08lx\n", case_name,
        enqueue_call_ms, elapsed_ms(t), static_cast<unsigned long>(enqueued));
    report.step(SUCCEEDED(enqueued) ? "enqueued_resident" : "enqueue_failed", case_name, elapsed_ms(t));
    layer.textures.clear();
    report.step("destroyed", case_name, 0);
    child.stop();
    return true;
}

} // namespace

int main(int argc, char** argv) {
    Options options;
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        auto next = [&](void) -> const char* { return i + 1 < argc ? argv[++i] : ""; };
        if (arg == "--child") return child_main();
        if (arg == "--textures") options.textures = std::atoi(next());
        else if (arg == "--width") options.width = static_cast<UINT>(std::atoi(next()));
        else if (arg == "--height") options.height = static_cast<UINT>(std::atoi(next()));
        else if (arg == "--array") options.array = static_cast<UINT>(std::atoi(next()));
        else if (arg == "--opener") options.opener = next();
        else if (arg == "--settle-ms") options.settle_ms = std::atoi(next());
        else if (arg == "--busy-flag") options.busy_flag = next();
    }
    if (!options.busy_flag.empty() && GetFileAttributesA(options.busy_flag.c_str()) != INVALID_FILE_ATTRIBUTES) {
        std::printf("refused: %s exists\n", options.busy_flag.c_str());
        return 2;
    }
    const double nominal = mb(static_cast<UINT64>(options.width) * options.height * 4 * options.array * options.textures);
    std::printf("evictshare textures=%d %ux%u array=%u opener=%s nominal_mb=%.1f\n", options.textures, options.width,
        options.height, options.array, options.opener.c_str(), nominal);
    const bool shared_ok = run_case(options, "shared", true);
    const bool private_ok = run_case(options, "private", false);
    std::printf("done shared=%d private=%d\n", shared_ok ? 1 : 0, private_ok ? 1 : 0);
    return shared_ok && private_ok ? 0 : 1;
}
