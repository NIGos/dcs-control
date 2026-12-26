// DCS Control (0260): what the flow engines are given (frame_synthesis.hlsl's
// packs), dispatched by themselves on WARP; and with a list file as argument
// the image pairs it names, composed, for the measurements on real captures
// (DCS Control's tools/bench/fg_flow_input.py).

#define main xrfg_history_test_main
#include "d3d12_history_tests.cpp"
#undef main
#include <iomanip>

#include "nvidia_pack_flow_input_shader.hpp"
#include "pack_flow_input_shader.hpp" // DCS Control (0261)

namespace {

// SynthesisParameters (d3d12_frame_synthesizer.cpp) as 62 words.
struct FlowPackConstants {
    std::array<std::uint32_t, 62> words{};
    void set(std::size_t index, float value) { std::memcpy(&words[index], &value, sizeof(value)); }
    // The view's mapping: the rotation target -> source, both FOVs' tangents
    // (left, right, up, down) and the whole image as both rectangles.
    void mapping(UINT view, const std::array<float, 4>& rotation, const std::array<float, 4>& tangents, UINT width,
        UINT height) {
        const std::size_t base = 20U + std::size_t{view} * 20U;
        const std::array<float, 4> rect{0.0F, 0.0F, static_cast<float>(width), static_cast<float>(height)};
        for (std::size_t i = 0; i < 4; ++i) {
            set(base + i, rotation[i]);
            set(base + 4U + i, tangents[i]);
            set(base + 8U + i, tangents[i]);
            set(base + 12U + i, rect[i]);
            set(base + 16U + i, rect[i]);
        }
    }
};

// One pack dispatch over the frames (t0 the previous, t1 the current one, read
// through `view_format`): the RGBA8 texture bound at u<`output`>, as bytes.
std::vector<std::uint8_t> dispatch_flow_pack(D3D12WarpFixture& fixture, D3D12_SHADER_BYTECODE shader,
    const FlowPackConstants& constants, ID3D12Resource* previous, ID3D12Resource* current, DXGI_FORMAT view_format,
    UINT packed_width, UINT packed_height, UINT output) {
    constexpr UINT kSrvs = 11;
    constexpr UINT kUavs = 3;
    std::array<D3D12_DESCRIPTOR_RANGE, 2> ranges{};
    ranges[0].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
    ranges[0].NumDescriptors = kSrvs;
    ranges[1].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_UAV;
    ranges[1].NumDescriptors = kUavs;
    std::array<D3D12_ROOT_PARAMETER, 3> parameters{};
    for (UINT i = 0; i < 2; ++i) {
        parameters[i].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        parameters[i].DescriptorTable = {1, &ranges[i]};
    }
    parameters[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    parameters[2].Constants.Num32BitValues = static_cast<UINT>(constants.words.size());
    D3D12_STATIC_SAMPLER_DESC sampler{};
    sampler.Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR;
    sampler.AddressU = sampler.AddressV = sampler.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    sampler.ComparisonFunc = D3D12_COMPARISON_FUNC_NEVER;
    const D3D12_ROOT_SIGNATURE_DESC root_description{3, parameters.data(), 1, &sampler, D3D12_ROOT_SIGNATURE_FLAG_NONE};
    ComPtr<ID3DBlob> blob;
    ComPtr<ID3D12RootSignature> root;
    require_hresult(D3D12SerializeRootSignature(&root_description, D3D_ROOT_SIGNATURE_VERSION_1, blob.GetAddressOf(),
        nullptr), "flow pack: root signature blob");
    require_hresult(fixture.device()->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(),
        IID_PPV_ARGS(root.GetAddressOf())), "flow pack: root signature");
    D3D12_COMPUTE_PIPELINE_STATE_DESC pipeline_description{};
    pipeline_description.pRootSignature = root.Get();
    pipeline_description.CS = shader;
    ComPtr<ID3D12PipelineState> pipeline;
    require_hresult(fixture.device()->CreateComputePipelineState(&pipeline_description,
        IID_PPV_ARGS(pipeline.GetAddressOf())), "flow pack: pipeline");

    D3D12_RESOURCE_DESC packed{};
    packed.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    packed.Width = packed_width;
    packed.Height = packed_height;
    packed.DepthOrArraySize = 1;
    packed.MipLevels = 1;
    packed.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    packed.SampleDesc.Count = 1;
    packed.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
    const D3D12_HEAP_PROPERTIES heap = heap_properties(D3D12_HEAP_TYPE_DEFAULT);
    std::array<ComPtr<ID3D12Resource>, kUavs> targets;
    for (auto& target : targets) {
        require_hresult(fixture.device()->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &packed,
            D3D12_RESOURCE_STATE_UNORDERED_ACCESS, nullptr, IID_PPV_ARGS(target.GetAddressOf())),
            "flow pack: target");
    }
    D3D12_DESCRIPTOR_HEAP_DESC heap_description{};
    heap_description.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
    heap_description.NumDescriptors = kSrvs + kUavs;
    heap_description.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
    ComPtr<ID3D12DescriptorHeap> descriptors;
    require_hresult(fixture.device()->CreateDescriptorHeap(&heap_description,
        IID_PPV_ARGS(descriptors.GetAddressOf())), "flow pack: descriptors");
    const UINT step = fixture.device()->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    D3D12_CPU_DESCRIPTOR_HANDLE cpu = descriptors->GetCPUDescriptorHandleForHeapStart();
    for (UINT i = 0; i < kSrvs; ++i, cpu.ptr += step) {
        D3D12_SHADER_RESOURCE_VIEW_DESC view{};
        view.Format = i < 2 ? view_format : DXGI_FORMAT_R8G8B8A8_UNORM;
        view.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2DARRAY;
        view.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        view.Texture2DArray.MipLevels = 1;
        view.Texture2DArray.ArraySize = kEyeCount;
        fixture.device()->CreateShaderResourceView(i == 0 ? previous : i == 1 ? current : nullptr, &view, cpu);
    }
    for (UINT i = 0; i < kUavs; ++i, cpu.ptr += step) {
        fixture.device()->CreateUnorderedAccessView(targets[i].Get(), nullptr, nullptr, cpu);
    }
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT layout{};
    UINT64 total = 0;
    fixture.device()->GetCopyableFootprints(&packed, 0, 1, 0, &layout, nullptr, nullptr, &total);
    const auto readback = create_buffer(fixture, D3D12_HEAP_TYPE_READBACK, total, D3D12_RESOURCE_STATE_COPY_DEST);
    fixture.execute_and_wait([&](ID3D12GraphicsCommandList* list) {
        const std::array<D3D12_RESOURCE_BARRIER, 2> before{
            transition_barrier(previous, D3D12_RESOURCE_STATE_RENDER_TARGET,
                D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE),
            transition_barrier(current, D3D12_RESOURCE_STATE_RENDER_TARGET,
                D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE)};
        list->ResourceBarrier(2, before.data());
        ID3D12DescriptorHeap* heaps[] = {descriptors.Get()};
        list->SetDescriptorHeaps(1, heaps);
        list->SetComputeRootSignature(root.Get());
        list->SetPipelineState(pipeline.Get());
        D3D12_GPU_DESCRIPTOR_HANDLE gpu = descriptors->GetGPUDescriptorHandleForHeapStart();
        list->SetComputeRootDescriptorTable(0, gpu);
        gpu.ptr += UINT64{step} * kSrvs;
        list->SetComputeRootDescriptorTable(1, gpu);
        list->SetComputeRoot32BitConstants(2, static_cast<UINT>(constants.words.size()), constants.words.data(), 0);
        list->Dispatch((packed_width + 7U) / 8U, (packed_height + 7U) / 8U, 1);
        const std::array<D3D12_RESOURCE_BARRIER, 3> after{
            transition_barrier(targets[output].Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
                D3D12_RESOURCE_STATE_COPY_SOURCE),
            transition_barrier(previous, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,
                D3D12_RESOURCE_STATE_RENDER_TARGET),
            transition_barrier(current, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,
                D3D12_RESOURCE_STATE_RENDER_TARGET)};
        list->ResourceBarrier(3, after.data());
        D3D12_TEXTURE_COPY_LOCATION from{};
        from.pResource = targets[output].Get();
        D3D12_TEXTURE_COPY_LOCATION to{};
        to.pResource = readback.Get();
        to.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        to.PlacedFootprint = layout;
        list->CopyTextureRegion(&to, 0, 0, 0, &from, nullptr);
    });
    fixture.require_no_debug_errors();
    std::vector<std::uint8_t> bytes(std::size_t{packed_width} * packed_height * kBytesPerPixel);
    void* mapped = nullptr;
    const D3D12_RANGE all{0, static_cast<SIZE_T>(total)};
    require_hresult(readback->Map(0, &all, &mapped), "flow pack: map");
    for (UINT y = 0; y < packed_height; ++y) {
        std::memcpy(bytes.data() + std::size_t{y} * packed_width * kBytesPerPixel,
            static_cast<const std::uint8_t*>(mapped) + layout.Offset + std::size_t{y} * layout.Footprint.RowPitch,
            std::size_t{packed_width} * kBytesPerPixel);
    }
    const D3D12_RANGE nothing{0, 0};
    readback->Unmap(0, &nothing);
    return bytes;
}

// [ofxr] flow_input_fill: a head turn of 4 degrees over an 80 degree image,
// at the full and at half the input scale. Off: the strip the previous frame
// does not cover is black, as before; on: it is the current frame's pixel, and
// every other pixel, and the whole current input, is byte for byte the same.
void test_flow_input_fill(D3D12WarpFixture& fixture) {
    constexpr UINT kSize = 160;
    StereoPattern a, b;
    for (UINT eye = 0; eye < kEyeCount; ++eye) {
        a[eye].resize(std::size_t{kSize} * kSize * kBytesPerPixel);
        b[eye].resize(a[eye].size());
        for (std::size_t i = 0; i < a[eye].size(); ++i) {
            a[eye][i] = i % 4U == 3U ? 255U : static_cast<std::uint8_t>(40U + (i * 7U + eye * 31U) % 160U);
            b[eye][i] = i % 4U == 3U ? 255U : static_cast<std::uint8_t>(60U + (i * 5U + eye * 17U) % 160U);
        }
    }
    const auto previous = create_source_texture(fixture, kSize, kSize);
    const auto current = create_source_texture(fixture, kSize, kSize);
    upload_pattern(fixture, previous.Get(), a);
    upload_pattern(fixture, current.Get(), b);
    const D3D12_SHADER_BYTECODE shader{g_xrfg_nvidia_pack_flow_input_shader,
        sizeof(g_xrfg_nvidia_pack_flow_input_shader)};
    const float tangent = std::tan(0.6981317F);
    for (const UINT packed : {kSize, kSize / 2U}) {
        for (UINT eye = 0; eye < kEyeCount; ++eye) {
            FlowPackConstants constants;
            constants.words[0] = constants.words[1] = kSize;
            constants.words[2] = kEyeCount;
            constants.words[3] = constants.words[4] = constants.words[5] = packed;
            constants.words[60] = eye;
            const std::array<float, 4> turn{0.0F, std::sin(0.0349066F), 0.0F, std::cos(0.0349066F)};
            for (UINT view = 0; view < kEyeCount; ++view) {
                constants.mapping(view, turn, {-tangent, tangent, tangent, -tangent}, kSize, kSize);
            }
            const auto run = [&](UINT flags, UINT output) {
                constants.words[10] = flags;
                return dispatch_flow_pack(fixture, shader, constants, previous.Get(), current.Get(), kFormat, packed,
                    packed, output);
            };
            const auto off = run(0U, 1U);
            const auto on = run(1U, 1U);
            const auto current_off = run(0U, 2U);
            require(current_off == run(1U, 2U), "flow input fill: the current input changed");
            std::size_t rim = 0;
            for (std::size_t i = 0; i < off.size(); i += kBytesPerPixel) {
                const bool black = off[i] == 0 && off[i + 1] == 0 && off[i + 2] == 0; // the frames have none
                rim += black ? 1U : 0U;
                const auto& expected = black ? current_off : off;
                require(std::equal(on.begin() + static_cast<std::ptrdiff_t>(i),
                            on.begin() + static_cast<std::ptrdiff_t>(i + kBytesPerPixel),
                            expected.begin() + static_cast<std::ptrdiff_t>(i)),
                    "flow input fill: a pixel is neither the previous frame's nor, in the rim, the current one's");
            }
            const std::size_t pixels = off.size() / kBytesPerPixel;
            std::cout << "flow input fill: eye " << eye << " input " << packed << ": rim " << rim << " of " << pixels
                      << " pixels, filled\n";
            require(rim > pixels / 50U && rim < pixels / 5U, "flow input fill: the turn's rim is not there");
        }
    }
}

// DCS Control (0261): [ofxr] flow_input_srgb. The pack of an sRGB swapchain:
// with it the bytes the swapchain holds (within one code), without it their
// linear light, as before; and how many codes of a night scene (4 to 24 in
// the swapchain) are left in the engine's input. No composed image: on WARP
// the FidelityFX flow is zero, even for a plain shift.
void test_flow_input_srgb(D3D12WarpFixture& fixture) {
    constexpr UINT kSize = 256;
    const auto scene = [&](int shift) {
        StereoPattern image;
        for (UINT eye = 0; eye < kEyeCount; ++eye) {
            image[eye].resize(std::size_t{kSize} * kSize * kBytesPerPixel);
            for (UINT y = 0; y < kSize; ++y) {
                for (UINT x = 0; x < kSize; ++x) {
                    // Value noise of 8 and 24 pixel cells, moving as one.
                    const auto noise = [&](int cell, std::uint32_t seed) {
                        const float fx = static_cast<float>(static_cast<int>(x) + 4096 - shift) / static_cast<float>(cell);
                        const float fy = static_cast<float>(y) / static_cast<float>(cell);
                        const auto hash = [&](int i, int j) {
                            std::uint32_t h = static_cast<std::uint32_t>(i) * 374761393U +
                                static_cast<std::uint32_t>(j) * 668265263U + seed + eye * 977U;
                            h = (h ^ (h >> 13U)) * 1274126177U;
                            return static_cast<float>((h ^ (h >> 16U)) & 255U) / 255.0F;
                        };
                        const int i = static_cast<int>(fx), j = static_cast<int>(fy);
                        const float u = fx - static_cast<float>(i), v = fy - static_cast<float>(j);
                        return std::lerp(std::lerp(hash(i, j), hash(i + 1, j), u),
                            std::lerp(hash(i, j + 1), hash(i + 1, j + 1), u), v);
                    };
                    const float value = 4.0F + 20.0F * (0.5F * noise(8, 1U) + 0.5F * noise(24, 2U));
                    const std::size_t at = (std::size_t{y} * kSize + x) * kBytesPerPixel;
                    for (UINT c = 0; c < 3; ++c) image[eye][at + c] = static_cast<std::uint8_t>(value + 0.5F);
                    image[eye][at + 3] = 255U;
                }
            }
        }
        return image;
    };
    const StereoPattern a = scene(0), middle = scene(6), b = scene(12);

    // The pack by itself.
    const DXGI_FORMAT saved = g_test_texture_format;
    g_test_texture_format = DXGI_FORMAT_R8G8B8A8_TYPELESS;
    const auto previous = create_source_texture(fixture, kSize, kSize);
    const auto current = create_source_texture(fixture, kSize, kSize);
    g_test_texture_format = saved;
    upload_pattern(fixture, previous.Get(), a);
    upload_pattern(fixture, current.Get(), b);
    FlowPackConstants constants;
    constants.words[0] = constants.words[1] = constants.words[3] = constants.words[5] = kSize;
    constants.words[2] = kEyeCount;
    constants.words[4] = kSize * kEyeCount;
    const D3D12_SHADER_BYTECODE shader{g_xrfg_pack_flow_input_shader, sizeof(g_xrfg_pack_flow_input_shader)};
    const auto pack = [&](UINT flags) {
        constants.words[10] = flags;
        return dispatch_flow_pack(fixture, shader, constants, previous.Get(), current.Get(),
            DXGI_FORMAT_R8G8B8A8_UNORM_SRGB, kSize, kSize * kEyeCount, 0U);
    };
    const auto codes = [](const std::vector<std::uint8_t>& bytes) {
        std::array<bool, 256> seen{};
        for (std::size_t i = 0; i < bytes.size(); i += kBytesPerPixel) seen[bytes[i]] = true;
        return std::count(seen.begin(), seen.end(), true);
    };
    const auto linear = pack(0U), encoded = pack(2U);
    for (UINT eye = 0; eye < kEyeCount; ++eye) {
        const std::size_t base = std::size_t{eye} * b[eye].size();
        for (std::size_t i = 0; i < b[eye].size(); ++i) {
            const int stored = b[eye][i];
            require(std::abs(int(encoded[base + i]) - stored) <= 1, "flow input srgb: not the swapchain's own values");
            if (i % kBytesPerPixel == 3U) continue;
            const float s = static_cast<float>(stored) / 255.0F;
            const float light = s <= 0.04045F ? s / 12.92F : std::pow((s + 0.055F) / 1.055F, 2.4F);
            require(std::abs(static_cast<float>(linear[base + i]) - light * 255.0F) <= 1.0F,
                "flow input srgb: off is not linear light as before");
        }
    }
    std::cout << "flow input srgb: night scene, codes in the engine's input " << codes(linear) << " -> "
              << codes(encoded) << '\n';
    require(codes(linear) <= 4 && codes(encoded) >= 12, "flow input srgb: the input's contrast");
}

// The list file: composes each line's pair halfway and writes the
// image. A line: backend (nvidia, fidelityfx-gpu, or fidelityfx on WARP, whose
// flow is zero there: only for trying the tool), the fg_quality bits, width,
// height, view (srgb or unorm), the current frame's four tangents (left,
// right, up, down) and quaternion, the previous frame's, then, each in
// quotes, the previous and the current frame's and the output's RGBA8 files.
// The positions are left out (rotation is all the synthesis maps).
int run_fg_files(const char* list_path) {
    std::ifstream list(list_path);
    require(static_cast<bool>(list), "fg files: the list cannot be read");
    std::map<bool, std::unique_ptr<D3D12WarpFixture>> fixtures;
    std::string line;
    int done = 0;
    while (std::getline(list, line)) {
        if (line.empty() || line[0] == '#') continue;
        std::istringstream in(line);
        std::string engine, view;
        std::uint32_t quality = 0;
        UINT width = 0, height = 0;
        std::array<std::array<float, 8>, 2> cameras{}; // current, previous
        in >> engine >> quality >> width >> height >> view;
        for (auto& camera : cameras) {
            for (float& value : camera) in >> value;
        }
        std::array<std::string, 3> files;
        for (auto& file : files) in >> std::quoted(file);
        require(static_cast<bool>(in) && width != 0 && height != 0, "fg files: a bad line: " + line);
        const bool nvidia = engine == "nvidia";
        std::array<StereoPattern, 2> images;
        for (std::size_t i = 0; i < 2; ++i) {
            std::vector<std::uint8_t> bytes;
            require(fc_read_file(files[i], bytes) && bytes.size() == std::size_t{width} * height * kBytesPerPixel,
                "fg files: " + files[i]);
            images[i] = {bytes, bytes};
        }
        std::array<ReprojectionViews, 2> views{};
        for (std::size_t i = 0; i < 2; ++i) {
            for (auto& eye : views[i]) {
                const auto& c = cameras[i];
                eye.fov = {std::atan(c[0]), std::atan(c[1]), std::atan(c[2]), std::atan(c[3])};
                eye.pose.orientation = {c[4], c[5], c[6], c[7]};
            }
        }
        const bool hardware = engine != "fidelityfx";
        auto& fixture = fixtures[hardware];
        if (!fixture) fixture = std::make_unique<D3D12WarpFixture>(hardware);
        xrfg::D3D12NvidiaOpticalFlowOptions options{};
        options.fg_quality = quality;
        const StereoPattern image = synthesize_nvidia_pair(*fixture, images[0], images[1], width, height, options, {},
            nvidia ? xrfg::D3D12OpticalFlowBackend::nvidia : xrfg::D3D12OpticalFlowBackend::fidelity_fx, false,
            &views[1], &views[0], view == "srgb" ? DXGI_FORMAT_R8G8B8A8_UNORM_SRGB : kFormat);
        std::ofstream out(files[2], std::ios::binary);
        out.write(reinterpret_cast<const char*>(image[0].data()), static_cast<std::streamsize>(image[0].size()));
        require(static_cast<bool>(out), "fg files: cannot write " + files[2]);
        ++done;
    }
    std::cout << "fg files: " << done << " pairs composed\n";
    return 0;
}

// DCS Control (0266): a FidelityFX synthesizer on a queue of its own over
// three sources, its images resting in `rest`; every step checked by the
// debug layer when `finish` is called.
struct FidelityFxRun {
    static constexpr UINT kSize = 256;
    D3D12WarpFixture fixture;
    std::array<ComPtr<ID3D12Resource>, 3> sources;
    std::array<ComPtr<ID3D12Resource>, 2> currents;
    std::array<ComPtr<ID3D12Resource>, 2> synthetics;
    ComPtr<ID3D12CommandQueue> queue;
    std::shared_ptr<xrfg::D3D12SwapchainHistory> history = std::make_shared<xrfg::D3D12SwapchainHistory>();
    xrfg::D3D12FrameSynthesizer synthesizer;
    ReprojectionViews views = make_reprojection_views();
    xrfg::D3D12HistoryCaptureTicket last{};
    std::uint32_t frame{};
    D3D12_RESOURCE_STATES rest;

    // Or on another backend; with `made`, a refusal goes there.
    explicit FidelityFxRun(D3D12_RESOURCE_STATES input_rest, bool timed = false,
        xrfg::D3D12OpticalFlowBackend backend = xrfg::D3D12OpticalFlowBackend::fidelity_fx,
        const xrfg::D3D12NvidiaOpticalFlowOptions& options = {}, HRESULT* made = nullptr) : rest(input_rest) {
        const D3D12_COMMAND_QUEUE_DESC description{D3D12_COMMAND_LIST_TYPE_DIRECT};
        require_hresult(fixture.device()->CreateCommandQueue(&description, IID_PPV_ARGS(queue.GetAddressOf())),
            "FidelityFX run: queue");
        std::array<ID3D12Resource*, 3> source_images{};
        std::array<ID3D12Resource*, 2> current_images{};
        std::array<ID3D12Resource*, 2> synthetic_images{};
        for (std::size_t i = 0; i < sources.size(); ++i) {
            sources[i] = create_source_texture(fixture, kSize, kSize);
            upload_pattern(fixture, sources[i].Get(),
                translated_motion_pattern(kSize, kSize, {static_cast<int>(i) * 4, static_cast<int>(i) * -4}));
            source_images[i] = sources[i].Get();
        }
        for (std::size_t i = 0; i < currents.size(); ++i) {
            currents[i] = create_source_texture(fixture, kSize, kSize, rest);
            synthetics[i] = create_source_texture(fixture, kSize, kSize, rest);
            current_images[i] = currents[i].Get();
            synthetic_images[i] = synthetics[i].Get();
        }
        require_hresult(history->initialize(fixture.device(), fixture.queue(), source_images,
            D3D12_RESOURCE_STATE_RENDER_TARGET), "FidelityFX run: history");
        const HRESULT result = synthesizer.initialize(fixture.device(), queue.Get(), history, current_images,
            synthetic_images, kFormat, rest, backend, options, timed);
        if (made != nullptr) {
            *made = result;
        } else {
            require_hresult(result, "FidelityFX run: synthesizer");
        }
    }
    void capture() {
        require_hresult(synthesizer.wait_for_previous_submission(10'000), "FidelityFX run: wait");
        ++frame;
        require_hresult(history->capture(frame % 3U, &last), "FidelityFX run: capture");
        require_hresult(history->commit(last), "FidelityFX run: commit");
    }
    // As the layer at 1X: what the last frame left is let go of first.
    void prime(std::shared_ptr<const xrfg::DlssMotionVectorSet> motion = {}) {
        capture();
        require_hresult(synthesizer.retire_previous(), "FidelityFX run: retire");
        xrfg::D3D12FrameSynthesisTicket ticket{};
        require_hresult(synthesizer.submit_prime(last, views, frame % 2U, &ticket, std::move(motion)),
            "FidelityFX run: prime");
    }
    void pair(bool repeated = false, std::shared_ptr<const xrfg::DlssMotionVectorSet> motion = {},
        std::optional<xrfg::D3D12PairSlots> slots = std::nullopt) {
        if (repeated) {
            require_hresult(synthesizer.wait_for_previous_submission(10'000), "FidelityFX run: wait");
        } else {
            capture();
        }
        xrfg::D3D12FrameSynthesisTicket ticket{};
        require_hresult(synthesizer.submit_pair(last, views, views, 0, repeated ? (frame + 1U) % 2U : frame % 2U,
            &ticket, std::nullopt, std::move(motion), false, 1.0F / 3.0F, xrfg::D3D12ExtraSynthetic{1U, 2.0F / 3.0F},
            slots), "FidelityFX run: pair");
    }
    void finish(const char* what) {
        require_hresult(drained(synthesizer), "FidelityFX run: idle");
        try {
            fixture.require_no_debug_errors();
        } catch (const std::exception& error) {
            throw std::runtime_error(std::string(what) + ": " + error.what());
        }
    }
};

// DCS Control (0266): the draws into the synthetic images are legal D3D12
// where they rest in COMMON: the FidelityFX pair (two synthetics; and with the
// current output drawn), the repeated capture and the DLSS-vector pair.
void test_synthetic_draw_states() {
    using xrfg::synthetic_draws_need_barriers;
    require(!synthetic_draws_need_barriers(D3D12_RESOURCE_STATE_COMMON, xrfg::kNvidiaVendorId),
        "draw states: nothing changes on NVIDIA");
    require(!synthetic_draws_need_barriers(D3D12_RESOURCE_STATE_COMMON, 0U), "draw states: nor on an unknown adapter");
    require(!synthetic_draws_need_barriers(D3D12_RESOURCE_STATE_RENDER_TARGET, 0x1002U),
        "draw states: nor where the images rest in RENDER_TARGET");
    require(synthetic_draws_need_barriers(D3D12_RESOURCE_STATE_COMMON, 0x1002U), "draw states: AMD, in COMMON");
    {
        FidelityFxRun run(D3D12_RESOURCE_STATE_COMMON);
        run.prime();
        run.pair();
        run.finish("a FidelityFX pair into images in COMMON");
    }
    {
        FidelityFxRun run(D3D12_RESOURCE_STATE_COMMON);
        run.prime();
        run.pair();
        run.pair(true);
        run.pair(false, {}, xrfg::D3D12PairSlots{1.0F});
        run.finish("a repeated and a three-output pair into images in COMMON");
        // What was drawn is there.
        const StereoPattern drawn = readback_pattern(run.fixture, run.synthetics[0].Get(), D3D12_RESOURCE_STATE_COMMON);
        require(std::any_of(drawn[0].begin(), drawn[0].end(), [](std::uint8_t byte) { return byte != 0 && byte != 255; }),
            "draw states: the synthetic is empty");
    }
    {
        FidelityFxRun run(D3D12_RESOURCE_STATE_COMMON);
        const ComPtr<ID3D12Resource> vectors = create_and_upload_game_motion(
            run.fixture, FidelityFxRun::kSize / 2U, FidelityFxRun::kSize / 2U, {-2.0F, 2.0F});
        const auto set = [&](std::uint64_t serial) {
            auto output = std::make_shared<xrfg::DlssMotionVectorSet>();
            output->eye_count = kEyeCount;
            for (UINT eye = 0; eye < kEyeCount; ++eye) {
                auto one = std::make_shared<xrfg::DlssMotionVectorFrame>();
                one->stream = 17;
                one->epoch = 3;
                one->serial = serial;
                one->previous_serial = serial - 1U;
                one->motion_vectors = vectors;
                one->motion_slice = eye;
                one->producer_queue = run.fixture.queue();
                one->output_width = one->output_height = FidelityFxRun::kSize;
                one->motion_width = one->motion_height = FidelityFxRun::kSize / 2U;
                one->resource_state = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
                output->eyes[eye] = one;
            }
            return output;
        };
        const auto before = xrfg::dlss_motion_vector_statistics().used;
        run.prime(set(1));
        run.pair(false, set(2));
        require(xrfg::dlss_motion_vector_statistics().used == before + 1U, "draw states: not the DLSS-vector pair");
        run.finish("a DLSS-vector pair into images in COMMON");
    }
    std::cout << "synthetic images in COMMON: drawn into without a state error\n";
}

// DCS Control (0267): FidelityFxSeed, and the runs a prime records with it.
void test_fidelityfx_seed() {
    using Seed = xrfg::FidelityFxSeed;
    constexpr std::int64_t kMs = 1'000'000;
    Seed seed;
    require(seed.runs(1, 0) == 6U, "seed: a new context takes six");
    seed.ran(1, 0);
    require(seed.runs(2, 28 * kMs) == 1U, "seed: the next capture takes one");
    require(seed.runs(1, 28 * kMs) == 1U, "seed: the same capture again takes one");
    require(seed.runs(3, 28 * kMs) == 6U && seed.runs(0, 28 * kMs) == 6U, "seed: a capture it never saw is a break");
    require(seed.runs(2, 1'000 * kMs) == 6U, "seed: a pause is a break");
    seed.broken();
    require(seed.runs(2, 28 * kMs) == 6U && seed.runs(1, 28 * kMs) == 6U, "seed: a cleared continuity is a break");

    FidelityFxRun run(D3D12_RESOURCE_STATE_RENDER_TARGET);
    const auto runs = [&] { return run.synthesizer.fidelityfx_runs(); };
    // The GPU's (WARP's) own time between two frames is no pause here: the
    // count is taken again if one of them took too long.
    std::uint64_t ten = 0;
    for (int attempt = 0; attempt < 5 && ten != 15U; ++attempt) {
        require_hresult(run.synthesizer.retire_previous(true), "seed: break");
        const std::uint64_t before = runs();
        for (int i = 0; i < 10; ++i) run.prime();
        ten = runs() - before;
    }
    require(ten == 15U, "seed: ten primes in a row ran the flow " + std::to_string(ten) + " times, not 15");
    require_hresult(run.synthesizer.retire_previous(true), "seed: break");
    std::uint64_t before = runs();
    run.prime();
    require(runs() - before == 6U, "seed: six after a break");
    // A pair's own run counts as seen, a repeated capture runs none.
    before = runs();
    run.pair();
    run.pair(true);
    require(runs() - before == 1U, "seed: a pair runs the flow once");
    // A capture the engine never got.
    run.capture();
    before = runs();
    run.prime();
    require(runs() - before == 6U, "seed: six after a missed capture");
    require_hresult(drained(run.synthesizer), "seed: idle");
    std::cout << "FidelityFX seed: ten primes in a row run the flow 15 times, six again after a break\n";
}

// DCS Control (0268): the second and later primes find the packed input and
// the flow's textures where the submission before left them.
void test_later_prime_states() {
    FidelityFxRun run(D3D12_RESOURCE_STATE_RENDER_TARGET);
    run.prime();
    run.prime();
    run.finish("a prime after a prime");
    run.prime();
    run.pair();
    run.prime();
    run.prime();
    run.pair();
    run.pair();
    run.finish("primes after a pair");
    std::cout << "FidelityFX primes: no state error after the first\n";
}

// DCS Control (0275): one GPU time per pair that wrote one, with its stages;
// none for a prime or a repeated capture, whose slot holds an older pair's.
void test_gpu_time_once_per_pair() {
    FidelityFxRun run(D3D12_RESOURCE_STATE_RENDER_TARGET, true);
    const auto taken = [&] {
        std::uint32_t count = 0;
        xrfg::D3D12NvidiaGpuTiming timing{};
        while (run.synthesizer.consume_nvidia_gpu_timing(&timing) == S_OK) {
            ++count;
            require(timing.flow_on_queue, "GPU time: not marked as FidelityFX's");
            require(timing.optical_flow_microseconds > 0 && timing.composition_microseconds > 0,
                "GPU time: a stage is empty");
            require(timing.pack_microseconds + timing.optical_flow_microseconds + timing.composition_microseconds <=
                    timing.total_microseconds + 3U, "GPU time: the stages exceed the span");
        }
        return count;
    };
    run.prime();
    require_hresult(run.synthesizer.wait_for_previous_submission(10'000), "GPU time: wait");
    require(taken() == 0U, "GPU time: a prime has none");
    for (int i = 0; i < 4; ++i) {
        run.pair();
        require_hresult(run.synthesizer.wait_for_previous_submission(10'000), "GPU time: wait");
        require(taken() == 1U, "GPU time: one per pair");
    }
    run.pair(true);
    require_hresult(run.synthesizer.wait_for_previous_submission(10'000), "GPU time: wait");
    require(taken() == 0U, "GPU time: a repeated capture read an older pair's");
    for (int i = 0; i < 8; ++i) {
        run.prime();
        require_hresult(run.synthesizer.wait_for_previous_submission(10'000), "GPU time: wait");
        require(taken() == 0U, "GPU time: a prime read an older pair's");
    }
    run.finish("GPU times");
    std::cout << "GPU times: one per pair, none for a prime or a repeated capture\n";
}

} // namespace

#include "flow_size_limit.inc"

int main(int argc, char** argv) {
    try {
        constexpr std::string_view kFakeDriver = "-DFAKE_NVOFAPI="; // the form ctest-record.ps1 knows a file by
        const std::string_view argument = argc > 1 ? argv[1] : "";
        if (argument.starts_with(kFakeDriver)) {
            run_flow_size_limit_tests(argument.substr(kFakeDriver.size()));
            return 0;
        }
        if (argc > 1) return run_fg_files(argv[1]);
        D3D12WarpFixture fixture;
        test_flow_input_fill(fixture);
        test_flow_input_srgb(fixture); // DCS Control (0261)
        test_synthetic_draw_states(); // DCS Control (0266)
        test_later_prime_states(); // DCS Control (0268)
        test_fidelityfx_seed(); // DCS Control (0267)
        test_gpu_time_once_per_pair(); // DCS Control (0275)
        std::cout << "D3D12 flow input tests passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
