// DCS Control (0260): what the flow engines are given (frame_synthesis.hlsl's
// packs), dispatched by themselves on WARP; and with a list file as argument
// the image pairs it names, composed, for the measurements on real captures
// (DCS Control's tools/bench/fg_flow_input.py).

#define main xrfg_history_test_main
#include "d3d12_history_tests.cpp"
#undef main
#include <iomanip>

#include "nvidia_pack_flow_input_shader.hpp"

namespace {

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

} // namespace

} // namespace

int main(int argc, char** argv) {
    try {
        if (argc > 1) return run_fg_files(argv[1]);
        D3D12WarpFixture fixture;
        test_flow_input_fill(fixture);
        std::cout << "D3D12 flow input tests passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
