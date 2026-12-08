// REVIEW-3 §5 (A3): GPU time of a full-texture CopyResource of the sizes OFXR copies, on the hardware adapter.
//
// The earlier scratchpad bench copied a source that was never written: a texture that was only created (or only
// cleared) can be copied from its compression metadata alone, so it reported 116.5 MB in 67.7 us (1.7 TB/s read only),
// above the RTX 5090's memory bandwidth. Here, before every timed copy:
//   - the source is WRITTEN on the GPU by a full-screen draw whose colour is a hash of (pixel, slice, iteration): no two
//     iterations hold the same bytes and the content does not compress (no clear, no constant colour);
//   - optionally ("cold", the default first mode) a 256 MiB buffer copy runs between the write and the copy, so the
//     source is not served from the L2 cache the write just filled ("hot" runs without it; both are printed);
// and the copy alone sits between two timestamps (the write and the L2 flush are outside them).
// Sanity: the written, L2-flushed results are checked against the adapter's memory bandwidth. A copy moves its bytes
// twice (read + write); such a p50 whose (read + write) rate is above the bandwidth is not a measurement (metadata copy,
// timer error): the case prints INVALID and the program exits 4. Hot rows may exceed it legitimately (a texture that
// fits the L2 is read from the cache) and are only labelled. The bandwidth comes from --max-gbps or a table of known adapters (no guess:
// an unknown adapter without --max-gbps refuses to report, exit 5). A control case copies an UNWRITTEN source the same
// way and is printed for comparison only (it is expected to be impossibly fast).
// It also reads one 4x4 block of the destination back after the last copy of each case and checks the pattern.
//
// Usage: copybench.exe [--rounds 6] [--per-round 40] [--pause-ms 2] [--max-gbps <GB/s>] [--adapter-index 0]
// Output: one line per case and mode: MB, n, p10/p50/p90/max us, GB/s (read + write) at p50, verdict.
// Exit: 0 all valid, 2 setup failure, 4 a result above the bandwidth, 5 unknown bandwidth.
#include <d3d12.h>
#include <d3dcompiler.h>
#include <dxgi1_6.h>
#include <windows.h>
#include <wrl/client.h>
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <iterator>
#include <string>
#include <vector>
#pragma comment(lib, "d3d12.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "d3dcompiler.lib")
using Microsoft::WRL::ComPtr;

static void req(HRESULT r, const char* what) {
    if (FAILED(r)) { std::printf("FAIL %s %08lx\n", what, static_cast<unsigned long>(r)); std::exit(2); }
}

// Memory bandwidth of known adapters (GB/s, vendor specifications). Matched on the adapter description.
static double known_bandwidth(const std::wstring& name) {
    struct Known { const wchar_t* key; double gbps; };
    static const Known table[] = {
        {L"RTX 5090", 1792.0}, {L"RTX 5080", 960.0}, {L"RTX 5070 Ti", 896.0}, {L"RTX 5070", 672.0},
        {L"RTX 4090", 1008.0}, {L"RTX 4080 SUPER", 736.0}, {L"RTX 4080", 717.0}, {L"RTX 4070 Ti SUPER", 672.0},
        {L"RTX 3090 Ti", 1008.0}, {L"RTX 3090", 936.0}, {L"RTX 3080 Ti", 912.0},
        {L"RX 7900 XTX", 960.0}, {L"RX 7900 XT", 800.0}, {L"RX 9070 XT", 640.0},
    };
    for (const auto& k : table) if (name.find(k.key) != std::wstring::npos) return k.gbps;
    return 0.0;
}

static const char* k_shader = R"(
cbuffer Params : register(b0) { uint iteration; uint slice; uint width; uint pad; };
float4 vs(uint id : SV_VertexID) : SV_Position {
    float2 uv = float2((id << 1) & 2, id & 2);
    return float4(uv * float2(2, -2) + float2(-1, 1), 0, 1);
}
uint hash(uint x) { x ^= x >> 16; x *= 0x7feb352dU; x ^= x >> 15; x *= 0x846ca68bU; x ^= x >> 16; return x; }
float4 ps(float4 p : SV_Position) : SV_Target {
    uint2 xy = uint2(p.xy);
    uint h = hash(xy.x + xy.y * width + slice * 0x9E3779B9U + iteration * 0x85EBCA6BU);
    return float4(h & 255, (h >> 8) & 255, (h >> 16) & 255, h >> 24) / 255.0;
}
)";

// The same pattern on the CPU (readback check).
static uint32_t pattern(uint32_t x, uint32_t y, uint32_t width, uint32_t slice, uint32_t iteration) {
    uint32_t v = x + y * width + slice * 0x9E3779B9U + iteration * 0x85EBCA6BU;
    v ^= v >> 16; v *= 0x7feb352dU; v ^= v >> 15; v *= 0x846ca68bU; v ^= v >> 16;
    return v; // bytes r,g,b,a = little-endian bytes of v
}

struct Case { const char* name; UINT w, h, slices; };

int main(int argc, char** argv) {
    int rounds = 6, per_round = 40, adapter_index = 0;
    DWORD pause_ms = 2;
    double max_gbps = 0.0;
    for (int i = 1; i + 1 < argc; i += 2) {
        const std::string k = argv[i];
        if (k == "--rounds") rounds = std::atoi(argv[i + 1]);
        else if (k == "--per-round") per_round = std::atoi(argv[i + 1]);
        else if (k == "--pause-ms") pause_ms = static_cast<DWORD>(std::atoi(argv[i + 1]));
        else if (k == "--max-gbps") max_gbps = std::atof(argv[i + 1]);
        else if (k == "--adapter-index") adapter_index = std::atoi(argv[i + 1]);
        else { std::printf("unknown option %s\n", k.c_str()); return 2; }
    }
    if (rounds < 1 || per_round < 1) { std::printf("--rounds and --per-round must be at least 1\n"); return 2; }
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    ComPtr<IDXGIFactory6> factory; req(CreateDXGIFactory2(0, IID_PPV_ARGS(&factory)), "factory");
    ComPtr<IDXGIAdapter1> adapter;
    req(factory->EnumAdapterByGpuPreference(adapter_index, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, IID_PPV_ARGS(&adapter)), "adapter");
    DXGI_ADAPTER_DESC1 ad{}; adapter->GetDesc1(&ad);
    const std::wstring adapter_name = ad.Description;
    if (max_gbps <= 0.0) max_gbps = known_bandwidth(adapter_name);
    std::wprintf(L"adapter %ls, memory bandwidth %.0f GB/s%ls\n", ad.Description, max_gbps,
        max_gbps > 0.0 ? L"" : L" (unknown: pass --max-gbps)");
    if (max_gbps <= 0.0) return 5;

    ComPtr<ID3D12Device> d; req(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_12_0, IID_PPV_ARGS(&d)), "device");
    D3D12_COMMAND_QUEUE_DESC qd{}; qd.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    ComPtr<ID3D12CommandQueue> q; req(d->CreateCommandQueue(&qd, IID_PPV_ARGS(&q)), "queue");
    UINT64 ticks_per_s{}; req(q->GetTimestampFrequency(&ticks_per_s), "timestamp frequency");
    ComPtr<ID3D12CommandAllocator> al; req(d->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&al)), "allocator");
    ComPtr<ID3D12GraphicsCommandList> l;
    req(d->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, al.Get(), nullptr, IID_PPV_ARGS(&l)), "list");
    req(l->Close(), "close");
    ComPtr<ID3D12Fence> fence; req(d->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence)), "fence");
    HANDLE event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    UINT64 fence_value = 0;
    const auto submit_and_wait = [&] {
        req(l->Close(), "close");
        ID3D12CommandList* lists[] = {l.Get()};
        q->ExecuteCommandLists(1, lists);
        req(q->Signal(fence.Get(), ++fence_value), "signal");
        req(fence->SetEventOnCompletion(fence_value, event), "event");
        WaitForSingleObject(event, INFINITE);
        req(d->GetDeviceRemovedReason(), "device removed");
    };

    // Pipeline: full-screen triangle, hash pattern, 4 root constants.
    ComPtr<ID3DBlob> vs, ps, err;
    if (FAILED(D3DCompile(k_shader, std::strlen(k_shader), "copybench", nullptr, nullptr, "vs", "vs_5_0", 0, 0, &vs, &err)) ||
        FAILED(D3DCompile(k_shader, std::strlen(k_shader), "copybench", nullptr, nullptr, "ps", "ps_5_0", 0, 0, &ps, &err))) {
        std::printf("FAIL shader compile: %s\n", err ? static_cast<const char*>(err->GetBufferPointer()) : "?");
        return 2;
    }
    D3D12_ROOT_PARAMETER rp{}; rp.ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    rp.Constants.Num32BitValues = 4; rp.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
    D3D12_ROOT_SIGNATURE_DESC rsd{1, &rp, 0, nullptr, D3D12_ROOT_SIGNATURE_FLAG_NONE};
    ComPtr<ID3DBlob> rs_blob;
    req(D3D12SerializeRootSignature(&rsd, D3D_ROOT_SIGNATURE_VERSION_1, &rs_blob, &err), "root signature serialize");
    ComPtr<ID3D12RootSignature> rs;
    req(d->CreateRootSignature(0, rs_blob->GetBufferPointer(), rs_blob->GetBufferSize(), IID_PPV_ARGS(&rs)), "root signature");
    D3D12_GRAPHICS_PIPELINE_STATE_DESC pd{};
    pd.pRootSignature = rs.Get();
    pd.VS = {vs->GetBufferPointer(), vs->GetBufferSize()};
    pd.PS = {ps->GetBufferPointer(), ps->GetBufferSize()};
    pd.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
    pd.SampleMask = UINT_MAX;
    pd.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID; pd.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
    pd.RasterizerState.DepthClipEnable = TRUE;
    pd.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    pd.NumRenderTargets = 1; pd.RTVFormats[0] = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB; // OFXR's eye format
    pd.SampleDesc.Count = 1;
    ComPtr<ID3D12PipelineState> pso; req(d->CreateGraphicsPipelineState(&pd, IID_PPV_ARGS(&pso)), "pipeline");

    // The sizes OFXR copies (as in the earlier bench), plus the unwritten-source control.
    const Case cases[] = {
        {"eye 5424x5356 RGBA8 sRGB (non-foveated, per eye)", 5424, 5356, 1},
        {"eye pair 5424x5356x2 array", 5424, 5356, 2},
        {"focus 1952x1928x2", 1952, 1928, 2},
        {"periphery 1076x1060x2", 1076, 1060, 2},
    };
    const UINT max_slices = 2;
    D3D12_DESCRIPTOR_HEAP_DESC hd{D3D12_DESCRIPTOR_HEAP_TYPE_RTV, max_slices, D3D12_DESCRIPTOR_HEAP_FLAG_NONE, 0};
    ComPtr<ID3D12DescriptorHeap> rtv_heap; req(d->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&rtv_heap)), "rtv heap");
    const UINT rtv_step = d->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);

    // Timestamps and readback.
    D3D12_QUERY_HEAP_DESC qhd{D3D12_QUERY_HEAP_TYPE_TIMESTAMP, 2, 0};
    ComPtr<ID3D12QueryHeap> qh; req(d->CreateQueryHeap(&qhd, IID_PPV_ARGS(&qh)), "query heap");
    D3D12_HEAP_PROPERTIES readback_heap{}; readback_heap.Type = D3D12_HEAP_TYPE_READBACK;
    D3D12_HEAP_PROPERTIES default_heap{}; default_heap.Type = D3D12_HEAP_TYPE_DEFAULT;
    D3D12_RESOURCE_DESC buffer{}; buffer.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER; buffer.Height = 1;
    buffer.DepthOrArraySize = 1; buffer.MipLevels = 1; buffer.SampleDesc.Count = 1; buffer.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    buffer.Width = 64 * 1024;
    ComPtr<ID3D12Resource> readback;
    req(d->CreateCommittedResource(&readback_heap, D3D12_HEAP_FLAG_NONE, &buffer, D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
        IID_PPV_ARGS(&readback)), "readback buffer");
    // L2 flush: a 256 MiB buffer copied into another (larger than any GPU L2 in the table).
    buffer.Width = 256ull << 20;
    ComPtr<ID3D12Resource> flush_a, flush_b;
    req(d->CreateCommittedResource(&default_heap, D3D12_HEAP_FLAG_NONE, &buffer, D3D12_RESOURCE_STATE_COMMON, nullptr,
        IID_PPV_ARGS(&flush_a)), "flush buffer a");
    req(d->CreateCommittedResource(&default_heap, D3D12_HEAP_FLAG_NONE, &buffer, D3D12_RESOURCE_STATE_COMMON, nullptr,
        IID_PPV_ARGS(&flush_b)), "flush buffer b");

    const auto barrier = [&](ID3D12Resource* r, D3D12_RESOURCE_STATES from, D3D12_RESOURCE_STATES to) {
        D3D12_RESOURCE_BARRIER b{}; b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        b.Transition.pResource = r; b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        b.Transition.StateBefore = from; b.Transition.StateAfter = to;
        l->ResourceBarrier(1, &b);
    };

    bool invalid = false;
    uint32_t iteration = 1;
    for (const Case& c : cases) {
        D3D12_RESOURCE_DESC rd{}; rd.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D; rd.Width = c.w; rd.Height = c.h;
        rd.DepthOrArraySize = static_cast<UINT16>(c.slices); rd.MipLevels = 1; rd.Format = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
        rd.SampleDesc.Count = 1; rd.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
        ComPtr<ID3D12Resource> src, dst, unwritten;
        req(d->CreateCommittedResource(&default_heap, D3D12_HEAP_FLAG_NONE, &rd, D3D12_RESOURCE_STATE_COMMON, nullptr,
            IID_PPV_ARGS(&src)), "source");
        req(d->CreateCommittedResource(&default_heap, D3D12_HEAP_FLAG_NONE, &rd, D3D12_RESOURCE_STATE_COMMON, nullptr,
            IID_PPV_ARGS(&dst)), "destination");
        req(d->CreateCommittedResource(&default_heap, D3D12_HEAP_FLAG_NONE, &rd, D3D12_RESOURCE_STATE_COMMON, nullptr,
            IID_PPV_ARGS(&unwritten)), "unwritten source");
        UINT64 bytes{};
        std::vector<D3D12_PLACED_SUBRESOURCE_FOOTPRINT> fp(c.slices);
        d->GetCopyableFootprints(&rd, 0, c.slices, 0, fp.data(), nullptr, nullptr, &bytes);
        for (UINT s = 0; s < c.slices; ++s) {
            D3D12_RENDER_TARGET_VIEW_DESC rv{}; rv.Format = rd.Format; rv.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2DARRAY;
            rv.Texture2DArray.FirstArraySlice = s; rv.Texture2DArray.ArraySize = 1;
            D3D12_CPU_DESCRIPTOR_HANDLE h = rtv_heap->GetCPUDescriptorHandleForHeapStart(); h.ptr += s * rtv_step;
            d->CreateRenderTargetView(src.Get(), &rv, h);
        }
        // mode 0 cold (L2 flushed between write and copy), 1 hot, 2 control (unwritten source, cold)
        for (int mode = 0; mode < 3; ++mode) {
            std::vector<double> us;
            for (int round = 0; round < rounds; ++round) {
                for (int it = 0; it < per_round + 5; ++it, ++iteration) {
                    req(al->Reset(), "allocator reset"); req(l->Reset(al.Get(), nullptr), "list reset");
                    ID3D12Resource* const from = mode == 2 ? unwritten.Get() : src.Get();
                    if (mode != 2) {
                        // Write the source: a new incompressible pattern every iteration.
                        barrier(src.Get(), D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_RENDER_TARGET);
                        l->SetGraphicsRootSignature(rs.Get());
                        l->SetPipelineState(pso.Get());
                        l->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
                        const D3D12_VIEWPORT vp{0, 0, static_cast<float>(c.w), static_cast<float>(c.h), 0, 1};
                        const D3D12_RECT sc{0, 0, static_cast<LONG>(c.w), static_cast<LONG>(c.h)};
                        l->RSSetViewports(1, &vp); l->RSSetScissorRects(1, &sc);
                        for (UINT s = 0; s < c.slices; ++s) {
                            D3D12_CPU_DESCRIPTOR_HANDLE h = rtv_heap->GetCPUDescriptorHandleForHeapStart(); h.ptr += s * rtv_step;
                            l->OMSetRenderTargets(1, &h, FALSE, nullptr);
                            const uint32_t k[4] = {iteration, s, c.w, 0};
                            l->SetGraphicsRoot32BitConstants(0, 4, k, 0);
                            l->DrawInstanced(3, 1, 0, 0);
                        }
                        barrier(src.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_COMMON);
                    }
                    if (mode != 1) l->CopyBufferRegion(flush_b.Get(), 0, flush_a.Get(), 0, 256ull << 20);
                    barrier(from, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_SOURCE);
                    barrier(dst.Get(), D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_DEST);
                    l->EndQuery(qh.Get(), D3D12_QUERY_TYPE_TIMESTAMP, 0);
                    l->CopyResource(dst.Get(), from);
                    l->EndQuery(qh.Get(), D3D12_QUERY_TYPE_TIMESTAMP, 1);
                    l->ResolveQueryData(qh.Get(), D3D12_QUERY_TYPE_TIMESTAMP, 0, 2, readback.Get(), 0);
                    const bool last = round == rounds - 1 && it == per_round + 4 && mode != 2;
                    if (last) {
                        // 4x4 texels of slice c.slices-1 at (17, 9) to the readback buffer (offset 256).
                        D3D12_TEXTURE_COPY_LOCATION to{}; to.pResource = readback.Get();
                        to.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
                        to.PlacedFootprint.Offset = 256; to.PlacedFootprint.Footprint = {rd.Format, 4, 4, 1, 256};
                        D3D12_TEXTURE_COPY_LOCATION fromloc{}; fromloc.pResource = dst.Get();
                        fromloc.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX; fromloc.SubresourceIndex = c.slices - 1;
                        const D3D12_BOX box{17, 9, 0, 21, 13, 1};
                        barrier(dst.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_COPY_SOURCE);
                        l->CopyTextureRegion(&to, 0, 0, 0, &fromloc, &box);
                        barrier(dst.Get(), D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_COPY_DEST);
                    }
                    barrier(from, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_COMMON);
                    barrier(dst.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_COMMON);
                    submit_and_wait();
                    void* mapped{};
                    const D3D12_RANGE range{0, 256 + 4 * 256};
                    req(readback->Map(0, &range, &mapped), "map");
                    const auto* t = static_cast<const UINT64*>(mapped);
                    if (it >= 5) us.push_back(static_cast<double>(t[1] - t[0]) * 1e6 / static_cast<double>(ticks_per_s));
                    if (last) {
                        unsigned bad = 0;
                        for (uint32_t y = 0; y < 4; ++y)
                            for (uint32_t x = 0; x < 4; ++x) {
                                uint32_t got{};
                                std::memcpy(&got, static_cast<const uint8_t*>(mapped) + 256 + y * 256 + x * 4, 4);
                                // The format is sRGB: R, G and B are stored sRGB-encoded, alpha stays linear, so
                                // the alpha byte must equal the pattern's top byte for this iteration exactly.
                                const uint32_t want = pattern(17 + x, 9 + y, c.w, c.slices - 1, iteration);
                                if ((got >> 24) != (want >> 24)) ++bad;
                            }
                        if (bad) { std::printf("FAIL %s: destination does not hold the written pattern (%u of 16 texels)\n", c.name, bad); invalid = true; }
                    }
                    const D3D12_RANGE none{0, 0};
                    readback->Unmap(0, &none);
                    if (pause_ms) Sleep(pause_ms);
                }
            }
            std::sort(us.begin(), us.end());
            const auto p = [&](double qq) { return us[static_cast<size_t>((us.size() - 1) * qq)]; };
            const double gbps = 2.0 * static_cast<double>(bytes) / (p(0.5) * 1e3); // read + write
            const bool over = gbps > max_gbps;
            const char* label = mode == 0 ? "written, L2 flushed" : mode == 1 ? "written, hot" : "CONTROL unwritten";
            // Only the L2-flushed written rows are bound by DRAM bandwidth. A hot row of a texture that fits the L2 (the
            // 5090's 96 MB: focus 30.6 MB, periphery 9.2 MB) is read from the cache the write just filled, so it may be
            // faster than DRAM; it is printed as an L2 figure, not a validity failure (backlog 20261208-0157 flagged
            // focus hot 4052 GB/s / periphery hot 1982 GB/s as INVALID). The control is informational only.
            const char* verdict = mode == 2 ? (over ? "(above bandwidth, as expected: not a measurement)" : "(control)")
                : mode == 1 ? (over ? "(above DRAM bandwidth: served from L2, not a DRAM figure)" : "ok")
                            : over ? "INVALID: above the memory bandwidth" : "ok";
            std::printf("%-48s %-20s %7.1f MB  n=%zu  p10 %7.1f  p50 %7.1f  p90 %7.1f  max %7.1f us  %6.0f GB/s r+w at p50  %s\n",
                c.name, label, static_cast<double>(bytes) / 1e6, us.size(), p(0.1), p(0.5), p(0.9), us.back(), gbps, verdict);
            if (mode == 0 && over) invalid = true;
        }
    }
    std::printf("%s\n", invalid ? "RESULT INVALID (a result above the memory bandwidth or a wrong destination)" : "RESULT VALID");
    return invalid ? 4 : 0;
}
