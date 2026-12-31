// DCS Control (0282): the head-mesh pass is drawn in tiles, without those where HeadMeshPS is sure to keep no pixel
// (head_mesh.hlsl). Held against the same pixel shader over the whole view: the same bytes, whatever the view, the turn
// and the geometry fixed to the head, and few pixels shaded. With XRFG_TEST_HEAD_MESH_BENCH=1: both ways' time.

// frame_synthesis.hlsl's constants (b0).
struct HeadTileConstants {
    UINT width{}, height{}, array_size{};
    std::array<UINT, 6> flow{};
    UINT view_index{}, use_game_motion{}, padding{};
    xrfg::Quaternion head_to_previous{}; // GameMotionRect
    xrfg::Quaternion display{};          // GameMotionScale, GameMotionJitterDelta
    struct Mapping {
        xrfg::Quaternion target_to_source{};
        std::array<float, 4> source_tangents{}, target_tangents{}, source_rect{}, target_rect{};
    };
    std::array<Mapping, 2> views{};
    UINT slice{}, synthesis_flags{};
};
static_assert(sizeof(HeadTileConstants) == 62U * sizeof(UINT));

// The mask's z where a cell holds no such geometry (0.8 m away), its border and its inside (cockpit_mask.hlsl).
constexpr float kHeadTileNone = 0.8F, kHeadTileBorder = -1024.0F, kHeadTileInside = -2048.0F;

// Both frames, the mask and the image of one application texture, and the pass over it.
class HeadTiles final {
public:
    HeadTiles(Gpu& gpu, UINT width, UINT height, UINT slices) : gpu_(gpu), width_(width), height_(height), slices_(slices) {
        previous_ = picture(37U);
        current_ = picture(0U);
        target_ = hud_texture(gpu, width, height, kFormat, static_cast<UINT16>(slices),
            D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET, D3D12_HEAP_FLAG_NONE, D3D12_RESOURCE_STATE_RENDER_TARGET);
        D3D12_DESCRIPTOR_HEAP_DESC views{D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, kDescriptors, D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE, 0};
        D3D12_DESCRIPTOR_HEAP_DESC targets{D3D12_DESCRIPTOR_HEAP_TYPE_RTV, slices, D3D12_DESCRIPTOR_HEAP_FLAG_NONE, 0};
        require_hresult(gpu.device->CreateDescriptorHeap(&views, IID_PPV_ARGS(views_.GetAddressOf())), "head tiles: views");
        require_hresult(gpu.device->CreateDescriptorHeap(&targets, IID_PPV_ARGS(targets_.GetAddressOf())), "head tiles: targets");
        for (UINT index = 0; index < kDescriptors; ++index) {
            describe(index, index == 0U ? previous_.Get() : (index == 1U ? current_.Get() : nullptr), kFormat, slices);
        }
        for (UINT slice = 0; slice < slices; ++slice) {
            D3D12_RENDER_TARGET_VIEW_DESC view{};
            view.Format = kFormat;
            view.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2DARRAY;
            view.Texture2DArray = {0, slice, 1, 0};
            gpu.device->CreateRenderTargetView(target_.Get(), &view, target(slice));
        }
        make_pipelines();
        D3D12_QUERY_HEAP_DESC statistics{D3D12_QUERY_HEAP_TYPE_PIPELINE_STATISTICS, 1, 0};
        require_hresult(gpu.device->CreateQueryHeap(&statistics, IID_PPV_ARGS(statistics_.GetAddressOf())), "head tiles: statistics");
        counted_ = readback_buffer(sizeof(D3D12_QUERY_DATA_PIPELINE_STATISTICS));
    }

    // `state` of every cell, a view after the other, each `columns` x `rows`.
    void set_mask(const std::vector<float>& state, UINT columns, UINT rows) {
        std::vector<std::uint8_t> bytes(state.size() * 8U);
        for (std::size_t cell = 0; cell < state.size(); ++cell) {
            const std::array<std::uint16_t, 4> texel{hud_half(1.0F), 0, hud_half(state[cell]), hud_half(state[cell])};
            std::memcpy(&bytes[cell * 8U], texel.data(), 8U);
        }
        mask_ = hud_texture(gpu_, columns, rows, DXGI_FORMAT_R16G16B16A16_FLOAT, 2);
        hud_upload(gpu_, mask_.Get(), std::move(bytes), columns * 8U);
        describe(10, mask_.Get(), DXGI_FORMAT_R16G16B16A16_FLOAT, 2); // t10
    }

    // The pass over one view: in tiles as the synthesizer draws it, or over the whole view.
    void record(ID3D12GraphicsCommandList* list, const HeadTileConstants& constants, bool tiles) const {
        ID3D12DescriptorHeap* heaps[] = {views_.Get()};
        list->SetDescriptorHeaps(1, heaps);
        list->SetGraphicsRootSignature(root_.Get());
        list->SetPipelineState((tiles ? tiles_ : whole_).Get());
        list->SetGraphicsRootDescriptorTable(0, views_->GetGPUDescriptorHandleForHeapStart());
        list->SetGraphicsRoot32BitConstants(1, 62, &constants, 0);
        list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        const std::array<float, 4>& rect = constants.views[constants.view_index].target_rect;
        const D3D12_VIEWPORT viewport{rect[0], rect[1], rect[2], rect[3], 0.0F, 1.0F};
        const D3D12_RECT scissor{static_cast<LONG>(rect[0]), static_cast<LONG>(rect[1]),
            static_cast<LONG>(rect[0] + rect[2]), static_cast<LONG>(rect[1] + rect[3])};
        list->RSSetViewports(1, &viewport);
        list->RSSetScissorRects(1, &scissor);
        const D3D12_CPU_DESCRIPTOR_HANDLE to = target(constants.slice);
        list->OMSetRenderTargets(1, &to, FALSE, nullptr);
        if (tiles) {
            xrfg::draw_head_mesh(list, rect, constants.synthesis_flags);
        } else {
            list->DrawInstanced(3, 1, 0, 0);
        }
    }

    // Everything recorded so far is done before what follows. For every shader stage: a barrier for the pixel shader alone
    // lets the tiles' vertex shader start during the draw before, and its time then counts as that one's.
    void drain(ID3D12GraphicsCommandList* list) const {
        constexpr D3D12_RESOURCE_STATES kRead = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
        const std::array<D3D12_RESOURCE_BARRIER, 2> there{hud_transition(target_.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, kRead),
            hud_transition(target_.Get(), kRead, D3D12_RESOURCE_STATE_RENDER_TARGET)};
        list->ResourceBarrier(1, &there[0]);
        list->ResourceBarrier(1, &there[1]);
    }

    struct Image {
        std::vector<std::uint8_t> bytes;
        std::uint64_t shaded{}; // pixels
    };
    // What is under the pass: a colour that it never makes, in whole codes, which every card rounds alike.
    static constexpr std::array<std::uint8_t, 4> kBare{26, 230, 51, 0};
    [[nodiscard]] Image draw(std::span<const HeadTileConstants> views, bool tiles) const {
        hud_run(gpu_, [&](ID3D12GraphicsCommandList* list) {
            constexpr std::array<float, 4> clear{kBare[0] / 255.0F, kBare[1] / 255.0F, kBare[2] / 255.0F, kBare[3] / 255.0F};
            for (UINT slice = 0; slice < slices_; ++slice) {
                list->ClearRenderTargetView(target(slice), clear.data(), 0, nullptr);
            }
            list->BeginQuery(statistics_.Get(), D3D12_QUERY_TYPE_PIPELINE_STATISTICS, 0);
            for (const HeadTileConstants& view : views) record(list, view, tiles);
            list->EndQuery(statistics_.Get(), D3D12_QUERY_TYPE_PIPELINE_STATISTICS, 0);
            list->ResolveQueryData(statistics_.Get(), D3D12_QUERY_TYPE_PIPELINE_STATISTICS, 0, 1, counted_.Get(), 0);
        });
        Image image;
        image.bytes = hud_readback(gpu_, target_.Get(), width_ * 4U, D3D12_RESOURCE_STATE_RENDER_TARGET);
        D3D12_QUERY_DATA_PIPELINE_STATISTICS* counted = nullptr;
        require_hresult(counted_->Map(0, nullptr, reinterpret_cast<void**>(&counted)), "head tiles: count");
        image.shaded = counted->PSInvocations;
        counted_->Unmap(0, nullptr);
        return image;
    }
    [[nodiscard]] static std::size_t kept(const Image& image) {
        std::size_t pixels = 0;
        for (std::size_t at = 0; at < image.bytes.size(); at += 4U) {
            pixels += std::memcmp(&image.bytes[at], kBare.data(), 4U) != 0;
        }
        return pixels;
    }

    [[nodiscard]] ComPtr<ID3D12Resource> readback_buffer(UINT64 bytes) const {
        D3D12_HEAP_PROPERTIES heap{};
        heap.Type = D3D12_HEAP_TYPE_READBACK;
        D3D12_RESOURCE_DESC description{};
        description.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        description.Width = bytes;
        description.Height = description.DepthOrArraySize = description.MipLevels = 1;
        description.SampleDesc.Count = 1;
        description.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        ComPtr<ID3D12Resource> buffer;
        require_hresult(gpu_.device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &description,
                            D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(buffer.GetAddressOf())),
            "head tiles: readback");
        return buffer;
    }

private:
    static constexpr DXGI_FORMAT kFormat = DXGI_FORMAT_R8G8B8A8_UNORM;
    static constexpr UINT kDescriptors = 16;

    // Coloured blocks, `shift` pixels to the left: the two frames differ everywhere.
    [[nodiscard]] ComPtr<ID3D12Resource> picture(UINT shift) const {
        std::vector<std::uint8_t> bytes(static_cast<std::size_t>(width_) * height_ * slices_ * 4U, 255);
        std::size_t at = 0;
        for (UINT slice = 0; slice < slices_; ++slice) {
            for (UINT y = 0; y < height_; ++y) {
                for (UINT x = 0; x < width_; ++x, at += 4U) {
                    const UINT block = ((x + shift) / 6U * 73856093U) ^ (y / 6U * 19349663U) ^ (slice * 83492791U);
                    for (UINT channel = 0; channel < 3U; ++channel) {
                        bytes[at + channel] = static_cast<std::uint8_t>(60U + (block >> (channel * 6U)) % 120U);
                    }
                }
            }
        }
        auto texture = hud_texture(gpu_, width_, height_, kFormat, static_cast<UINT16>(slices_));
        hud_upload(gpu_, texture.Get(), std::move(bytes), width_ * 4U);
        return texture;
    }

    void describe(UINT index, ID3D12Resource* texture, DXGI_FORMAT format, UINT slices) const {
        D3D12_SHADER_RESOURCE_VIEW_DESC view{};
        view.Format = format;
        view.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2DARRAY;
        view.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        view.Texture2DArray.MipLevels = 1;
        view.Texture2DArray.ArraySize = slices;
        auto at = views_->GetCPUDescriptorHandleForHeapStart();
        at.ptr += static_cast<SIZE_T>(index) * gpu_.device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
        gpu_.device->CreateShaderResourceView(texture, &view, at);
    }

    [[nodiscard]] D3D12_CPU_DESCRIPTOR_HANDLE target(UINT slice) const {
        auto at = targets_->GetCPUDescriptorHandleForHeapStart();
        at.ptr += static_cast<SIZE_T>(slice) * gpu_.device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
        return at;
    }

    void make_pipelines() {
        D3D12_DESCRIPTOR_RANGE range{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, kDescriptors, 0, 0, 0};
        std::array<D3D12_ROOT_PARAMETER, 2> parameters{};
        parameters[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        parameters[0].DescriptorTable = {1, &range};
        parameters[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        parameters[1].Constants = {0, 0, 62};
        D3D12_STATIC_SAMPLER_DESC sampler{};
        sampler.Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR;
        sampler.AddressU = sampler.AddressV = sampler.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
        sampler.ComparisonFunc = D3D12_COMPARISON_FUNC_NEVER;
        const D3D12_ROOT_SIGNATURE_DESC root{2, parameters.data(), 1, &sampler, D3D12_ROOT_SIGNATURE_FLAG_NONE};
        ComPtr<ID3DBlob> blob, error;
        require_hresult(D3D12SerializeRootSignature(&root, D3D_ROOT_SIGNATURE_VERSION_1, blob.GetAddressOf(), error.GetAddressOf()),
            "head tiles: root signature");
        require_hresult(gpu_.device->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(), IID_PPV_ARGS(root_.GetAddressOf())),
            "head tiles: CreateRootSignature");
        D3D12_GRAPHICS_PIPELINE_STATE_DESC description{};
        description.pRootSignature = root_.Get();
        description.VS = {g_xrfg_fullscreen_vertex_shader, sizeof(g_xrfg_fullscreen_vertex_shader)};
        description.PS = {g_xrfg_head_mesh_pixel_shader, sizeof(g_xrfg_head_mesh_pixel_shader)};
        description.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
        description.SampleMask = UINT_MAX;
        description.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
        description.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
        description.RasterizerState.DepthClipEnable = TRUE;
        description.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        description.NumRenderTargets = 1;
        description.RTVFormats[0] = kFormat;
        description.SampleDesc.Count = 1;
        require_hresult(gpu_.device->CreateGraphicsPipelineState(&description, IID_PPV_ARGS(whole_.GetAddressOf())), "head tiles: whole view");
        tiles_ = xrfg::create_head_mesh_pipeline(gpu_.device.Get(), description);
        require(tiles_ != nullptr, "head tiles: the pass's pipeline");
    }

    Gpu& gpu_;
    UINT width_, height_, slices_;
    ComPtr<ID3D12Resource> previous_, current_, target_, mask_, counted_;
    ComPtr<ID3D12DescriptorHeap> views_, targets_;
    ComPtr<ID3D12RootSignature> root_;
    ComPtr<ID3D12PipelineState> whole_, tiles_;
    ComPtr<ID3D12QueryHeap> statistics_;
};

// Geometry fixed to the head as a visor's edge or a helmet's shell has it (a thin arc at the edge of the view), or as the
// AH-64D's monocle (a ring in it); -1 to 1 across the view.
enum class HeadTileShape { none, edge, ring };
float head_tile_shape(HeadTileShape shape, float u, float v) {
    const float r = shape == HeadTileShape::edge ? std::sqrt(u * u * 0.80F + (v + 0.05F) * (v + 0.05F) * 0.92F)
                                                 : std::sqrt((u - 0.1F) * (u - 0.1F) + v * v * 0.8F);
    const float middle = shape == HeadTileShape::edge ? 0.988F : 0.40F, half = shape == HeadTileShape::edge ? 0.012F : 0.04F;
    if (shape == HeadTileShape::none || (shape == HeadTileShape::edge && v > 0.0F) || std::abs(r - middle) > half + 0.01F) {
        return kHeadTileNone;
    }
    return std::abs(r - middle) > half ? kHeadTileBorder : kHeadTileInside;
}

struct HeadTileSize {
    const char* name;
    UINT width, height, slices, cell; // cell: 4 << cell pixels
    float tan_x, tan_y;
};
// The head turns `degrees` between two real frames; the generated image is shown halfway.
std::vector<HeadTileConstants> head_tile_views(const HeadTileSize& size, float degrees) {
    std::vector<HeadTileConstants> views(size.slices);
    for (UINT slice = 0; slice < size.slices; ++slice) {
        HeadTileConstants& view = views[slice];
        view.width = size.width;
        view.height = size.height;
        view.array_size = size.slices;
        view.view_index = view.slice = slice;
        view.display = head_yaw(degrees * 0.5F);
        view.synthesis_flags = 16U | (size.cell << 6U) | (32768U << 8U);
        for (auto& mapping : view.views) {
            mapping.target_to_source = head_yaw(degrees);
            mapping.source_tangents = mapping.target_tangents = {-size.tan_x, size.tan_x, size.tan_y, -size.tan_y};
            mapping.source_rect = mapping.target_rect = {0.0F, 0.0F, static_cast<float>(size.width), static_cast<float>(size.height)};
        }
    }
    return views;
}
// Returns the share of the cells that hold such geometry.
float head_tile_mask(HeadTiles& pass, const HeadTileSize& size, HeadTileShape shape) {
    const UINT cell = 4U << size.cell, columns = (size.width + cell - 1U) / cell, rows = (size.height + cell - 1U) / cell;
    std::vector<float> state;
    std::size_t marked = 0;
    for (UINT at = 0; at < columns * rows * 2U; ++at) {
        const UINT x = at % columns, y = at / columns % rows;
        state.push_back(head_tile_shape(shape, (x + 0.5F) / columns * 2.0F - 1.0F, (y + 0.5F) / rows * 2.0F - 1.0F));
        marked += state.back() < 0.0F;
    }
    pass.set_mask(state, columns, rows);
    return static_cast<float>(marked) / static_cast<float>(state.size());
}

// The pass's GPU time in microseconds, over the whole view and in tiles, each sorted. Both ways in turn in one command
// list, the first of them by turns too; a list before the `lists` that count warms up.
std::array<std::vector<double>, 2> head_tile_times(
    Gpu& gpu, const HeadTiles& pass, std::span<const HeadTileConstants> views, UINT pairs, UINT lists) {
    UINT64 frequency = 0;
    require_hresult(gpu.queue->GetTimestampFrequency(&frequency), "head tiles: frequency");
    const D3D12_QUERY_HEAP_DESC description{D3D12_QUERY_HEAP_TYPE_TIMESTAMP, pairs * 4U, 0};
    ComPtr<ID3D12QueryHeap> stamps;
    require_hresult(gpu.device->CreateQueryHeap(&description, IID_PPV_ARGS(stamps.GetAddressOf())), "head tiles: stamps");
    const auto read = pass.readback_buffer(description.Count * sizeof(std::uint64_t));
    const auto way = [](UINT run) { return (run + run / 2U) % 2U; }; // 0 1, 1 0, 0 1
    std::array<std::vector<double>, 2> us;
    for (UINT turn = 0; turn <= lists; ++turn) {
        hud_run(gpu, [&](ID3D12GraphicsCommandList* list) {
            for (UINT run = 0; run < pairs * 2U; ++run) {
                pass.drain(list);
                list->EndQuery(stamps.Get(), D3D12_QUERY_TYPE_TIMESTAMP, run * 2U);
                for (const HeadTileConstants& view : views) pass.record(list, view, way(run) != 0U);
                pass.drain(list);
                list->EndQuery(stamps.Get(), D3D12_QUERY_TYPE_TIMESTAMP, run * 2U + 1U);
            }
            list->ResolveQueryData(stamps.Get(), D3D12_QUERY_TYPE_TIMESTAMP, 0, description.Count, read.Get(), 0);
        });
        std::uint64_t* at = nullptr;
        require_hresult(read->Map(0, nullptr, reinterpret_cast<void**>(&at)), "head tiles: times");
        for (UINT run = 0; turn != 0U && run < pairs * 2U; ++run) {
            us[way(run)].push_back(static_cast<double>(at[run * 2U + 1U] - at[run * 2U]) * 1e6 / static_cast<double>(frequency));
        }
        read->Unmap(0, nullptr);
    }
    for (auto& times : us) std::sort(times.begin(), times.end());
    return us;
}

// Views, turns and geometry at random: single cells, so that each of the places HeadMeshPS looks at counts by itself.
// The start is one with which every place and margin of head_tile_needed shows when it is left out, the bend in one scene.
void test_head_mesh_tiles_random(Gpu& gpu) {
    constexpr UINT kWidth = 424, kHeight = 328, kScenes = 320;
    HeadTiles pass(gpu, kWidth, kHeight, 2);
    HudRandom random{0x1237F67AU};
    const auto between = [&](float low, float high) { return low + (high - low) * random.next(); };
    const auto whole = [&](UINT low, UINT high) { return low + static_cast<UINT>(between(0.0F, static_cast<float>(high - low) + 0.999F)); };
    std::size_t kept = 0, scenes_kept = 0;
    std::uint64_t shaded = 0, shaded_whole = 0;
    for (UINT scene = 0; scene < kScenes; ++scene) {
        const float degrees = std::array<float, 4>{1.0F, 14.0F, 90.0F, 180.0F}[scene % 4U];
        const UINT code = whole(0, 3), cell = 4U << code, columns = (kWidth + cell - 1U) / cell, rows = (kHeight + cell - 1U) / cell;
        const auto turn = [&] {
            const float x = between(-1.0F, 1.0F), y = between(-1.0F, 1.0F), z = between(-0.4F, 0.4F);
            const float half = head_rad(degrees * between(0.2F, 1.0F)) * 0.5F;
            const float axis = std::sin(half) / std::max(std::sqrt(x * x + y * y + z * z), 1.0e-3F);
            return xrfg::Quaternion{x * axis, y * axis, z * axis, std::cos(half)};
        };
        std::array<HeadTileConstants, 2> views{};
        std::vector<float> state(static_cast<std::size_t>(columns) * rows * 2U, kHeadTileNone);
        for (UINT eye = 0; eye < 2U; ++eye) {
            HeadTileConstants& view = views[eye];
            view.width = kWidth;
            view.height = kHeight;
            view.array_size = 2;
            view.view_index = view.slice = eye;
            view.use_game_motion = random.next() < 0.5F ? 0U : 1U << 17U; // linear light
            view.synthesis_flags = 16U | (code << 6U) | (whole(1, 65535) << 8U);
            view.head_to_previous = random.next() < 0.5F ? xrfg::Quaternion{} : turn();
            view.display = turn();
            auto& mapping = view.views[eye];
            mapping.target_to_source = turn();
            const UINT width = whole(90, kWidth), height = whole(90, kHeight);
            mapping.target_rect = {static_cast<float>(whole(0, kWidth - width)), static_cast<float>(whole(0, kHeight - height)),
                static_cast<float>(width), static_cast<float>(height)};
            mapping.source_rect = {0.0F, 0.0F, static_cast<float>(kWidth), static_cast<float>(kHeight)};
            mapping.target_tangents = {-between(0.2F, 1.5F), between(0.2F, 1.5F), between(0.2F, 1.3F), -between(0.2F, 1.3F)};
            mapping.source_tangents = {-1.0F, 1.0F, 0.8F, -0.8F};
            // Up to three cells, half of them at an edge or corner; one scene in eight has none.
            for (UINT count = scene % 8U == 7U ? 0U : whole(1, 3); count != 0U; --count) {
                const UINT right = (width - 1U) / cell, bottom = (height - 1U) / cell;
                const UINT x = random.next() < 0.5F ? whole(0, right) : (random.next() < 0.5F ? 0U : right);
                const UINT y = random.next() < 0.5F ? whole(0, bottom) : (random.next() < 0.5F ? 0U : bottom);
                state[(static_cast<std::size_t>(eye) * rows + y) * columns + x] = random.next() < 0.5F ? kHeadTileBorder : kHeadTileInside;
            }
        }
        pass.set_mask(state, columns, rows);
        const auto expected = pass.draw(views, false), drawn = pass.draw(views, true);
        std::size_t wrong = 0;
        for (std::size_t at = 0; at < expected.bytes.size(); at += 4U) {
            wrong += std::memcmp(&expected.bytes[at], &drawn.bytes[at], 4U) != 0;
        }
        const std::size_t here = HeadTiles::kept(expected);
        require(wrong == 0, "head tiles: scene " + std::to_string(scene) + " (turns up to " + std::to_string(int(degrees)) +
                " degrees): " + std::to_string(wrong) + " of " + std::to_string(here) + " kept pixels differ");
        kept += here;
        scenes_kept += here != 0U;
        shaded += drawn.shaded;
        shaded_whole += expected.shaded;
    }
    std::cout << "head tiles: " << kScenes << " random scenes the same to the byte; " << scenes_kept << " with kept pixels, " << kept
              << " of them; " << shaded << " pixels shaded, " << shaded_whole << " over the whole views\n";
    require(scenes_kept > kScenes / 2U && kept > 200000U, "head tiles: the random scenes hardly keep a pixel: this test shows nothing");
    // One projection turned while the other is identity, so each projection's bend slack is tested on its own.
    struct OneBend {
        const char* name;
        UINT code, x, y, width, height, mark_x, mark_y;
        std::array<float, 4> tangents;
        xrfg::Quaternion display, target_to_source;
    };
    const float h65 = head_rad(-65.0F) * 0.5F;
    for (const OneBend& c : {
             OneBend{"previous bend alone", 0, 0, 0, kWidth, kHeight, 76, 46, {-1.4F, 1.4F, 1.2F, -1.2F},
                 {0.0F, 0.0F, 0.0F, 1.0F}, {0.4171F, 0.4153F, 0.2582F, 0.7660F}},
             OneBend{"drawn bend alone", 1, 0, 0, 413, kHeight, 31, 11, {-1.5F, 1.5F, 1.3F, -1.3F},
                 {std::sin(h65), 0.0F, std::cos(h65), 0.0F}, {0.0F, 0.0F, 0.0F, 1.0F}}}) {
        const UINT cell = 4U << c.code, columns = (kWidth + cell - 1U) / cell, rows = (kHeight + cell - 1U) / cell;
        std::vector<float> state(static_cast<std::size_t>(columns) * rows * 2U, kHeadTileNone);
        state[static_cast<std::size_t>(c.mark_y) * columns + c.mark_x] = kHeadTileInside;
        pass.set_mask(state, columns, rows);
        HeadTileConstants view{};
        view.width = kWidth;
        view.height = kHeight;
        view.array_size = 2;
        view.synthesis_flags = 16U | (c.code << 6U) | (32768U << 8U);
        view.display = c.display;
        view.views[0].target_to_source = c.target_to_source;
        view.views[0].target_rect = {static_cast<float>(c.x), static_cast<float>(c.y), static_cast<float>(c.width), static_cast<float>(c.height)};
        view.views[0].source_rect = {0.0F, 0.0F, static_cast<float>(kWidth), static_cast<float>(kHeight)};
        view.views[0].target_tangents = c.tangents;
        view.views[0].source_tangents = {-1.0F, 1.0F, 0.8F, -0.8F};
        const std::array<HeadTileConstants, 1> single{view};
        const auto expected = pass.draw(single, false), drawn = pass.draw(single, true);
        require(expected.bytes == drawn.bytes, std::string("head tiles: ") + c.name + " differs from the whole view");
        require(HeadTiles::kept(expected) > 0U, std::string("head tiles: ") + c.name + " kept no pixel");
    }
}

// As in a flight, at the size of a foveated periphery: what is shaded.
void test_head_mesh_tiles_shaded(Gpu& gpu) {
    const HeadTileSize size{"periphery", 1660, 1336, 2, 0, 1.25F, 1.05F};
    HeadTiles pass(gpu, size.width, size.height, size.slices);
    const double area = static_cast<double>(size.width) * size.height * size.slices;
    for (const HeadTileShape shape : {HeadTileShape::none, HeadTileShape::edge, HeadTileShape::ring}) {
        const float marked = head_tile_mask(pass, size, shape);
        for (const float degrees : {0.0F, 0.6F, 4.0F}) {
            const auto views = head_tile_views(size, degrees);
            const auto expected = pass.draw(views, false), drawn = pass.draw(views, true);
            const double shaded = static_cast<double>(drawn.shaded) / area, kept = static_cast<double>(HeadTiles::kept(expected)) / area;
            std::cout << "head tiles: " << marked * 100.0F << " % of the cells fixed to the head, " << degrees << " degrees a frame: "
                      << kept * 100.0 << " % of the pixels kept, " << shaded * 100.0 << " % shaded, "
                      << static_cast<double>(expected.shaded) / area * 100.0 << " % over the whole view\n";
            require(expected.bytes == drawn.bytes, "head tiles: not the image of the pass over the whole view");
            require(shape != HeadTileShape::none || kept == 0.0, "head tiles: pixels kept with nothing fixed to the head");
            require(shape != HeadTileShape::none || drawn.shaded == 0U, "head tiles: pixels shaded with nothing fixed to the head");
            require(shaded <= kept * 1.25 + 0.03, "head tiles: far more pixels shaded than kept");
        }
    }
}

void test_head_mesh_tiles(Gpu& gpu) {
    test_head_mesh_tiles_random(gpu);
    test_head_mesh_tiles_shaded(gpu);
}

// XRFG_TEST_HEAD_MESH_FAST_TURN=1: a stutter in a fast look, where the places of one tile lie all over the mask. Such a
// tile is drawn at once: to read the whole mask for each first takes about 100 times as long as the whole view. Only the
// time shows it, the image is the same, and only a real card's: on WARP the two hardly differ.
void test_head_mesh_fast_turn(Gpu& gpu) {
    const HeadTileSize size{"periphery", 1660, 1336, 2, 0, 1.25F, 1.05F};
    HeadTiles pass(gpu, size.width, size.height, size.slices);
    head_tile_mask(pass, size, HeadTileShape::none);
    const auto us = head_tile_times(gpu, pass, head_tile_views(size, 45.0F), 2, 2);
    std::cout << "head tiles: 45 degrees a frame, " << us[1].front() << " us in tiles, " << us[0].front() << " us over the whole view\n";
    require(us[1].front() < us[0].front() * 8.0, "head tiles: in a fast turn the tiles take far longer than the whole view");
}

// XRFG_TEST_HEAD_MESH_BENCH=1 (label bench): the pass's GPU time over the whole view and in tiles, at the sizes of a
// Pimax Dream Air: one eye of normal frame generation, both eyes of the foveated focus and periphery. Times printed, the
// image's bytes required.
void bench_head_mesh(Gpu& gpu) {
    for (const HeadTileSize& size : {HeadTileSize{"one eye 5190x4168", 5190, 4168, 1, 2, 1.25F, 1.05F},
             HeadTileSize{"focus 2 x 2736x1872", 2736, 1872, 2, 1, 0.46F, 0.32F},
             HeadTileSize{"periphery 2 x 1660x1336", 1660, 1336, 2, 0, 1.25F, 1.05F}}) {
        HeadTiles pass(gpu, size.width, size.height, size.slices);
        for (const HeadTileShape shape : {HeadTileShape::none, HeadTileShape::edge, HeadTileShape::ring}) {
            const float marked = head_tile_mask(pass, size, shape);
            for (const float degrees : {0.0F, 0.6F, 4.0F}) {
                const auto views = head_tile_views(size, degrees);
                const auto us = head_tile_times(gpu, pass, views, 12, 3);
                const auto expected = pass.draw(views, false), drawn = pass.draw(views, true);
                std::cout << "head mesh bench, " << size.name << ", " << marked * 100.0F << " % of the cells, " << degrees << " degrees a frame:";
                for (std::size_t way = 0; way < 2; ++way) {
                    const auto part = [&](std::size_t tenth) { return std::lround(us[way][us[way].size() * tenth / 10U]); };
                    std::cout << (way == 0 ? " whole view " : ", tiles ") << part(5) << " us (" << part(1) << " to " << part(9) << ")";
                }
                std::cout << "; " << static_cast<double>(drawn.shaded) * 100.0 / static_cast<double>(expected.shaded) << " % of the pixels shaded\n";
                require(expected.bytes == drawn.bytes, "head mesh bench: the tiles make another image");
            }
        }
    }
}
