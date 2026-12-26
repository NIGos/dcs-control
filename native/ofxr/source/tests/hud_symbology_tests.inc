// DCS Control (0049): the HUD / helmet symbology ([ofxr] hud_symbology, R89
// v1, contract xrfg/dcsvr_symbology.h). Included by cockpit_mask_tests.cpp
// inside its namespace (its Gpu, FakeProducer, test_suffix, test_options).
//  - The consumer against a fake producer block and D3D12 atlases (NT
//    handles): pairing with the mask slot (index, seq, generation, fence),
//    the present windows copied, overflow ignored, present = 0, no layout,
//    the reader heartbeat at 2040, [ofxr] hud_symbology off, and the held set
//    across an inactive stretch with the same generation (0044).
//  - The passes on D3D12 textures: removal then re-add over the same
//    background gives the frame back within a code; over a background
//    shifted by 4 px with coverage alpha against the additive delta; the
//    focus view's mapping and Quad Views' edge blend against focus_rect() /
//    focus_weight(); the collimated symbology's rotation at 20 deg/s; the
//    helmet symbology left where it was; classes other than 1 and 2 never
//    touched.
//  - k/N's nearest frame; the cockpit mask's resample on a 128 texel (one
//    texel of dilation); and the synthesis itself: present = 0 bit-identical
//    to the key off, the real frame's copy untouched, a static HUD over a
//    still and over a moving world.

namespace csy = dcsvr_symbology;

std::uint16_t hud_half(float value) {
    return DirectX::PackedVector::XMConvertFloatToHalf(value);
}

float hud_decode(std::uint8_t code) {
    const float c = static_cast<float>(code) / 255.0F;
    return c <= 0.04045F ? c / 12.92F : std::pow((c + 0.055F) / 1.055F, 2.4F);
}

std::uint8_t hud_encode(float linear) {
    const float l = std::clamp(linear, 0.0F, 1.0F);
    const float c = l <= 0.0031308F ? l * 12.92F : 1.055F * std::pow(l, 1.0F / 2.4F) - 0.055F;
    return static_cast<std::uint8_t>(std::lround(c * 255.0F));
}

// A small, repeatable random sequence.
struct HudRandom {
    std::uint32_t state{0x12345678U};
    float next() {
        state = state * 1664525U + 1013904223U;
        return static_cast<float>(state >> 8U) / 16777216.0F;
    }
};

D3D12_RESOURCE_BARRIER hud_transition(ID3D12Resource* resource, D3D12_RESOURCE_STATES before,
    D3D12_RESOURCE_STATES after) {
    D3D12_RESOURCE_BARRIER barrier{};
    barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    barrier.Transition.pResource = resource;
    barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    barrier.Transition.StateBefore = before;
    barrier.Transition.StateAfter = after;
    return barrier;
}

// Records `record` on a direct list and waits for it.
void hud_run(Gpu& gpu, const std::function<void(ID3D12GraphicsCommandList*)>& record) {
    ComPtr<ID3D12CommandAllocator> allocator;
    ComPtr<ID3D12GraphicsCommandList> list;
    require_hresult(gpu.device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,
                        IID_PPV_ARGS(allocator.GetAddressOf())),
        "hud: allocator");
    require_hresult(gpu.device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator.Get(), nullptr,
                        IID_PPV_ARGS(list.GetAddressOf())),
        "hud: list");
    record(list.Get());
    require_hresult(list->Close(), "hud: Close");
    ID3D12CommandList* lists[] = {list.Get()};
    gpu.queue->ExecuteCommandLists(1, lists);
    require_hresult(gpu.queue->Signal(gpu.fence.Get(), ++gpu.fence_value), "hud: Signal");
    gpu.wait(gpu.fence.Get(), gpu.fence_value);
}

ComPtr<ID3D12Resource> hud_texture(Gpu& gpu, UINT width, UINT height, DXGI_FORMAT format, UINT16 slices = 1,
    D3D12_RESOURCE_FLAGS flags = D3D12_RESOURCE_FLAG_NONE, D3D12_HEAP_FLAGS heap_flags = D3D12_HEAP_FLAG_NONE,
    D3D12_RESOURCE_STATES state = D3D12_RESOURCE_STATE_COMMON) {
    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = D3D12_HEAP_TYPE_DEFAULT;
    D3D12_RESOURCE_DESC description{};
    description.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    description.Width = width;
    description.Height = height;
    description.DepthOrArraySize = slices;
    description.MipLevels = 1;
    description.Format = format;
    description.SampleDesc.Count = 1;
    description.Flags = flags;
    ComPtr<ID3D12Resource> texture;
    require_hresult(gpu.device->CreateCommittedResource(&heap, heap_flags, &description, state, nullptr,
                        IID_PPV_ARGS(texture.GetAddressOf())),
        "hud: texture");
    return texture;
}

// Every slice of `texture` (in `state`) from / to `bytes` (slice after slice,
// `row_bytes` a row).
void hud_transfer_slices(Gpu& gpu, ID3D12Resource* texture, std::vector<std::uint8_t>& bytes, UINT row_bytes,
    bool upload, D3D12_RESOURCE_STATES state) {
    const D3D12_RESOURCE_DESC description = texture->GetDesc();
    const UINT slices = description.DepthOrArraySize;
    std::vector<D3D12_PLACED_SUBRESOURCE_FOOTPRINT> layouts(slices);
    std::vector<UINT> rows(slices);
    std::vector<UINT64> row_sizes(slices);
    UINT64 total = 0;
    gpu.device->GetCopyableFootprints(&description, 0, slices, 0, layouts.data(), rows.data(), row_sizes.data(), &total);
    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = upload ? D3D12_HEAP_TYPE_UPLOAD : D3D12_HEAP_TYPE_READBACK;
    D3D12_RESOURCE_DESC buffer{};
    buffer.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    buffer.Width = total;
    buffer.Height = 1;
    buffer.DepthOrArraySize = 1;
    buffer.MipLevels = 1;
    buffer.SampleDesc.Count = 1;
    buffer.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    ComPtr<ID3D12Resource> staging;
    require_hresult(gpu.device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &buffer,
                        upload ? D3D12_RESOURCE_STATE_GENERIC_READ : D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                        IID_PPV_ARGS(staging.GetAddressOf())),
        "hud: staging");
    const std::size_t slice_bytes = static_cast<std::size_t>(row_bytes) * description.Height;
    if (!upload) {
        bytes.assign(slice_bytes * slices, 0);
    }
    std::uint8_t* mapped = nullptr;
    if (upload) {
        require_hresult(staging->Map(0, nullptr, reinterpret_cast<void**>(&mapped)), "hud: Map");
        for (UINT slice = 0; slice < slices; ++slice) {
            for (UINT y = 0; y < rows[slice]; ++y) {
                std::memcpy(mapped + layouts[slice].Offset + static_cast<std::size_t>(y) * layouts[slice].Footprint.RowPitch,
                    bytes.data() + slice * slice_bytes + static_cast<std::size_t>(y) * row_bytes, row_bytes);
            }
        }
        staging->Unmap(0, nullptr);
    }
    hud_run(gpu, [&](ID3D12GraphicsCommandList* list) {
        if (state != D3D12_RESOURCE_STATE_COMMON) {
            const auto to = hud_transition(texture, state,
                upload ? D3D12_RESOURCE_STATE_COPY_DEST : D3D12_RESOURCE_STATE_COPY_SOURCE);
            list->ResourceBarrier(1, &to);
        }
        for (UINT slice = 0; slice < slices; ++slice) {
            D3D12_TEXTURE_COPY_LOCATION image{};
            image.pResource = texture;
            image.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            image.SubresourceIndex = slice;
            D3D12_TEXTURE_COPY_LOCATION linear{};
            linear.pResource = staging.Get();
            linear.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
            linear.PlacedFootprint = layouts[slice];
            if (upload) {
                list->CopyTextureRegion(&image, 0, 0, 0, &linear, nullptr);
            } else {
                list->CopyTextureRegion(&linear, 0, 0, 0, &image, nullptr);
            }
        }
        if (state != D3D12_RESOURCE_STATE_COMMON) {
            const auto back = hud_transition(texture,
                upload ? D3D12_RESOURCE_STATE_COPY_DEST : D3D12_RESOURCE_STATE_COPY_SOURCE, state);
            list->ResourceBarrier(1, &back);
        }
    });
    if (!upload) {
        require_hresult(staging->Map(0, nullptr, reinterpret_cast<void**>(&mapped)), "hud: Map(readback)");
        for (UINT slice = 0; slice < slices; ++slice) {
            for (UINT y = 0; y < rows[slice]; ++y) {
                std::memcpy(bytes.data() + slice * slice_bytes + static_cast<std::size_t>(y) * row_bytes,
                    mapped + layouts[slice].Offset + static_cast<std::size_t>(y) * layouts[slice].Footprint.RowPitch,
                    row_bytes);
            }
        }
        staging->Unmap(0, nullptr);
    }
}

void hud_upload(Gpu& gpu, ID3D12Resource* texture, std::vector<std::uint8_t> bytes, UINT row_bytes,
    D3D12_RESOURCE_STATES state = D3D12_RESOURCE_STATE_COMMON) {
    hud_transfer_slices(gpu, texture, bytes, row_bytes, true, state);
}

std::vector<std::uint8_t> hud_readback(Gpu& gpu, ID3D12Resource* texture, UINT row_bytes,
    D3D12_RESOURCE_STATES state = D3D12_RESOURCE_STATE_COMMON) {
    std::vector<std::uint8_t> bytes;
    hud_transfer_slices(gpu, texture, bytes, row_bytes, false, state);
    return bytes;
}

// The symbology block as DCS Control's engine module shares it: its own
// RGBA16F emission and R8_UINT class atlases (NT handles), the mask
// producer's fence and generation, committed into the slot the mask producer
// just used. Atlas 64 x 32: views 0 / 1 (periphery, capacity 16 x 16) at
// (0, 0) / (0, 16), views 2 / 3 (focus, 24 x 32) at (16, 0) / (40, 0).
constexpr UINT kHudAtlasWidth = 64;
constexpr UINT kHudAtlasHeight = 32;

class FakeSymbologyProducer final {
public:
    FakeSymbologyProducer(Gpu& gpu, const std::wstring& suffix, const FakeProducer& mask) : gpu_(gpu) {
        const std::wstring name = std::wstring(csy::block_name) + suffix;
        mapping_ = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, 4096, name.c_str());
        require(mapping_ != nullptr, "symbology producer: CreateFileMappingW");
        block_ = static_cast<csy::Header*>(MapViewOfFile(mapping_, FILE_MAP_ALL_ACCESS, 0, 0, 4096));
        require(block_ != nullptr, "symbology producer: MapViewOfFile");
        make_resources(mask);
    }
    ~FakeSymbologyProducer() {
        close_handles();
        for (HANDLE handle : retired_) {
            CloseHandle(handle);
        }
        if (block_ != nullptr) {
            UnmapViewOfFile(block_);
        }
        if (mapping_ != nullptr) {
            CloseHandle(mapping_);
        }
    }
    FakeSymbologyProducer(const FakeSymbologyProducer&) = delete;
    FakeSymbologyProducer& operator=(const FakeSymbologyProducer&) = delete;

    // New atlases with the mask's (new) generation and fence.
    void make_resources(const FakeProducer& mask) {
        close_handles(true);
        for (int index = 0; index < csy::slot_count; ++index) {
            textures_[index] = hud_texture(gpu_, kHudAtlasWidth, kHudAtlasHeight, DXGI_FORMAT_R16G16B16A16_FLOAT, 1,
                D3D12_RESOURCE_FLAG_NONE, D3D12_HEAP_FLAG_SHARED);
            require_hresult(gpu_.device->CreateSharedHandle(
                                textures_[index].Get(), nullptr, GENERIC_ALL, nullptr, &handles_[index]),
                "symbology producer: emission handle");
            classes_[index] = hud_texture(gpu_, kHudAtlasWidth, kHudAtlasHeight, DXGI_FORMAT_R8_UINT, 1,
                D3D12_RESOURCE_FLAG_NONE, D3D12_HEAP_FLAG_SHARED);
            require_hresult(gpu_.device->CreateSharedHandle(
                                classes_[index].Get(), nullptr, GENERIC_ALL, nullptr, &class_handles_[index]),
                "symbology producer: class handle");
        }
        header_ = {};
        header_.magic = csy::block_magic;
        header_.version = csy::block_version;
        header_.structSize = sizeof(csy::Header);
        header_.flags = csy::header_flags::active | csy::header_flags::fence | csy::header_flags::reader_heartbeat |
            csy::header_flags::shares_mask_fence | csy::header_flags::class_atlas | csy::header_flags::qv_settings;
        header_.generation = mask.header_.generation;
        header_.slotCount = csy::slot_count;
        header_.format = csy::format_rgba16f;
        header_.atlasW = kHudAtlasWidth;
        header_.atlasH = kHudAtlasHeight;
        header_.ownerPid = GetCurrentProcessId();
        header_.adapterLuid = mask.header_.adapterLuid;
        for (int index = 0; index < csy::slot_count; ++index) {
            header_.textureHandle[index] = reinterpret_cast<std::uintptr_t>(handles_[index]);
            header_.classTextureHandle[index] = reinterpret_cast<std::uintptr_t>(class_handles_[index]);
        }
        header_.classFormat = csy::format_r8_uint;
        header_.emissionFlags = csy::emission_flags::hdr_overlay | csy::emission_flags::class_collimated |
            csy::emission_flags::class_head_locked | csy::emission_flags::common_excluded;
        header_.fenceHandle = mask.header_.fenceHandle;
        header_.qpcFrequency = qpc_frequency();
        header_.revision = csy::contract_revision;
        header_.qv.smoothenFocusViewEdges = 0.2F;
        header_.qv.focusViewShape = 0.0F;
        header_.qv.sharpenFocusView = 0.7F;
        publish();
    }

    // The symbology of the mask producer's last commit (its slot, seq and
    // display time): views in `present` present (bit v), those in
    // `overflow` overflowed (not present), a focus layout unless
    // `layout` is false; before the mask producer signals.
    void commit(FakeProducer& mask, std::uint32_t present = 15U, std::uint32_t overflow = 0U, bool layout = true) {
        const int slot = static_cast<int>(mask.header_.newestSlot);
        const cm::MaskSlot& mask_slot = mask.header_.slot[slot];
        pattern_.assign(static_cast<std::size_t>(kHudAtlasWidth) * kHudAtlasHeight * 8U, 0);
        classes_pattern_.assign(static_cast<std::size_t>(kHudAtlasWidth) * kHudAtlasHeight, 0);
        for (std::size_t texel = 0; texel < classes_pattern_.size(); ++texel) {
            for (std::size_t c = 0; c < 4; ++c) {
                const std::uint16_t half =
                    hud_half(static_cast<float>((texel * 7U + c * 3U + mask_slot.maskSeq) % 97U) / 97.0F);
                std::memcpy(&pattern_[texel * 8U + c * 2U], &half, 2);
            }
            classes_pattern_[texel] = static_cast<std::uint8_t>(texel % 4U);
        }
        hud_upload(gpu_, textures_[slot].Get(), pattern_, kHudAtlasWidth * 8U);
        hud_upload(gpu_, classes_[slot].Get(), classes_pattern_, kHudAtlasWidth);
        csy::EmissionSlot& record = header_.slot[slot];
        record = {};
        record.seq = mask_slot.maskSeq;
        record.engineFrame = mask_slot.engineFrame;
        record.displayTime = mask_slot.displayTime;
        record.flags = csy::slot_flags::valid | csy::slot_flags::display_time;
        record.viewMask = 15U;
        for (int view = 0; view < csy::max_views; ++view) {
            csy::EmissionView& entry = record.view[view];
            const bool focus = view >= 2;
            entry.x = focus ? 16U + 24U * static_cast<std::uint32_t>(view - 2) : 0U;
            entry.y = focus ? 0U : 16U * static_cast<std::uint32_t>(view);
            entry.capW = focus ? 24U : 16U;
            entry.capH = focus ? 32U : 16U;
            entry.outW = focus ? 200U : 100U;
            entry.outH = focus ? 180U : 90U;
            entry.winX = 10U + static_cast<std::uint32_t>(view);
            entry.winY = 5U;
            entry.winW = entry.capW - 2U;
            entry.winH = entry.capH - 3U;
            entry.flags = csy::view_flags::valid;
            if ((present & (1U << view)) != 0) {
                entry.flags |= csy::view_flags::present;
            } else {
                entry.winW = entry.winH = 0;
            }
            if ((overflow & (1U << view)) != 0) {
                entry.flags = csy::view_flags::valid | csy::view_flags::overflow;
                entry.winW = entry.winH = 0;
            }
            const float spread = focus ? 0.4F : 1.0F;
            entry.fovTan[0] = -spread;
            entry.fovTan[1] = spread;
            entry.fovTan[2] = 0.8F * spread;
            entry.fovTan[3] = -0.8F * spread;
        }
        for (int eye = 0; eye < csy::eye_count; ++eye) {
            csy::EyeFocus& focus = record.focus.eye[eye];
            const float eye_tan[4]{-1.0F, 1.0F, 0.8F, -0.8F};
            const float focus_tan[4]{-0.4F + 0.05F * static_cast<float>(eye), 0.3F, 0.25F, -0.35F};
            std::memcpy(focus.eyeFovTan, eye_tan, sizeof(eye_tan));
            std::memcpy(focus.focusFovTan, focus_tan, sizeof(focus_tan));
            float rect[4]{};
            require(csy::focus_rect(eye_tan, focus_tan, rect), "symbology producer: focus rect");
            std::memcpy(focus.rectNorm, rect, sizeof(rect));
        }
        record.focus.flags = layout ? csy::layout_flags::layout_valid | csy::layout_flags::from_submit : 0U;
        record.focus.fovSource = csy::fov_source_dcs_submitted;
        header_.newestSeq = record.seq;
        header_.newestSlot = static_cast<std::uint32_t>(slot);
        publish();
    }

    void publish() {
        header_.heartbeatQpc = qpc_now();
        csy::seqlock_write(block_, header_);
    }
    std::uint64_t reader_heartbeat() const {
        return csy::reader_heartbeat_of(block_).load(std::memory_order_acquire);
    }

    csy::Header header_{};
    std::vector<std::uint8_t> pattern_;
    std::vector<std::uint8_t> classes_pattern_;

private:
    void close_handles(bool keep = false) {
        for (auto* list : {&handles_, &class_handles_}) {
            for (HANDLE& handle : *list) {
                if (handle != nullptr) {
                    keep ? retired_.push_back(handle) : static_cast<void>(CloseHandle(handle));
                    handle = nullptr;
                }
            }
        }
    }

    Gpu& gpu_;
    HANDLE mapping_{};
    csy::Header* block_{};
    std::array<ComPtr<ID3D12Resource>, csy::slot_count> textures_{};
    std::array<ComPtr<ID3D12Resource>, csy::slot_count> classes_{};
    std::array<HANDLE, csy::slot_count> handles_{};
    std::array<HANDLE, csy::slot_count> class_handles_{};
    std::vector<HANDLE> retired_;
};

// The consumer: pairing, copies, overflow, present = 0, layout, heartbeat,
// the key off.
void test_hud_pairing_and_copies(Gpu& gpu) {
    const std::wstring suffix = test_suffix(L"hud");
    FakeProducer producer(gpu, suffix);
    FakeSymbologyProducer hud(gpu, suffix, producer);
    auto options = test_options(suffix);
    options.hud_symbology = true;
    {
        xrfg::CockpitMaskConsumer consumer;
        std::vector<std::int64_t> logged;
        require_hresult(consumer.initialize(gpu.device.Get(),
                            [&logged](std::int64_t code, std::uint64_t, std::uint64_t, std::uint64_t) {
                                logged.push_back(code);
                            },
                            options),
            "consumer initialize");
        // View 2 overflowed: not present, its window not copied (ignored).
        std::uint64_t seq = producer.commit(12000, 255);
        hud.commit(producer, 15U & ~4U, 4U);
        auto frame = consumer.acquire(12000);
        require(frame != nullptr && frame->hud && frame->hud_texture != nullptr && frame->hud_class_texture != nullptr,
            std::string("hud: a paired frame carries its symbology, last ") +
                std::to_string(static_cast<int>(consumer.stats().hud_last)));
        const xrfg::D3D12HudSymbology& symbology = frame->hud_symbology;
        require(symbology.views[0].present && symbology.views[1].present && !symbology.views[2].present &&
                symbology.views[3].present,
            "hud: the present views, the overflowed one not");
        const xrfg::D3D12HudSymbologyView& right_focus = symbology.views[3];
        require(right_focus.x == 40 && right_focus.y == 0 && right_focus.out_width == 200 &&
                right_focus.out_height == 180 && right_focus.window_x == 13 && right_focus.window_y == 5 &&
                right_focus.window_width == 22 && right_focus.window_height == 29,
            "hud: a view's sub-rect, output size and window");
        // The focus rect from the tangents (focus_rect()), both eyes.
        for (std::uint32_t eye = 0; eye < 2; ++eye) {
            const csy::EyeFocus& published = hud.header_.slot[hud.header_.newestSlot].focus.eye[eye];
            float rect[4]{};
            require(csy::focus_rect(published.eyeFovTan, published.focusFovTan, rect), "hud: focus_rect");
            require(symbology.eyes[eye].layout && symbology.eyes[eye].focus_rect[0] == rect[0] &&
                    symbology.eyes[eye].focus_rect[1] == rect[1] && symbology.eyes[eye].focus_rect[2] == rect[2] &&
                    symbology.eyes[eye].focus_rect[3] == rect[3],
                "hud: the eye's focus rect is focus_rect() of the published tangents");
        }
        require(symbology.eye_present(0) && symbology.eye_present(1), "hud: both eyes have symbology");
        require(symbology.focus_smoothing == 0.2F && symbology.focus_shape == 0.0F && !symbology.alpha_valid,
            "hud: Quad Views' edge blend, no coverage alpha (v1)");
        require(producer.reader_heartbeat() != 0 && hud.reader_heartbeat() != 0,
            "hud: the mask's and the symbology block's heartbeats (offset 2040) are stored");
        // One fence: the copy waits for the mask's seq.
        Sleep(50);
        require(frame->ready_fence->GetCompletedValue() < frame->ready_value, "hud: the copy waits for the shared fence");
        producer.signal(seq);
        gpu.wait(frame->ready_fence.Get(), frame->ready_value);
        const auto emission = gpu.readback_rows(frame->hud_texture.Get(), kHudAtlasWidth * 8U, kHudAtlasHeight);
        const auto classes = gpu.readback_rows(frame->hud_class_texture.Get(), kHudAtlasWidth, kHudAtlasHeight);
        const auto& slot = hud.header_.slot[hud.header_.newestSlot];
        std::size_t inside = 0, outside_nonzero = 0, mismatched = 0;
        for (UINT y = 0; y < kHudAtlasHeight; ++y) {
            for (UINT x = 0; x < kHudAtlasWidth; ++x) {
                const std::size_t texel = static_cast<std::size_t>(y) * kHudAtlasWidth + x;
                bool in_window = false;
                for (int view = 0; view < csy::max_views; ++view) {
                    const csy::EmissionView& m = slot.view[view];
                    if ((m.flags & csy::view_flags::present) != 0 && x >= m.x && x < m.x + m.winW && y >= m.y &&
                        y < m.y + m.winH) {
                        in_window = true;
                    }
                }
                const bool same = std::memcmp(&emission[texel * 8U], &hud.pattern_[texel * 8U], 8) == 0 &&
                    classes[texel] == hud.classes_pattern_[texel];
                if (in_window) {
                    ++inside;
                    mismatched += same ? 0U : 1U;
                } else {
                    outside_nonzero += classes[texel] != 0 ? 1U : 0U;
                }
            }
        }
        require(inside > 0 && mismatched == 0, "hud: the present windows are copied as published");
        require(outside_nonzero == 0, "hud: nothing outside the present windows is copied (the overflowed view's)");
        gpu.wait(producer.release_fence_.Get(), seq);
        frame.reset();

        const auto expect_none = [&](std::int64_t time, xrfg::CockpitHudLookup reason, const char* what,
                                     const std::function<void()>& tamper) {
            const std::uint64_t value = producer.commit(time, 255);
            hud.commit(producer);
            tamper();
            auto none = consumer.acquire(time);
            require(none != nullptr && !none->hud, std::string("hud: ") + what + " gives the mask alone");
            require(consumer.stats().hud_last == reason, std::string("hud: ") + what + " is not reported (" +
                    std::to_string(static_cast<int>(consumer.stats().hud_last)) + ")");
            producer.signal(value);
            gpu.wait(none->ready_fence.Get(), none->ready_value);
        };
        expect_none(12100, xrfg::CockpitHudLookup::no_view, "present = 0 in every view", [&] {
            hud.commit(producer, 0U);
        });
        expect_none(12200, xrfg::CockpitHudLookup::no_view, "every view overflowed", [&] {
            hud.commit(producer, 0U, 15U);
        });
        expect_none(12300, xrfg::CockpitHudLookup::no_view, "no focus layout", [&] {
            hud.commit(producer, 15U, 0U, false);
        });
        expect_none(12400, xrfg::CockpitHudLookup::unpaired, "another seq", [&] {
            hud.header_.slot[hud.header_.newestSlot].seq += 5;
            hud.publish();
        });
        expect_none(12500, xrfg::CockpitHudLookup::late_commit, "a late commit", [&] {
            hud.header_.slot[hud.header_.newestSlot].flags |= csy::slot_flags::late_commit;
            hud.publish();
        });
        expect_none(12600, xrfg::CockpitHudLookup::fence_mismatch, "another fence", [&] {
            hud.header_.fenceHandle += 4;
            hud.publish();
            hud.header_.fenceHandle -= 4;
        });
        expect_none(12700, xrfg::CockpitHudLookup::generation_mismatch, "another generation", [&] {
            hud.header_.generation += 1;
            hud.publish();
            hud.header_.generation -= 1;
        });
        hud.publish();
        const auto stats = consumer.stats();
        require(stats.hud_paired == 1 && stats.hud_misses == 7 && stats.hud_generations_opened == 1 &&
                stats.hud_overflow >= 5 && stats.hud_no_layout == 1 && stats.hud_view_present[2] < stats.hud_view_present[0],
            "hud: the frames counted by reason");
        require(std::find(logged.begin(), logged.end(), 17) != logged.end(), "hud: the textures opened (result=17)");
    }
    require(producer.reader_heartbeat() == 0 && hud.reader_heartbeat() == 0,
        "hud: both heartbeats are cleared when the consumer goes");
    // [ofxr] hud_symbology off: the block is not even opened.
    {
        xrfg::CockpitMaskConsumer consumer;
        require_hresult(consumer.initialize(gpu.device.Get(), {}, test_options(suffix)), "consumer initialize");
        const std::uint64_t seq = producer.commit(12800, 255);
        hud.commit(producer);
        auto frame = consumer.acquire(12800);
        require(frame != nullptr && !frame->hud && consumer.stats().hud_last == xrfg::CockpitHudLookup::off &&
                hud.reader_heartbeat() == 0,
            "hud off: the mask alone, no symbology heartbeat");
        producer.signal(seq);
        gpu.wait(frame->ready_fence.Get(), frame->ready_value);
    }
    std::cout << "hud symbology: pairing (slot, seq, generation, fence), window copies, overflow ignored, present = 0, "
                 "layout, heartbeat, [ofxr] hud_symbology\n";
}

// The held set (0044): the export off with the same generation keeps the
// symbology set opened, on again it pairs without another import; a new
// generation imports it again and drops the old one.
void test_hud_held_set(Gpu& gpu) {
    const std::wstring suffix = test_suffix(L"hudheld");
    FakeProducer producer(gpu, suffix);
    FakeSymbologyProducer hud(gpu, suffix, producer);
    auto options = test_options(suffix);
    options.hud_symbology = true;
    xrfg::CockpitMaskConsumer consumer;
    require_hresult(consumer.initialize(gpu.device.Get(), {}, options), "consumer initialize");
    const auto set_active = [&](bool active) {
        if (active) {
            producer.header_.flags |= cm::header_flags::active;
            hud.header_.flags |= csy::header_flags::active;
        } else {
            producer.header_.flags &= ~cm::header_flags::active;
            hud.header_.flags &= ~csy::header_flags::active;
        }
    };
    std::uint64_t seq = producer.commit(13000, 255);
    hud.commit(producer);
    auto frame = consumer.acquire(13000);
    require(frame != nullptr && frame->hud && consumer.stats().sets_opened == 2, "hud held: mask and symbology opened");
    producer.signal(seq);
    gpu.wait(frame->ready_fence.Get(), frame->ready_value);
    frame.reset();
    set_active(false);
    producer.commit(13100, 255);
    hud.commit(producer);
    require(consumer.acquire(13100) == nullptr && consumer.stats().sets_opened == 2 &&
            consumer.stats().sets_retired == 0,
        "hud held: the export off with the same generation keeps both sets");
    set_active(true);
    seq = producer.commit(13200, 255);
    hud.commit(producer);
    frame = consumer.acquire(13200);
    require(frame != nullptr && frame->hud && consumer.stats().hud_generations_opened == 1,
        "hud held: on again, paired without another import");
    producer.signal(seq);
    gpu.wait(frame->ready_fence.Get(), frame->ready_value);
    frame.reset();
    producer.make_resources();
    hud.make_resources(producer);
    seq = producer.commit(13300, 255);
    hud.commit(producer);
    frame = consumer.acquire(13300);
    require(frame != nullptr && frame->hud && consumer.stats().hud_generations_opened == 2,
        "hud held: a new generation imports the set again");
    producer.signal(seq);
    gpu.wait(frame->ready_fence.Get(), frame->ready_value);
    frame.reset();
    const ULONGLONG deadline = GetTickCount64() + 10000;
    while (consumer.stats().sets_retired != 0 && GetTickCount64() <= deadline) {
        Sleep(5);
        consumer.drop_idle();
    }
    require(consumer.stats().sets_retired == 0 && consumer.stats().sets_opened == 2,
        "hud held: the old generation's sets dropped once their copies completed");
    std::cout << "hud symbology: the held set across the export off (0044), a new generation imports again\n";
}

// k/N: the nearest real frame.
void test_hud_nearest_frame() {
    require(!xrfg::hud_readd_from_current(0.0F) && !xrfg::hud_readd_from_current(0.49F) &&
            xrfg::hud_readd_from_current(0.5F) && xrfg::hud_readd_from_current(0.51F) &&
            !xrfg::hud_readd_from_current(1.0F / 3.0F) && xrfg::hud_readd_from_current(2.0F / 3.0F) &&
            xrfg::hud_readd_from_current(1.0F),
        "hud: k/N < 0.5 the older frame, else the newer");
    std::cout << "hud symbology: the nearest frame by k/N (2X 1/2 newer; 3X 1/3 older, 2/3 newer)\n";
}

// One eye image of the passes' tests, its symbology and the D3D12 textures.
struct HudScene {
    UINT width{};
    UINT height{};
    std::vector<std::uint8_t> frame;     // P, RGBA8 sRGB bytes
    std::vector<std::uint8_t> emission;  // RGBA16F atlas
    std::vector<std::uint8_t> classes;   // R8 atlas
    UINT atlas_width{};
    UINT atlas_height{};
    xrfg::HudEyeInput eye{};
};

struct HudTextures {
    ComPtr<ID3D12Resource> source;
    ComPtr<ID3D12Resource> clean;
    ComPtr<ID3D12Resource> destination;
    ComPtr<ID3D12Resource> emission;
    ComPtr<ID3D12Resource> classes;
};

HudTextures hud_textures(Gpu& gpu, const HudScene& scene) {
    HudTextures out;
    const auto image = [&] {
        return hud_texture(gpu, scene.width, scene.height, DXGI_FORMAT_R8G8B8A8_TYPELESS, 1,
            D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET);
    };
    out.source = image();
    out.clean = image();
    out.destination = image();
    out.emission = hud_texture(gpu, scene.atlas_width, scene.atlas_height, DXGI_FORMAT_R16G16B16A16_FLOAT);
    out.classes = hud_texture(gpu, scene.atlas_width, scene.atlas_height, DXGI_FORMAT_R8_UINT);
    hud_upload(gpu, out.source.Get(), scene.frame, scene.width * 4U);
    hud_upload(gpu, out.clean.Get(), scene.frame, scene.width * 4U);
    hud_upload(gpu, out.emission.Get(), scene.emission, scene.atlas_width * 8U);
    hud_upload(gpu, out.classes.Get(), scene.classes, scene.atlas_width);
    return out;
}

void hud_record_removal(Gpu& gpu, xrfg::D3D12HudSymbologyPasses& passes, const HudScene& scene, HudTextures& t) {
    hud_run(gpu, [&](ID3D12GraphicsCommandList* list) {
        const std::array<D3D12_RESOURCE_BARRIER, 2> before{
            hud_transition(t.source.Get(), D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE),
            hud_transition(t.clean.Get(), D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_RENDER_TARGET)};
        list->ResourceBarrier(2, before.data());
        require(passes.record_removal(list, 0, 0, t.source.Get(), t.clean.Get(), DXGI_FORMAT_R8G8B8A8_UNORM_SRGB, 0,
                    {0, 0, scene.width, scene.height}, scene.eye, t.emission.Get(), t.classes.Get()),
            "hud: removal recorded");
        const std::array<D3D12_RESOURCE_BARRIER, 2> after{
            hud_transition(t.source.Get(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COMMON),
            hud_transition(t.clean.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_COMMON)};
        list->ResourceBarrier(2, after.data());
    });
}

void hud_record_readd(Gpu& gpu, xrfg::D3D12HudSymbologyPasses& passes, const HudScene& scene, HudTextures& t,
    const xrfg::HudRotation& rotation, bool alpha_valid, bool* helmet_rotated = nullptr) {
    hud_run(gpu, [&](ID3D12GraphicsCommandList* list) {
        const std::array<D3D12_RESOURCE_BARRIER, 2> before{
            hud_transition(t.clean.Get(), D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE),
            hud_transition(t.destination.Get(), D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_RENDER_TARGET)};
        list->ResourceBarrier(2, before.data());
        require(passes.record_readd(list, 0, 4, t.destination.Get(), DXGI_FORMAT_R8G8B8A8_UNORM_SRGB, 0,
                    {0, 0, scene.width, scene.height}, scene.eye, t.emission.Get(), t.classes.Get(), t.clean.Get(),
                    rotation, alpha_valid, helmet_rotated),
            "hud: re-add recorded");
        const std::array<D3D12_RESOURCE_BARRIER, 2> after{
            hud_transition(t.clean.Get(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COMMON),
            hud_transition(t.destination.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_COMMON)};
        list->ResourceBarrier(2, after.data());
    });
}

// A scene of `width` x `height` with one periphery view 1:1 over it (atlas the
// view's size, window (wx, wy, ww, wh)), the focus outside the window. Each
// window texel has class (x + y) % 4: 0 nothing, 1 collimated, 2 helmet,
// 3 (reserved: never touched) a symbol all the same. A symbol is colour c
// over the background C at coverage a: F = (1 - a) C + a c, E = F - C (signed),
// E.a = a. `background` gives C's bytes at (x, y).
struct HudSymbolModel {
    std::vector<float> coverage;               // per pixel, 0 none
    std::vector<std::array<float, 3>> colour;  // c, linear
    std::vector<std::uint8_t> pixel_class;
};

// DCS Control (0054): `class_of` (x, y) instead of (x + y) % 4 when given.
HudScene hud_symbol_scene(UINT width, UINT height, std::array<UINT, 4> window,
    const std::function<std::array<std::uint8_t, 3>(UINT, UINT)>& background, HudSymbolModel& model,
    const std::function<std::uint8_t(UINT, UINT)>& class_of = {}) {
    HudScene scene;
    scene.width = width;
    scene.height = height;
    scene.atlas_width = width;
    scene.atlas_height = height;
    scene.frame.assign(static_cast<std::size_t>(width) * height * 4U, 255);
    scene.emission.assign(static_cast<std::size_t>(width) * height * 8U, 0);
    scene.classes.assign(static_cast<std::size_t>(width) * height, 0);
    model.coverage.assign(static_cast<std::size_t>(width) * height, 0.0F);
    model.colour.assign(static_cast<std::size_t>(width) * height, {});
    model.pixel_class.assign(static_cast<std::size_t>(width) * height, 0);
    HudRandom random;
    for (UINT y = 0; y < height; ++y) {
        for (UINT x = 0; x < width; ++x) {
            const std::size_t at = static_cast<std::size_t>(y) * width + x;
            const auto c = background(x, y);
            std::array<float, 3> f{hud_decode(c[0]), hud_decode(c[1]), hud_decode(c[2])};
            const bool in = x >= window[0] && x < window[0] + window[2] && y >= window[1] && y < window[1] + window[3];
            const std::uint8_t klass =
                in ? (class_of ? class_of(x, y) : static_cast<std::uint8_t>((x + y) % 4U)) : 0U;
            if (klass != 0) {
                // A HUD symbol: bright, mostly green, partly covering.
                const float a = 0.3F + 0.7F * random.next();
                const std::array<float, 3> symbol{0.3F + 0.4F * random.next(), 0.6F + 0.4F * random.next(),
                    0.3F + 0.4F * random.next()};
                std::array<float, 4> e{};
                for (int ch = 0; ch < 3; ++ch) {
                    const float mixed = (1.0F - a) * f[ch] + a * symbol[ch];
                    e[ch] = mixed - f[ch];
                    f[ch] = mixed;
                }
                e[3] = a;
                for (int ch = 0; ch < 4; ++ch) {
                    const std::uint16_t half = hud_half(e[ch]);
                    std::memcpy(&scene.emission[at * 8U + ch * 2U], &half, 2);
                }
                model.coverage[at] = a;
                model.colour[at] = symbol;
            }
            scene.classes[at] = klass;
            model.pixel_class[at] = klass;
            for (int ch = 0; ch < 3; ++ch) {
                scene.frame[at * 4U + ch] = hud_encode(f[ch]);
            }
        }
    }
    xrfg::D3D12HudSymbologyView view{};
    view.present = true;
    view.out_width = width;
    view.out_height = height;
    view.window_x = window[0];
    view.window_y = window[1];
    view.window_width = window[2];
    view.window_height = window[3];
    view.x = window[0];
    view.y = window[1];
    scene.eye.periphery = view;
    scene.eye.focus_rect = {0.92F, 0.92F, 0.98F, 0.98F};
    return scene;
}

std::array<std::uint8_t, 3> hud_noise_background(UINT x, UINT y) {
    std::uint32_t h = x * 0x8da6b343U ^ y * 0xd8163841U;
    h ^= h >> 13;
    h *= 0x5bd1e995U;
    h ^= h >> 15;
    return {static_cast<std::uint8_t>(20 + (h & 0x7fU)), static_cast<std::uint8_t>(30 + ((h >> 8) & 0x7fU)),
        static_cast<std::uint8_t>(10 + ((h >> 16) & 0x7fU))};
}

int hud_max_difference(const std::vector<std::uint8_t>& a, const std::vector<std::uint8_t>& b,
    const std::function<bool(std::size_t)>& where = {}) {
    int worst = 0;
    for (std::size_t pixel = 0; pixel * 4U < a.size(); ++pixel) {
        if (where && !where(pixel)) {
            continue;
        }
        for (std::size_t ch = 0; ch < 3; ++ch) {
            worst = std::max(worst, std::abs(int(a[pixel * 4U + ch]) - int(b[pixel * 4U + ch])));
        }
    }
    return worst;
}

// Removal then re-add over the same background: the frame back within a
// code, with and without coverage alpha; class 3 and every pixel outside the
// symbology never touched; present = 0: nothing at all.
void test_hud_removal_readd(Gpu& gpu) {
    xrfg::D3D12HudSymbologyPasses passes;
    require_hresult(passes.initialize(gpu.device.Get(), 1), "hud passes initialize");
    constexpr UINT width = 64, height = 48;
    HudSymbolModel model;
    const HudScene scene = hud_symbol_scene(width, height, {8, 6, 40, 30}, hud_noise_background, model);
    HudTextures t = hud_textures(gpu, scene);
    hud_record_removal(gpu, passes, scene, t);
    const auto clean = hud_readback(gpu, t.clean.Get(), width * 4U);
    // The clean frame: the background under classes 1 and 2 (in linear, the
    // frame's own quantization), everything else the frame's bytes as they were.
    float worst_linear = 0.0F;
    for (UINT y = 0; y < height; ++y) {
        for (UINT x = 0; x < width; ++x) {
            const std::size_t at = static_cast<std::size_t>(y) * width + x;
            const std::uint8_t klass = model.pixel_class[at];
            if (klass == 1 || klass == 2) {
                const auto c = hud_noise_background(x, y);
                for (int ch = 0; ch < 3; ++ch) {
                    worst_linear = std::max(worst_linear, std::abs(hud_decode(clean[at * 4U + ch]) - hud_decode(c[ch])));
                }
            } else {
                require(std::memcmp(&clean[at * 4U], &scene.frame[at * 4U], 4) == 0,
                    "hud removal: a pixel without class 1 or 2 changed (class " + std::to_string(klass) + ")");
            }
        }
    }
    require(worst_linear < 0.006F, "hud removal: the background under the symbols (linear error " +
            std::to_string(worst_linear) + ")");
    // Re-add over the clean frame itself: the frame back.
    for (const bool alpha : {false, true}) {
        hud_upload(gpu, t.destination.Get(), clean, width * 4U);
        hud_record_readd(gpu, passes, scene, t, xrfg::HudRotation{}, alpha);
        const auto back = hud_readback(gpu, t.destination.Get(), width * 4U);
        const int worst = hud_max_difference(back, scene.frame);
        if (worst > 1) {
            int shown = 0;
            for (std::size_t pixel = 0; pixel < static_cast<std::size_t>(width) * height && shown < 8; ++pixel) {
                for (std::size_t ch = 0; ch < 3; ++ch) {
                    if (std::abs(int(back[pixel * 4U + ch]) - int(scene.frame[pixel * 4U + ch])) > 1) {
                        std::cout << "  pixel " << pixel % width << "," << pixel / width << " ch " << ch << " class "
                                  << int(model.pixel_class[pixel]) << ": out " << int(back[pixel * 4U + ch])
                                  << " frame " << int(scene.frame[pixel * 4U + ch]) << " clean "
                                  << int(clean[pixel * 4U + ch]) << "\n";
                        ++shown;
                        break;
                    }
                }
            }
        }
        std::cout << "hud symbology: removal then re-add (" << (alpha ? "coverage alpha" : "additive")
                  << "), worst " << worst << " code(s)\n";
        require(worst <= 1, "hud: removal then re-add does not give the frame back within a code");
    }
    // present = 0: the passes touch nothing.
    HudScene absent = scene;
    absent.eye.periphery.present = false;
    HudTextures u = hud_textures(gpu, absent);
    hud_record_removal(gpu, passes, absent, u);
    require(hud_readback(gpu, u.clean.Get(), width * 4U) == scene.frame, "hud: present = 0 changes the frame");
    hud_upload(gpu, u.destination.Get(), scene.frame, width * 4U);
    hud_record_readd(gpu, passes, absent, u, xrfg::HudRotation{}, false);
    require(hud_readback(gpu, u.destination.Get(), width * 4U) == scene.frame, "hud: present = 0 re-adds something");
    const xrfg::HudImageRect rect{0, 0, width, height};
    const D3D12_RECT none = xrfg::hud_pass_rect(absent.eye, rect);
    require(none.right <= none.left, "hud: present = 0 has no pass rect");
    std::cout << "hud symbology: classes 1 and 2 only, the rest and present = 0 untouched\n";
}

// Re-add over a background shifted by 4 px (the synthetic's world moved):
// with coverage alpha the true composite within 2 codes; the additive delta
// within 2 codes of B + D, off the truth by a * |C' - C| where the world
// differs.
void test_hud_shifted_background(Gpu& gpu) {
    xrfg::D3D12HudSymbologyPasses passes;
    require_hresult(passes.initialize(gpu.device.Get(), 1), "hud passes initialize");
    constexpr UINT width = 64, height = 48;
    HudSymbolModel model;
    const HudScene scene = hud_symbol_scene(width, height, {8, 6, 40, 30}, hud_noise_background, model);
    HudTextures t = hud_textures(gpu, scene);
    hud_record_removal(gpu, passes, scene, t);
    const auto clean = hud_readback(gpu, t.clean.Get(), width * 4U);
    std::vector<std::uint8_t> shifted(scene.frame.size(), 255);
    std::vector<std::uint8_t> truth(scene.frame.size(), 255);
    std::vector<std::uint8_t> additive_expected(scene.frame.size(), 255);
    for (UINT y = 0; y < height; ++y) {
        for (UINT x = 0; x < width; ++x) {
            const std::size_t at = static_cast<std::size_t>(y) * width + x;
            const auto moved = hud_noise_background(x + 4U, y);
            const auto here = hud_noise_background(x, y);
            const bool symbol = model.pixel_class[at] == 1 || model.pixel_class[at] == 2;
            const float a = symbol ? model.coverage[at] : 0.0F;
            for (int ch = 0; ch < 3; ++ch) {
                shifted[at * 4U + ch] = moved[ch];
                const float c_new = hud_decode(moved[ch]);
                const float symbol_colour = symbol ? model.colour[at][ch] : 0.0F;
                truth[at * 4U + ch] = hud_encode((1.0F - a) * c_new + a * symbol_colour);
                const float delta = symbol ? a * (symbol_colour - hud_decode(here[ch])) : 0.0F;
                additive_expected[at * 4U + ch] = hud_encode(c_new + delta);
            }
        }
    }
    int alpha_worst = 0, additive_worst = 0, additive_model = 0;
    for (const bool alpha : {false, true}) {
        hud_upload(gpu, t.destination.Get(), shifted, width * 4U);
        hud_record_readd(gpu, passes, scene, t, xrfg::HudRotation{}, alpha);
        const auto out = hud_readback(gpu, t.destination.Get(), width * 4U);
        if (alpha) {
            alpha_worst = hud_max_difference(out, truth);
        } else {
            additive_worst = hud_max_difference(out, truth);
            additive_model = hud_max_difference(out, additive_expected);
        }
    }
    std::cout << "hud symbology: re-add over a world shifted 4 px: coverage alpha worst " << alpha_worst
              << " code(s) from the true composite, additive worst " << additive_worst << " (" << additive_model
              << " from B + D)\n";
    require(alpha_worst <= 2, "hud: with coverage alpha the re-add is not the true composite within 2 codes");
    require(additive_model <= 2, "hud: the additive re-add is not B + D within 2 codes");
    require(additive_worst > alpha_worst, "hud: the additive re-add over a moved world should be the worse one");
    static_cast<void>(clean);
}

// The focus view's mapping and Quad Views' edge blend: the removal of a
// constant periphery delta and a constant focus delta from a constant frame,
// against focus_rect() / focus_weight() and the views' bilinear windows on
// the CPU, rectangular and round focus shapes.
void test_hud_focus_mapping(Gpu& gpu) {
    xrfg::D3D12HudSymbologyPasses passes;
    require_hresult(passes.initialize(gpu.device.Get(), 1), "hud passes initialize");
    constexpr UINT width = 96, height = 64;
    constexpr UINT focus_size = 64;
    const float eye_tan[4]{-1.0F, 1.0F, 0.75F, -0.75F};
    const float focus_tan[4]{-0.45F, 0.25F, 0.35F, -0.2F};
    float rect[4]{};
    require(csy::focus_rect(eye_tan, focus_tan, rect), "hud focus: focus_rect");
    const float frame_linear = 0.8F;
    const std::array<float, 3> periphery_e{0.1F, 0.05F, 0.02F};
    const std::array<float, 3> focus_e{0.3F, 0.2F, 0.1F};
    for (const auto& [smoothing, shape] : {std::pair{0.2F, 0.0F}, std::pair{0.1F, 2.0F}}) {
        HudScene scene;
        scene.width = width;
        scene.height = height;
        scene.atlas_width = width + focus_size;
        scene.atlas_height = std::max(height, focus_size);
        scene.frame.assign(static_cast<std::size_t>(width) * height * 4U, 255);
        for (std::size_t pixel = 0; pixel < static_cast<std::size_t>(width) * height; ++pixel) {
            scene.frame[pixel * 4U] = scene.frame[pixel * 4U + 1U] = scene.frame[pixel * 4U + 2U] =
                hud_encode(frame_linear);
        }
        scene.emission.assign(static_cast<std::size_t>(scene.atlas_width) * scene.atlas_height * 8U, 0);
        scene.classes.assign(static_cast<std::size_t>(scene.atlas_width) * scene.atlas_height, 0);
        for (UINT y = 0; y < scene.atlas_height; ++y) {
            for (UINT x = 0; x < scene.atlas_width; ++x) {
                const bool periphery = x < width && y < height;
                const bool focus = x >= width && y < focus_size;
                if (!periphery && !focus) {
                    continue;
                }
                const std::size_t at = static_cast<std::size_t>(y) * scene.atlas_width + x;
                const auto& e = periphery ? periphery_e : focus_e;
                for (int ch = 0; ch < 3; ++ch) {
                    const std::uint16_t half = hud_half(e[ch]);
                    std::memcpy(&scene.emission[at * 8U + ch * 2U], &half, 2);
                }
                scene.classes[at] = periphery ? 1U : 2U;
            }
        }
        scene.eye.periphery = {true, 0, 0, width, height, 0, 0, width, height, 0};
        scene.eye.focus = {true, width, 0, focus_size, focus_size, 0, 0, focus_size, focus_size, 0};
        scene.eye.focus_rect = {rect[0], rect[1], rect[2], rect[3]};
        scene.eye.focus_smoothing = smoothing;
        scene.eye.focus_shape = shape;
        HudTextures t = hud_textures(gpu, scene);
        hud_record_removal(gpu, passes, scene, t);
        const auto clean = hud_readback(gpu, t.clean.Get(), width * 4U);
        csy::QvSettings qv{};
        qv.smoothenFocusViewEdges = smoothing;
        qv.focusViewShape = shape;
        // The focus view's bilinear read, texels outside its window 0.
        const auto focus_coverage = [&](float fu, float fv) {
            const float px = fu * focus_size - 0.5F, py = fv * focus_size - 0.5F;
            const float bx = std::floor(px), by = std::floor(py);
            float sum = 0.0F;
            for (int j = 0; j < 2; ++j) {
                for (int i = 0; i < 2; ++i) {
                    const float qx = bx + static_cast<float>(i), qy = by + static_cast<float>(j);
                    if (qx < 0.0F || qy < 0.0F || qx >= static_cast<float>(focus_size) ||
                        qy >= static_cast<float>(focus_size)) {
                        continue;
                    }
                    sum += (i != 0 ? px - bx : 1.0F - (px - bx)) * (j != 0 ? py - by : 1.0F - (py - by));
                }
            }
            return sum;
        };
        int worst = 0;
        std::size_t blended = 0;
        for (UINT y = 0; y < height; ++y) {
            for (UINT x = 0; x < width; ++x) {
                const float u = (static_cast<float>(x) + 0.5F) / width, v = (static_cast<float>(y) + 0.5F) / height;
                const float fu = (u - rect[0]) / (rect[2] - rect[0]), fv = (v - rect[1]) / (rect[3] - rect[1]);
                const float a = csy::focus_weight(qv, fu, fv);
                const float inside = a > 0.0F ? focus_coverage(fu, fv) : 0.0F;
                blended += a > 0.0F && a < 1.0F ? 1U : 0U;
                for (int ch = 0; ch < 3; ++ch) {
                    const float d = a * inside * focus_e[ch] + (1.0F - a) * periphery_e[ch];
                    const std::uint8_t expected = hud_encode(hud_decode(hud_encode(frame_linear)) - d);
                    worst = std::max(worst,
                        std::abs(int(clean[(static_cast<std::size_t>(y) * width + x) * 4U + ch]) - int(expected)));
                }
            }
        }
        std::cout << "hud symbology: focus mapping (smoothing " << smoothing << ", shape " << shape
                  << "): worst " << worst << " code(s) against focus_rect() / focus_weight(), " << blended
                  << " pixels in the edge blend\n";
        require(blended > 0, "hud focus: the edge blend is not exercised");
        require(worst <= 1, "hud focus: the composed delta is not Quad Views' composition");
    }
}

// The collimated symbology carried by the head rotation at infinity: a yaw of
// 20 deg/s over a 30 fps frame (0.667 deg) moves a class 1 dot by
// f * tan(0.667 deg) (2.98 px at 256 px per unit of tangent) and leaves a
// class 2 dot where it was.
void test_hud_collimated_rotation(Gpu& gpu) {
    xrfg::D3D12HudSymbologyPasses passes;
    require_hresult(passes.initialize(gpu.device.Get(), 1), "hud passes initialize");
    constexpr UINT width = 512, height = 256;
    HudScene scene;
    scene.width = width;
    scene.height = height;
    scene.atlas_width = width;
    scene.atlas_height = height;
    scene.frame.assign(static_cast<std::size_t>(width) * height * 4U, 0);
    for (std::size_t pixel = 0; pixel < static_cast<std::size_t>(width) * height; ++pixel) {
        scene.frame[pixel * 4U + 3U] = 255;
    }
    scene.emission.assign(static_cast<std::size_t>(width) * height * 8U, 0);
    scene.classes.assign(static_cast<std::size_t>(width) * height, 0);
    const auto dot = [&](UINT cx, UINT cy, std::uint8_t klass) {
        for (UINT y = cy - 2; y <= cy + 2; ++y) {
            for (UINT x = cx - 2; x <= cx + 2; ++x) {
                const std::size_t at = static_cast<std::size_t>(y) * width + x;
                const std::uint16_t half = hud_half(0.5F);
                std::memcpy(&scene.emission[at * 8U + 2U], &half, 2);
                scene.classes[at] = klass;
            }
        }
    };
    dot(256, 128, 1);
    dot(160, 128, 2);
    scene.eye.periphery = {true, 0, 0, width, height, 0, 0, width, height, 0};
    scene.eye.focus_rect = {0.95F, 0.95F, 0.99F, 0.99F};
    HudTextures t = hud_textures(gpu, scene);
    const float pi = 3.14159265358979F;
    const float yaw = 20.0F * pi / 180.0F / 30.0F;
    xrfg::HudRotation rotation{};
    rotation.enabled = true;
    // The synthetic's camera yawed by +yaw (to the left) from the frame's:
    // target to source is that yaw itself.
    rotation.target_to_source = {0.0F, std::sin(yaw * 0.5F), 0.0F, std::cos(yaw * 0.5F)};
    rotation.target_tangents = {-1.0F, 1.0F, 0.5F, -0.5F};
    rotation.source_tangents = rotation.target_tangents;
    hud_upload(gpu, t.destination.Get(), scene.frame, width * 4U);
    hud_record_readd(gpu, passes, scene, t, rotation, false);
    const auto out = hud_readback(gpu, t.destination.Get(), width * 4U);
    // Each dot's centroid (green, linear), left and right of x = 208.
    const auto centroid = [&](bool right) {
        double sum = 0.0, weighted = 0.0;
        for (UINT y = 110; y < 146; ++y) {
            for (UINT x = right ? 208U : 130U; x < (right ? 300U : 208U); ++x) {
                const double value = hud_decode(out[(static_cast<std::size_t>(y) * width + x) * 4U + 1U]);
                sum += value;
                weighted += value * (static_cast<double>(x) + 0.5);
            }
        }
        return sum > 0.0 ? weighted / sum : -1.0;
    };
    const double collimated = centroid(true);
    const double helmet = centroid(false);
    // Expected: where the CPU mapping takes the dot's centre (x 256.5).
    double expected = -1.0;
    for (double x = 240.0; x < 280.0; x += 0.001) {
        float su = 0.0F, sv = 0.0F;
        require(xrfg::hud_rotate_uv(rotation, static_cast<float>(x / width), 0.5F, su, sv), "hud rotate");
        if (su * width >= 256.5F) {
            expected = x;
            break;
        }
    }
    const double analytic = 256.5 + 256.0 * std::tan(static_cast<double>(yaw));
    std::cout << "hud symbology: 20 deg/s yaw over 1/30 s: collimated dot at " << collimated << " (expected "
              << expected << ", f tan = " << analytic << "), helmet dot at " << helmet << " (160.5)\n";
    require(std::abs(collimated - expected) < 0.25, "hud: the collimated dot is not where the rotation takes it");
    require(std::abs(expected - analytic) < 0.05, "hud: the rotation's shift is not f * tan(yaw)");
    require(std::abs(helmet - 160.5) < 0.05, "hud: the helmet dot moved");
}

// The cockpit mask's resample (cockpit_mask.hlsl, the synthesizer's) on a
// mask with one 128 texel (overlay symbology, mask v1.1): masked one texel
// around it (R94: the footprints are floor-partitioned, so a pixel-centre
// reader needs the dilation), the band 0.5 two more, nothing beyond.
void test_hud_mask_overlay_dilation(Gpu& gpu) {
    constexpr UINT mask_size = 16, target_size = 64;
    std::vector<std::uint8_t> mask(static_cast<std::size_t>(mask_size) * mask_size, 0);
    mask[8U * mask_size + 8U] = 128;
    ComPtr<ID3D12Resource> source = hud_texture(gpu, mask_size, mask_size, DXGI_FORMAT_R8_UNORM);
    hud_upload(gpu, source.Get(), mask, mask_size);
    ComPtr<ID3D12Resource> target = hud_texture(gpu, target_size, target_size, DXGI_FORMAT_R8G8_UNORM, 1,
        D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
    // A root signature with what the resample reads: t0-t1, u0, b0, s0.
    D3D12_DESCRIPTOR_RANGE ranges[2]{};
    ranges[0].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
    ranges[0].NumDescriptors = 2;
    ranges[1].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_UAV;
    ranges[1].NumDescriptors = 1;
    ranges[1].OffsetInDescriptorsFromTableStart = 2;
    D3D12_ROOT_PARAMETER parameters[2]{};
    parameters[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    parameters[0].DescriptorTable.NumDescriptorRanges = 2;
    parameters[0].DescriptorTable.pDescriptorRanges = ranges;
    parameters[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    parameters[1].Constants.Num32BitValues = 48;
    D3D12_STATIC_SAMPLER_DESC sampler{};
    sampler.Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR;
    sampler.AddressU = sampler.AddressV = sampler.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    sampler.MaxLOD = D3D12_FLOAT32_MAX;
    D3D12_ROOT_SIGNATURE_DESC description{};
    description.NumParameters = 2;
    description.pParameters = parameters;
    description.NumStaticSamplers = 1;
    description.pStaticSamplers = &sampler;
    ComPtr<ID3DBlob> blob, errors;
    require_hresult(D3D12SerializeRootSignature(&description, D3D_ROOT_SIGNATURE_VERSION_1, blob.GetAddressOf(),
                        errors.GetAddressOf()),
        "mask resample: root signature");
    ComPtr<ID3D12RootSignature> root;
    require_hresult(gpu.device->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(),
                        IID_PPV_ARGS(root.GetAddressOf())),
        "mask resample: CreateRootSignature");
    D3D12_COMPUTE_PIPELINE_STATE_DESC pipeline_description{};
    pipeline_description.pRootSignature = root.Get();
    pipeline_description.CS = {g_xrfg_cockpit_mask_resample_shader, sizeof(g_xrfg_cockpit_mask_resample_shader)};
    ComPtr<ID3D12PipelineState> pipeline;
    require_hresult(gpu.device->CreateComputePipelineState(&pipeline_description, IID_PPV_ARGS(pipeline.GetAddressOf())),
        "mask resample: pipeline");
    D3D12_DESCRIPTOR_HEAP_DESC heap_description{};
    heap_description.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
    heap_description.NumDescriptors = 3;
    heap_description.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
    ComPtr<ID3D12DescriptorHeap> heap;
    require_hresult(gpu.device->CreateDescriptorHeap(&heap_description, IID_PPV_ARGS(heap.GetAddressOf())),
        "mask resample: heap");
    const UINT increment = gpu.device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    D3D12_CPU_DESCRIPTOR_HANDLE cpu = heap->GetCPUDescriptorHandleForHeapStart();
    D3D12_SHADER_RESOURCE_VIEW_DESC view{};
    view.Format = DXGI_FORMAT_R8_UNORM;
    view.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    view.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    view.Texture2D.MipLevels = 1;
    gpu.device->CreateShaderResourceView(source.Get(), &view, cpu);
    cpu.ptr += increment;
    gpu.device->CreateShaderResourceView(source.Get(), &view, cpu);
    cpu.ptr += increment;
    D3D12_UNORDERED_ACCESS_VIEW_DESC uav{};
    uav.Format = DXGI_FORMAT_R8G8_UNORM;
    uav.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2DARRAY;
    uav.Texture2DArray.ArraySize = 1;
    gpu.device->CreateUnorderedAccessView(target.Get(), nullptr, &uav, cpu);
    // cockpit_mask.hlsl's CockpitMaskParameters: the current frame's mask
    // alone (Flags bit 1), one cell per target pixel, the mask's rect and the
    // target view the same field of view.
    std::array<std::uint32_t, 48> constants{};
    constants[0] = target_size;
    constants[1] = target_size;
    constants[2] = 1;
    constants[5] = 2;
    const float target_rect[4]{0.0F, 0.0F, static_cast<float>(target_size), static_cast<float>(target_size)};
    const float tangents[4]{-1.0F, 1.0F, 1.0F, -1.0F};
    const float quaternion[4]{0.0F, 0.0F, 0.0F, 1.0F};
    const float mask_rect[4]{0.0F, 0.0F, static_cast<float>(mask_size), static_cast<float>(mask_size)};
    std::memcpy(&constants[8], target_rect, 16);
    std::memcpy(&constants[12], tangents, 16);
    std::memcpy(&constants[16], quaternion, 16);
    std::memcpy(&constants[20], mask_rect, 16);
    std::memcpy(&constants[24], tangents, 16);
    hud_run(gpu, [&](ID3D12GraphicsCommandList* list) {
        const auto to_uav =
            hud_transition(target.Get(), D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        list->ResourceBarrier(1, &to_uav);
        ID3D12DescriptorHeap* heaps[] = {heap.Get()};
        list->SetDescriptorHeaps(1, heaps);
        list->SetComputeRootSignature(root.Get());
        list->SetPipelineState(pipeline.Get());
        list->SetComputeRootDescriptorTable(0, heap->GetGPUDescriptorHandleForHeapStart());
        list->SetComputeRoot32BitConstants(1, 48, constants.data(), 0);
        list->Dispatch(target_size / 8U, target_size / 8U, 1);
        const auto back =
            hud_transition(target.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COMMON);
        list->ResourceBarrier(1, &back);
    });
    const auto result = gpu.readback_rows(target.Get(), target_size * 2U, target_size);
    // The 128 texel is pixels 32-35 (4 per texel); one texel around: 28-39.
    int wrong = 0;
    for (UINT y = 0; y < target_size; ++y) {
        for (UINT x = 0; x < target_size; ++x) {
            const std::uint8_t masked = result[(static_cast<std::size_t>(y) * target_size + x) * 2U];
            const bool core = x >= 28 && x < 40 && y >= 28 && y < 40;
            const bool band = x >= 20 && x < 48 && y >= 20 && y < 48;
            const std::uint8_t expected = core ? 255U : (band ? 128U : 0U);
            wrong += std::abs(int(masked) - int(expected)) > 1 ? 1 : 0;
        }
    }
    std::cout << "hud symbology: a 128 mask texel is masked one texel around (pixels 28-39), "
              << wrong << " pixel(s) otherwise\n";
    require(wrong == 0, "hud: the cockpit mask's 128 texel is not dilated by exactly one texel");
}

// The synthesis: a pair of real frames with the same HUD symbol drawn over a
// world, composed with [ofxr] hud_symbology off and on (FidelityFX on WARP).
struct HudSynthesisResult {
    std::vector<std::uint8_t> synthetic;
    std::vector<std::uint8_t> current;
    std::vector<std::uint8_t> extra; // DCS Control (0274): 3X's second synthetic
};

constexpr UINT kHudSynthWidth = 128;
constexpr UINT kHudSynthHeight = 96;

std::array<xrfg::D3D12ReprojectionView, 2> hud_synthesis_views() {
    std::array<xrfg::D3D12ReprojectionView, 2> views{};
    for (UINT eye = 0; eye < 2; ++eye) {
        views[eye].pose.orientation.w = 1.0F;
        views[eye].pose.position.x = eye == 0 ? -0.032F : 0.032F;
        views[eye].fov = {-0.7F, 0.7F, 0.55F, -0.55F};
        views[eye].array_slice = eye;
    }
    return views;
}

// A frame's symbology: per eye the periphery 1:1 over the eye image, its
// window (32, 24, 64, 48) holding `scene`'s delta; `present` false: none.
std::shared_ptr<xrfg::D3D12CockpitMaskFrame> hud_synthesis_frame(Gpu& gpu, const HudScene& scene, bool present,
    std::uint64_t seq, bool alpha_valid = false) {
    auto frame = std::make_shared<xrfg::D3D12CockpitMaskFrame>();
    require_hresult(gpu.device->CreateFence(1, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(frame->ready_fence.GetAddressOf())),
        "hud synthesis: fence");
    frame->ready_value = 1;
    frame->mask_seq = seq;
    frame->counters = std::make_shared<xrfg::CockpitMaskPairCounters>();
    // The atlas: both eyes' views side by side, each its eye's size.
    std::vector<std::uint8_t> emission(static_cast<std::size_t>(kHudSynthWidth) * 2U * kHudSynthHeight * 8U, 0);
    std::vector<std::uint8_t> classes(static_cast<std::size_t>(kHudSynthWidth) * 2U * kHudSynthHeight, 0);
    for (UINT eye = 0; eye < 2; ++eye) {
        for (UINT y = 0; y < kHudSynthHeight; ++y) {
            for (UINT x = 0; x < kHudSynthWidth; ++x) {
                const std::size_t from = static_cast<std::size_t>(y) * kHudSynthWidth + x;
                const std::size_t to = static_cast<std::size_t>(y) * kHudSynthWidth * 2U + eye * kHudSynthWidth + x;
                std::memcpy(&emission[to * 8U], &scene.emission[from * 8U], 8);
                classes[to] = scene.classes[from];
            }
        }
    }
    frame->hud_texture = hud_texture(gpu, kHudSynthWidth * 2U, kHudSynthHeight, DXGI_FORMAT_R16G16B16A16_FLOAT);
    frame->hud_class_texture = hud_texture(gpu, kHudSynthWidth * 2U, kHudSynthHeight, DXGI_FORMAT_R8_UINT);
    hud_upload(gpu, frame->hud_texture.Get(), emission, kHudSynthWidth * 2U * 8U);
    hud_upload(gpu, frame->hud_class_texture.Get(), classes, kHudSynthWidth * 2U);
    frame->hud = true;
    frame->hud_symbology.alpha_valid = alpha_valid;
    for (UINT eye = 0; eye < 2; ++eye) {
        xrfg::D3D12HudSymbologyView& view = frame->hud_symbology.views[eye];
        view.present = present;
        view.x = eye * kHudSynthWidth + 32U;
        view.y = 24;
        view.out_width = kHudSynthWidth;
        view.out_height = kHudSynthHeight;
        view.window_x = 32;
        view.window_y = 24;
        view.window_width = 64;
        view.window_height = 48;
        frame->hud_symbology.eyes[eye].layout = true;
        frame->hud_symbology.eyes[eye].focus_rect = {0.9F, 0.9F, 0.95F, 0.95F};
    }
    return frame;
}

HudSynthesisResult hud_synthesize(Gpu& gpu, const std::vector<std::uint8_t>& a, const std::vector<std::uint8_t>& b,
    bool key, const std::array<std::shared_ptr<xrfg::D3D12CockpitMaskFrame>, 2>& frames, bool triple = false,
    const xrfg::D3D12HudDisplayPoses* display_poses = nullptr) { // DCS Control (0230)
    const DXGI_FORMAT format = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
    const auto image = [&] {
        return hud_texture(gpu, kHudSynthWidth, kHudSynthHeight, format, 2, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET,
            D3D12_HEAP_FLAG_NONE, D3D12_RESOURCE_STATE_RENDER_TARGET);
    };
    std::array<ComPtr<ID3D12Resource>, 2> sources{image(), image()};
    auto current = image();
    auto synthetic = image();
    auto extra = image(); // 3X: the second synthetic
    hud_upload(gpu, sources[0].Get(), a, kHudSynthWidth * 4U, D3D12_RESOURCE_STATE_RENDER_TARGET);
    hud_upload(gpu, sources[1].Get(), b, kHudSynthWidth * 4U, D3D12_RESOURCE_STATE_RENDER_TARGET);
    std::array<ID3D12Resource*, 2> input{sources[0].Get(), sources[1].Get()};
    std::array<ID3D12Resource*, 1> current_out{current.Get()};
    std::array<ID3D12Resource*, 2> synthetic_out{synthetic.Get(), extra.Get()};
    auto history = std::make_shared<xrfg::D3D12SwapchainHistory>();
    require_hresult(history->initialize(gpu.device.Get(), gpu.queue.Get(), input, D3D12_RESOURCE_STATE_RENDER_TARGET),
        "hud synthesis: history");
    xrfg::D3D12NvidiaOpticalFlowOptions options{};
    options.cockpit_mask = true;
    options.hud_symbology = key;
    xrfg::D3D12FrameSynthesizer synth;
    require_hresult(synth.initialize(gpu.device.Get(), gpu.queue.Get(), history, current_out, synthetic_out, format,
                        D3D12_RESOURCE_STATE_RENDER_TARGET, xrfg::D3D12OpticalFlowBackend::fidelity_fx, options),
        "hud synthesis: initialize");
    const auto views = hud_synthesis_views();
    xrfg::D3D12HistoryCaptureTicket ca{}, cb{};
    xrfg::D3D12FrameSynthesisTicket output{};
    require_hresult(history->capture(0, &ca), "hud synthesis: capture A");
    require_hresult(history->commit(ca), "hud synthesis: commit A");
    synth.set_cockpit_mask(frames[0]);
    require_hresult(synth.submit_prime(ca, views, 0, &output), "hud synthesis: prime");
    hud_run(gpu, [](ID3D12GraphicsCommandList*) {}); // the prime done (wait_for_idle would retire it)
    require_hresult(history->capture(1, &cb), "hud synthesis: capture B");
    require_hresult(history->commit(cb), "hud synthesis: commit B");
    synth.set_cockpit_mask(frames[1]);
    // 3X: the two synthetics at 1/3 and 2/3 (the older frame's symbology,
    // then the newer one's).
    const std::optional<xrfg::D3D12ExtraSynthetic> extra_synthetic =
        triple ? std::optional<xrfg::D3D12ExtraSynthetic>(xrfg::D3D12ExtraSynthetic{1, 2.0F / 3.0F}) : std::nullopt;
    if (display_poses != nullptr) { // DCS Control (0230)
        synth.set_hud_display_poses(*display_poses);
    }
    require_hresult(synth.submit_pair(cb, views, views, 0, 0, &output, std::nullopt, {}, false,
                        triple ? 1.0F / 3.0F : 0.5F, extra_synthetic),
        "hud synthesis: pair");
    require_hresult(synth.wait_for_idle(), "hud synthesis: idle");
    HudSynthesisResult result;
    result.synthetic = hud_readback(gpu, synthetic.Get(), kHudSynthWidth * 4U, D3D12_RESOURCE_STATE_RENDER_TARGET);
    result.current = hud_readback(gpu, current.Get(), kHudSynthWidth * 4U, D3D12_RESOURCE_STATE_RENDER_TARGET);
    if (triple) {
        result.extra = hud_readback(gpu, extra.Get(), kHudSynthWidth * 4U, D3D12_RESOURCE_STATE_RENDER_TARGET);
    }
    return result;
}

void test_hud_synthesis(Gpu& gpu) {
    // The HUD symbol: a bright green cross (class 1) over the window.
    const auto scene_at = [](int world_shift, HudSymbolModel& model) {
        HudScene scene;
        scene.width = kHudSynthWidth;
        scene.height = kHudSynthHeight;
        scene.atlas_width = kHudSynthWidth;
        scene.atlas_height = kHudSynthHeight;
        scene.frame.assign(static_cast<std::size_t>(kHudSynthWidth) * kHudSynthHeight * 4U, 255);
        scene.emission.assign(static_cast<std::size_t>(kHudSynthWidth) * kHudSynthHeight * 8U, 0);
        scene.classes.assign(static_cast<std::size_t>(kHudSynthWidth) * kHudSynthHeight, 0);
        model.coverage.assign(static_cast<std::size_t>(kHudSynthWidth) * kHudSynthHeight, 0.0F);
        for (UINT y = 0; y < kHudSynthHeight; ++y) {
            for (UINT x = 0; x < kHudSynthWidth; ++x) {
                const std::size_t at = static_cast<std::size_t>(y) * kHudSynthWidth + x;
                // A smooth world texture (the flow can follow it), moved by
                // world_shift.
                const double wx = static_cast<double>(x) - world_shift;
                std::array<float, 3> f{};
                for (int ch = 0; ch < 3; ++ch) {
                    const double value = 0.5 + 0.35 * std::sin(wx * 0.21 + ch) * std::cos(y * 0.17 + 0.5 * ch);
                    f[ch] = hud_decode(static_cast<std::uint8_t>(std::clamp(value * 255.0, 0.0, 255.0)));
                }
                const bool symbol = ((x >= 60 && x < 64) && y >= 30 && y < 66) || ((y >= 46 && y < 50) && x >= 44 && x < 84);
                if (symbol) {
                    std::array<float, 4> e{};
                    const std::array<float, 3> green{0.1F, 0.9F, 0.15F};
                    for (int ch = 0; ch < 3; ++ch) {
                        const float mixed = 0.15F * f[ch] + 0.85F * green[ch];
                        e[ch] = mixed - f[ch];
                        f[ch] = mixed;
                    }
                    e[3] = 0.85F;
                    for (int ch = 0; ch < 4; ++ch) {
                        const std::uint16_t half = hud_half(e[ch]);
                        std::memcpy(&scene.emission[at * 8U + ch * 2U], &half, 2);
                    }
                    scene.classes[at] = 1;
                    model.coverage[at] = 0.85F;
                }
                for (int ch = 0; ch < 3; ++ch) {
                    scene.frame[at * 4U + ch] = hud_encode(f[ch]);
                }
            }
        }
        return scene;
    };
    const auto stereo = [](const std::vector<std::uint8_t>& eye) {
        std::vector<std::uint8_t> both(eye);
        both.insert(both.end(), eye.begin(), eye.end());
        return both;
    };
    HudSymbolModel model;
    const HudScene still = scene_at(0, model);
    const auto frame_a = stereo(still.frame);
    // present = 0, and frames without symbology: bit-identical to the key off.
    const auto off = hud_synthesize(gpu, frame_a, frame_a, false,
        {hud_synthesis_frame(gpu, still, true, 1), hud_synthesis_frame(gpu, still, true, 2)});
    const auto absent = hud_synthesize(gpu, frame_a, frame_a, true,
        {hud_synthesis_frame(gpu, still, false, 1), hud_synthesis_frame(gpu, still, false, 2)});
    require(absent.synthetic == off.synthetic && absent.current == off.current,
        "hud synthesis: present = 0 is not bit-identical to the key off");
    const auto none = hud_synthesize(gpu, frame_a, frame_a, true, {nullptr, nullptr});
    require(none.synthetic == off.synthetic, "hud synthesis: no frames is not bit-identical to the key off");
    // One frame with symbology, the other without: left as before.
    const auto one = hud_synthesize(gpu, frame_a, frame_a, true,
        {hud_synthesis_frame(gpu, still, false, 1), hud_synthesis_frame(gpu, still, true, 2)});
    require(one.synthetic == off.synthetic, "hud synthesis: a pair with one frame's symbology is not left as before");
    // A still world and a still HUD: the synthetic is the frame within 2
    // codes, and the real frame's copy is the frame itself.
    const std::array<std::shared_ptr<xrfg::D3D12CockpitMaskFrame>, 2> still_frames{
        hud_synthesis_frame(gpu, still, true, 1), hud_synthesis_frame(gpu, still, true, 2)};
    const auto on = hud_synthesize(gpu, frame_a, frame_a, true, still_frames);
    require(on.current == frame_a, "hud synthesis: the real frame's copy changed");
    xrfg::D3D12HudDisplayPoses no_helmet{};
    no_helmet.mode = 5;
    const auto hud_only = hud_synthesize(gpu, frame_a, frame_a, true,
        {hud_synthesis_frame(gpu, still, true, 1), hud_synthesis_frame(gpu, still, true, 2)}, false, &no_helmet);
    require(hud_only.synthetic == on.synthetic && hud_only.current == on.current, "mode 5 changed class 1");
    const auto& counters = *still_frames[1]->counters;
    require(counters.hud_views.load() == 2 && counters.hud_from_current.load() == 2 &&
            counters.hud_from_previous.load() == 0 && counters.hud_fallback_views.load() == 0,
        "hud synthesis: both views cleaned and given the current frame's symbology (k/N = 0.5)");
    // 3X: 1/3 the older frame's, 2/3 the newer one's.
    const std::array<std::shared_ptr<xrfg::D3D12CockpitMaskFrame>, 2> triple_frames{
        hud_synthesis_frame(gpu, still, true, 1), hud_synthesis_frame(gpu, still, true, 2)};
    const auto triple = hud_synthesize(gpu, frame_a, frame_a, true, triple_frames, true);
    const auto& triple_counters = *triple_frames[1]->counters;
    require(triple_counters.hud_from_previous.load() == 2 && triple_counters.hud_from_current.load() == 2 &&
            hud_max_difference(triple.synthetic, frame_a) <= 2,
        "hud synthesis: 3X takes the older frame's symbology at 1/3, the newer one's at 2/3");
    const int still_worst = hud_max_difference(on.synthetic, frame_a);
    std::cout << "hud synthesis: still world and HUD, synthetic worst " << still_worst << " code(s) from the frame (off: "
              << hud_max_difference(off.synthetic, frame_a) << ")\n";
    require(still_worst <= 2, "hud synthesis: removal, composition and re-add do not give a still frame back");
    // The world moves 8 px between the frames, the HUD stays: the symbol in
    // the synthetic against the true middle frame (world moved 4 px, HUD).
    HudSymbolModel moved_model;
    const HudScene moved = scene_at(8, moved_model);
    HudSymbolModel middle_model;
    const HudScene middle = scene_at(4, middle_model);
    const auto frame_b = stereo(moved.frame);
    const auto truth = stereo(middle.frame);
    const auto symbol_pixels = [&](std::size_t pixel) {
        return model.coverage[pixel % (static_cast<std::size_t>(kHudSynthWidth) * kHudSynthHeight)] > 0.0F;
    };
    const auto moving_off = hud_synthesize(gpu, frame_a, frame_b, false,
        {hud_synthesis_frame(gpu, still, true, 1), hud_synthesis_frame(gpu, moved, true, 2)});
    const auto moving_on = hud_synthesize(gpu, frame_a, frame_b, true,
        {hud_synthesis_frame(gpu, still, true, 1), hud_synthesis_frame(gpu, moved, true, 2)});
    require(moving_on.current == frame_b, "hud synthesis: the real frame's copy changed (moving world)");
    const auto moving_alpha = hud_synthesize(gpu, frame_a, frame_b, true,
        {hud_synthesis_frame(gpu, still, true, 1, true), hud_synthesis_frame(gpu, moved, true, 2, true)});
    const auto symbol_error = [&](const std::vector<std::uint8_t>& image) {
        double error = 0.0;
        std::size_t count = 0;
        for (std::size_t pixel = 0; pixel * 4U < truth.size(); ++pixel) {
            if (!symbol_pixels(pixel)) {
                continue;
            }
            for (std::size_t ch = 0; ch < 3; ++ch) {
                error += std::abs(int(image[pixel * 4U + ch]) - int(truth[pixel * 4U + ch]));
            }
            count += 3;
        }
        return error / static_cast<double>(std::max<std::size_t>(count, 1));
    };
    // Measured, not judged: FidelityFX on WARP follows little of this world
    // (without the key the two frames' identical symbol is then averaged in
    // place), and v1's additive delta (no coverage) carries the change of the
    // world under a nearly opaque symbol (R89 1.5: small at night, tens of
    // codes over a bright, busy world); coverage alpha (a later revision)
    // removes it. The live run judges.
    std::cout << "hud synthesis: world moving 8 px under a still HUD: symbol pixels' mean error "
              << symbol_error(moving_on.synthetic) << " with the key (additive), "
              << symbol_error(moving_alpha.synthetic) << " with coverage alpha, " << symbol_error(moving_off.synthetic)
              << " without\n";
}

// DCS Control (0053): `[diagnostics] hud_capture=N`, the developer's HUD
// captures. A fake symbology block with only a header (bogus texture
// handles), a run of pairs through the synthesizer, the files read back.

// A symbology block with a header alone: views 0 and 1 (the peripheries)
// present with the window (32, 24, 64, 48) of a 128 x 96 output, a focus
// layout, one slot for `display_time`; texture handles that open nothing.
class HudHeaderOnlyBlock final {
public:
    HudHeaderOnlyBlock(const std::wstring& name, std::int64_t display_time) {
        mapping_ = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, 4096, name.c_str());
        require(mapping_ != nullptr, "hud capture block: CreateFileMappingW");
        block_ = static_cast<csy::Header*>(MapViewOfFile(mapping_, FILE_MAP_ALL_ACCESS, 0, 0, 4096));
        require(block_ != nullptr, "hud capture block: MapViewOfFile");
        csy::Header header{};
        header.magic = csy::block_magic;
        header.version = csy::block_version;
        header.structSize = sizeof(csy::Header);
        header.flags = csy::header_flags::active | csy::header_flags::fence | csy::header_flags::idle;
        header.generation = 7;
        header.slotCount = csy::slot_count;
        header.format = csy::format_rgba16f;
        header.atlasW = 256;
        header.atlasH = 128;
        header.ownerPid = GetCurrentProcessId();
        for (int index = 0; index < csy::slot_count; ++index) {
            header.textureHandle[index] = 0xDEAD0000U + static_cast<std::uint64_t>(index);
            header.classTextureHandle[index] = 0xBEEF0000U + static_cast<std::uint64_t>(index);
        }
        csy::EmissionSlot& slot = header.slot[1];
        slot.seq = 41;
        slot.displayTime = display_time;
        slot.flags = csy::slot_flags::valid | csy::slot_flags::display_time;
        slot.viewMask = 15U;
        for (int view = 0; view < 2; ++view) {
            csy::EmissionView& entry = slot.view[view];
            entry.flags = csy::view_flags::valid | csy::view_flags::present;
            entry.x = static_cast<std::uint32_t>(view) * 128U;
            entry.capW = 128;
            entry.capH = 96;
            entry.outW = 128;
            entry.outH = 96;
            entry.winX = 32;
            entry.winY = 24;
            entry.winW = 64;
            entry.winH = 48;
        }
        for (int eye = 0; eye < csy::eye_count; ++eye) {
            const float eye_tan[4]{-1.0F, 1.0F, 0.8F, -0.8F};
            const float focus_tan[4]{-0.4F, 0.3F, 0.25F, -0.35F};
            std::memcpy(slot.focus.eye[eye].eyeFovTan, eye_tan, sizeof(eye_tan));
            std::memcpy(slot.focus.eye[eye].focusFovTan, focus_tan, sizeof(focus_tan));
        }
        slot.focus.flags = csy::layout_flags::layout_valid;
        header.newestSeq = slot.seq;
        header.newestSlot = 1;
        csy::seqlock_write(block_, header);
    }
    ~HudHeaderOnlyBlock() {
        UnmapViewOfFile(block_);
        CloseHandle(mapping_);
    }
    HudHeaderOnlyBlock(const HudHeaderOnlyBlock&) = delete;
    HudHeaderOnlyBlock& operator=(const HudHeaderOnlyBlock&) = delete;
    std::uint64_t reader_heartbeat() const {
        return csy::reader_heartbeat_of(block_).load(std::memory_order_acquire);
    }

private:
    HANDLE mapping_{};
    csy::Header* block_{};
};

std::string hud_capture_read_text(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
}

// The capture files of a run: name -> size.
std::map<std::string, std::uintmax_t> hud_capture_files(const std::filesystem::path& directory) {
    std::map<std::string, std::uintmax_t> files;
    if (std::filesystem::exists(directory)) {
        for (const auto& entry : std::filesystem::directory_iterator(directory)) {
            const std::string name = entry.path().filename().string();
            if (name.rfind("hud-", 0) == 0) {
                files[name] = entry.file_size();
            }
        }
    }
    return files;
}

// `pairs` pairs of one still stereo frame through the FidelityFX synthesis,
// each frame with a mask frame (display time 5000 + its number) carrying
// the periphery window (32, 24, 64, 48) when `key` is on; HUD captures as
// `options` say (interval 0). The files are written when the synthesizer
// goes.
// DCS Control (0055): `display_base` 0: every frame with display time 0 (a
// mission loading).
void hud_capture_run(Gpu& gpu, bool key, const xrfg::D3D12HudCaptureOptions& options, int pairs,
    const std::vector<std::uint8_t>& frame_bytes, const HudScene& scene, std::int64_t display_base = 5000) {
    const DXGI_FORMAT format = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
    const auto image = [&] {
        return hud_texture(gpu, kHudSynthWidth, kHudSynthHeight, format, 2, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET,
            D3D12_HEAP_FLAG_NONE, D3D12_RESOURCE_STATE_RENDER_TARGET);
    };
    std::array<ComPtr<ID3D12Resource>, 2> sources{image(), image()};
    auto current = image();
    auto synthetic = image();
    hud_upload(gpu, sources[0].Get(), frame_bytes, kHudSynthWidth * 4U, D3D12_RESOURCE_STATE_RENDER_TARGET);
    hud_upload(gpu, sources[1].Get(), frame_bytes, kHudSynthWidth * 4U, D3D12_RESOURCE_STATE_RENDER_TARGET);
    std::array<ID3D12Resource*, 2> input{sources[0].Get(), sources[1].Get()};
    std::array<ID3D12Resource*, 1> current_out{current.Get()};
    std::array<ID3D12Resource*, 1> synthetic_out{synthetic.Get()};
    auto history = std::make_shared<xrfg::D3D12SwapchainHistory>();
    require_hresult(history->initialize(gpu.device.Get(), gpu.queue.Get(), input, D3D12_RESOURCE_STATE_RENDER_TARGET),
        "hud capture: history");
    xrfg::D3D12NvidiaOpticalFlowOptions flow{};
    flow.cockpit_mask = true;
    flow.hud_symbology = key;
    {
        xrfg::D3D12FrameSynthesizer synth;
        require_hresult(synth.initialize(gpu.device.Get(), gpu.queue.Get(), history, current_out, synthetic_out,
                            format, D3D12_RESOURCE_STATE_RENDER_TARGET, xrfg::D3D12OpticalFlowBackend::fidelity_fx,
                            flow),
            "hud capture: initialize");
        require_hresult(synth.set_hud_capture(options), "hud capture: set_hud_capture");
        const auto views = hud_synthesis_views();
        const auto mask_frame = [&](int number) {
            auto frame = hud_synthesis_frame(gpu, scene, key, static_cast<std::uint64_t>(number) + 1U);
            frame->display_time = display_base != 0 ? display_base + number : 0; // DCS Control (0055)
            return frame;
        };
        xrfg::D3D12HistoryCaptureTicket ticket{};
        xrfg::D3D12FrameSynthesisTicket output{};
        require_hresult(history->capture(0, &ticket), "hud capture: capture 0");
        require_hresult(history->commit(ticket), "hud capture: commit 0");
        synth.set_cockpit_mask(mask_frame(0));
        require_hresult(synth.submit_prime(ticket, views, 0, &output), "hud capture: prime");
        hud_run(gpu, [](ID3D12GraphicsCommandList*) {});
        for (int pair = 1; pair <= pairs; ++pair) {
            require_hresult(history->capture(static_cast<std::uint32_t>(pair % 2), &ticket), "hud capture: capture");
            require_hresult(history->commit(ticket), "hud capture: commit");
            synth.set_cockpit_mask(mask_frame(pair));
            require_hresult(synth.submit_pair(ticket, views, views, 0, 0, &output, std::nullopt, {}, false, 0.5F,
                                std::nullopt),
                "hud capture: pair");
            hud_run(gpu, [](ID3D12GraphicsCommandList*) {}); // the pair done
            Sleep(40); // the previous set's writer done (a set records only then)
        }
        require_hresult(synth.wait_for_idle(), "hud capture: idle");
    }
}

void test_hud_capture(Gpu& gpu) {
    namespace fs = std::filesystem;
    // The pure parts: the fallback square, the union, a header's windows.
    const xrfg::HudImageRect square = xrfg::hud_capture_fallback_region(2000, 1800);
    const xrfg::HudImageRect clamped = xrfg::hud_capture_fallback_region(800, 600);
    require(square.x == 488 && square.y == 388 && square.width == 1024 && square.height == 1024 &&
            clamped.x == 0 && clamped.y == 0 && clamped.width == 800 && clamped.height == 600,
        "hud capture: the centred 1024 square, clamped to the image");
    const xrfg::HudImageRect both = xrfg::hud_capture_union({10, 20, 30, 40}, {5, 50, 10, 20});
    const xrfg::HudImageRect one = xrfg::hud_capture_union({}, {5, 50, 10, 20});
    require(both.x == 5 && both.y == 20 && both.width == 35 && both.height == 50 && one.x == 5 && one.width == 10,
        "hud capture: the union of two regions");

    // The OFF arm's window: the block's header alone, no texture opened (its
    // handles are bogus), no heartbeat stored.
    const std::wstring block_name = std::wstring(csy::block_name) + test_suffix(L"hudcap");
    {
        HudHeaderOnlyBlock block(block_name, 5001);
        xrfg::HudSymbologyWindowReader reader(block_name);
        const auto exact = reader.read(5001);
        xrfg::HudImageRect region{};
        require(exact.block && exact.source == xrfg::HudCaptureSource::block_frame && exact.seq == 41 &&
                exact.symbology.views[0].present && exact.symbology.views[1].present &&
                !exact.symbology.views[2].present &&
                xrfg::hud_capture_eye_region(exact.symbology, 0, kHudSynthWidth, kHudSynthHeight, region) &&
                region.x == 30 && region.y == 22 && region.width == 68 && region.height == 52,
            "hud capture: the block's slot of this frame gives 0049's window (2 px around)");
        const auto newest = reader.read(9999);
        require(newest.block && newest.source == xrfg::HudCaptureSource::block_newest && newest.seq == 41,
            "hud capture: no slot of this frame: the newest one");
        require(block.reader_heartbeat() == 0, "hud capture: the read-only reader stored a heartbeat");
        xrfg::HudSymbologyWindowReader missing(block_name + L"-none");
        require(!missing.read(5001).block, "hud capture: no block is not a block");
    }

    HudScene scene;
    scene.width = kHudSynthWidth;
    scene.height = kHudSynthHeight;
    scene.atlas_width = kHudSynthWidth;
    scene.atlas_height = kHudSynthHeight;
    scene.emission.assign(static_cast<std::size_t>(kHudSynthWidth) * kHudSynthHeight * 8U, 0);
    scene.classes.assign(static_cast<std::size_t>(kHudSynthWidth) * kHudSynthHeight, 0);
    // DCS Control (0055): symbology in the window (classes 1 and 2), so the
    // pairs take it out of the history in place: the prev and cur BMPs must
    // still be the true originals.
    for (UINT y = 30; y < 66; ++y) {
        for (UINT x = 40; x < 88; ++x) {
            const std::size_t at = static_cast<std::size_t>(y) * kHudSynthWidth + x;
            const std::array<float, 4> e{0.3F, -0.2F, 0.1F, 0.5F};
            for (int ch = 0; ch < 4; ++ch) {
                const std::uint16_t half = hud_half(e[ch]);
                std::memcpy(&scene.emission[at * 8U + ch * 2U], &half, 2);
            }
            scene.classes[at] = static_cast<std::uint8_t>(x < 64 ? 1 : 2);
        }
    }
    std::vector<std::uint8_t> eye_bytes(static_cast<std::size_t>(kHudSynthWidth) * kHudSynthHeight * 4U);
    for (std::size_t at = 0; at < eye_bytes.size(); ++at) {
        eye_bytes[at] = static_cast<std::uint8_t>((at * 37U + at / 512U) % 251U);
    }
    std::vector<std::uint8_t> frame_bytes(eye_bytes);
    frame_bytes.insert(frame_bytes.end(), eye_bytes.begin(), eye_bytes.end());
    const std::string pid = std::to_string(GetCurrentProcessId());
    const fs::path root = fs::temp_directory_path() / ("ofxr-hud-capture-" + pid);
    fs::remove_all(root);
    const auto options_for = [&](const char* name, std::uint32_t limit, const std::wstring& block) {
        xrfg::D3D12HudCaptureOptions options{};
        options.directory = root / name;
        fs::create_directories(options.directory);
        options.limit = limit;
        options.interval_ms = 0;
        options.block_name = block;
        options.budget = std::make_shared<xrfg::D3D12HudCaptureBudget>();
        return options;
    };
    const auto bmp_size = [](std::uint32_t width, std::uint32_t height) {
        return static_cast<std::uintmax_t>(54U + ((width * 3U + 3U) & ~3U) * height);
    };
    // N sets per eye: each three BMPs of `width` x `height` and an info file.
    const auto check_sets = [&](const fs::path& directory, const char* sym, std::uint32_t width,
                                std::uint32_t height, const char* source, const char* what) {
        const auto files = hud_capture_files(directory);
        require(files.size() == 2U * 2U * 4U, std::string("hud capture: ") + what + ": " +
                std::to_string(files.size()) + " files, not 2 sets of 4 per eye");
        for (int eye = 0; eye < 2; ++eye) {
            for (int k = 1; k <= 2; ++k) {
                const std::string prefix = "hud-" + pid + "-" + std::to_string(eye) + "-";
                const std::string tail = "-k" + std::to_string(k) + "of2-" + sym;
                std::string stem;
                for (const auto& entry : files) {
                    const std::string& name = entry.first;
                    const std::size_t at = name.find(tail);
                    if (name.rfind(prefix, 0) == 0 && at != std::string::npos && name.find("-info.txt") != std::string::npos) {
                        stem = name.substr(0, at + tail.size());
                    }
                }
                require(!stem.empty(), std::string("hud capture: ") + what + ": no set " + prefix + "*" + tail);
                const std::string display_time = stem.substr(prefix.size(), stem.size() - prefix.size() - tail.size());
                require(std::stoll(display_time) > 5000, std::string("hud capture: ") + what + ": the display time");
                for (const char* role : {"-synth.bmp", "-prev.bmp", "-cur.bmp"}) {
                    const auto found = files.find(stem + role);
                    require(found != files.end() && found->second == bmp_size(width, height),
                        std::string("hud capture: ") + what + ": " + stem + role + " missing or not " +
                            std::to_string(width) + "x" + std::to_string(height));
                }
                const std::string info = hud_capture_read_text(directory / (stem + "-info.txt"));
                const std::string region_line = "w=" + std::to_string(width) + " h=" + std::to_string(height);
                require(info.find("encoding: srgb8, as stored in the swapchain") != std::string::npos &&
                        info.find(region_line) != std::string::npos && info.find(source) != std::string::npos &&
                        info.find("R8G8B8A8_UNORM_SRGB") != std::string::npos &&
                        info.find("k/N: " + std::to_string(k) + "/2") != std::string::npos,
                    std::string("hud capture: ") + what + ": the info file\n" + info);
            }
        }
        return files;
    };

    // hud_capture=2, hud_symbology on: two sets per eye, 0049's window from
    // the pair's own symbology, 0049 cleaned and re-added the pair.
    const auto on = options_for("on", 2, block_name + L"-none");
    hud_capture_run(gpu, true, on, 6, frame_bytes, scene);
    check_sets(on.directory, "sym1", 68, 52, "the pair's own symbology", "hud_symbology on");
    {
        const auto files = hud_capture_files(on.directory);
        std::string info_name;
        for (const auto& entry : files) {
            const std::string& name = entry.first;
            if (name.find("-0-") != std::string::npos && name.find("-k1of2-") != std::string::npos &&
                name.find("-info.txt") != std::string::npos) {
                info_name = name;
            }
        }
        const std::string info = hud_capture_read_text(on.directory / info_name);
        require(info.find("hud_0049: cleaned and re-added") != std::string::npos && info.find("x=30 y=22") != std::string::npos,
            "hud capture: on: 0049's outcome and the region's origin\n" + info);
        // The real frame's bytes as stored, unconverted: the cur BMP's first
        // row (bottom-up, B G R) is eye 0's row 22 from x 30.
        const std::string stem = info_name.substr(0, info_name.size() - std::string("-info.txt").size());
        const std::string cur = hud_capture_read_text(on.directory / (stem + "-cur.bmp"));
        const std::size_t row = (68U * 3U + 3U) & ~3U;
        bool same = cur.size() == bmp_size(68, 52);
        for (std::uint32_t x = 0; same && x < 68U; ++x) {
            const std::size_t texel = (static_cast<std::size_t>(22) * kHudSynthWidth + 30U + x) * 4U;
            const std::size_t at = 54U + row * 51U + x * 3U;
            same = static_cast<std::uint8_t>(cur[at]) == eye_bytes[texel + 2U] &&
                static_cast<std::uint8_t>(cur[at + 1U]) == eye_bytes[texel + 1U] &&
                static_cast<std::uint8_t>(cur[at + 2U]) == eye_bytes[texel];
        }
        require(same, "hud capture: the cur BMP is not the stored bytes of the region");
        // DCS Control (0055): every row of every set's prev and cur, over the
        // symbology the pairs took out in place: the true originals.
        std::size_t compared = 0;
        for (const auto& entry : files) {
            const std::string& name = entry.first;
            const bool real = name.find("-prev.bmp") != std::string::npos || name.find("-cur.bmp") != std::string::npos;
            if (!real) {
                continue;
            }
            const std::string bmp = hud_capture_read_text(on.directory / name);
            bool original = bmp.size() == bmp_size(68, 52);
            for (std::uint32_t y = 0; original && y < 52U; ++y) {
                for (std::uint32_t x = 0; original && x < 68U; ++x) {
                    const std::size_t texel = ((static_cast<std::size_t>(22U + y)) * kHudSynthWidth + 30U + x) * 4U;
                    const std::size_t at = 54U + row * (51U - y) + x * 3U;
                    original = static_cast<std::uint8_t>(bmp[at]) == eye_bytes[texel + 2U] &&
                        static_cast<std::uint8_t>(bmp[at + 1U]) == eye_bytes[texel + 1U] &&
                        static_cast<std::uint8_t>(bmp[at + 2U]) == eye_bytes[texel];
                }
            }
            require(original, "hud capture: " + name + " is not the true original (the removal in place leaked)");
            ++compared;
        }
        require(compared == 8, "hud capture: four sets' prev and cur compared");
    }
    // hud_capture=0: nothing at all.
    const auto zero = options_for("zero", 0, block_name);
    hud_capture_run(gpu, true, zero, 3, frame_bytes, scene);
    require(hud_capture_files(zero.directory).empty(), "hud capture: hud_capture=0 wrote files");
    // The OFF arm: hud_symbology off, the window from the block's header.
    {
        HudHeaderOnlyBlock block(block_name, 5001);
        const auto off = options_for("off", 2, block_name);
        hud_capture_run(gpu, false, off, 6, frame_bytes, scene);
        check_sets(off.directory, "sym0", 68, 52, "the symbology block's", "hud_symbology off");
        require(block.reader_heartbeat() == 0, "hud capture: the OFF arm stored a heartbeat");
        const auto files = hud_capture_files(off.directory);
        for (const auto& entry : files) {
            const std::string& name = entry.first;
            if (name.find("-k1of2-") != std::string::npos && name.find("-info.txt") != std::string::npos) {
                const std::string info = hud_capture_read_text(off.directory / name);
                require(info.find("slot of this frame") != std::string::npos &&
                        info.find("hud_0049: off") != std::string::npos,
                    "hud capture: off: the first set is the block's slot of its frame\n" + info);
            }
        }
    }
    // No block: the centred square, clamped to the 128 x 96 eye.
    // DCS Control (0055): once no block was found for fallback_after_ms (0
    // here: at once).
    auto fallback = options_for("fallback", 2, block_name + L"-none");
    fallback.fallback_after_ms = 0;
    hud_capture_run(gpu, false, fallback, 6, frame_bytes, scene);
    check_sets(fallback.directory, "sym0", kHudSynthWidth, kHudSynthHeight, "a centred 1024 square", "no block");
    // DCS Control (0055): no block for less than 10 s (the default): nothing,
    // the session may still be loading.
    const auto waiting = options_for("waiting", 2, block_name + L"-none");
    hud_capture_run(gpu, false, waiting, 6, frame_bytes, scene);
    require(hud_capture_files(waiting.directory).empty(), "hud capture: the square before 10 s without a block");
    // DCS Control (0055): display time 0 (a mission loading): nothing, with
    // the pair's own symbology or a block alike.
    const auto loading = options_for("loading", 2, block_name + L"-none");
    hud_capture_run(gpu, true, loading, 6, frame_bytes, scene, 0);
    require(hud_capture_files(loading.directory).empty(), "hud capture: a set taken with display time 0");
    fs::remove_all(root);
    std::cout << "hud capture: hud_capture=2 writes 2 sets per eye (3 BMPs and info), 0 nothing; the OFF arm's "
                 "window from a header-only block (no texture, no heartbeat); the square without a block (after "
                 "fallback_after_ms, none before); none at display time 0; prev and cur the true originals with the "
                 "symbology taken out in place\n";
}

// DCS Control (0054): the coverage alpha, pair-wide and latched
// (HudAlphaLatch). One texel's synthetic per pair, as the re-add composes it
// (dcsvr_symbology::recomposite with the decision's a, else the additive
// W' + E): with the latch it changes once per generation, by the composite's
// own a (C - W'); without it (0049: each frame's own flag) at every flip.
void test_hud_alpha_latch() {
    {
        xrfg::HudAlphaLatch latch;
        // Pair-wide: one frame of the pair without a valid alpha, additive.
        require(!latch.decide(1, 0, false, true).alpha && !latch.latched(0),
            "hud alpha: invalid then valid is additive, not a fall");
        require(latch.decide(1, 0, true, true).alpha, "hud alpha: both frames valid composes with coverage");
        const auto fall = latch.decide(1, 0, true, false);
        require(!fall.alpha && fall.latched_now && latch.latched(0), "hud alpha: valid then invalid latches the view");
        require(!latch.decide(1, 0, false, true).alpha && !latch.decide(1, 0, true, true).alpha &&
                !latch.decide(1, 0, true, true).latched_now,
            "hud alpha: latched, additive for the rest of the generation (logged once)");
        require(latch.decide(1, 1, true, true).alpha && !latch.latched(1), "hud alpha: the other eye is not latched");
        require(latch.decide(2, 0, true, true).alpha && !latch.latched(0) && latch.generation() == 2,
            "hud alpha: a new generation starts over");
        // A fall seen across pairs (the last pair's newer frame valid, this
        // pair's older one invalid: a skipped frame).
        static_cast<void>(latch.decide(2, 1, true, true));
        require(latch.decide(2, 1, false, false).latched_now, "hud alpha: a fall between pairs latches too");
        require(!latch.decide(2, 7, false, false).alpha && !latch.decide(2, 8, true, true).alpha,
            "hud alpha: views past kViews are additive");
    }
    // The flicker of R96: alpha_valid per frame, generation 3 then 4.
    const std::vector<bool> valid{true, true, true, false, true, false, true, true, false, true, true, true};
    const std::vector<std::uint32_t> generation{3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 4, 4};
    const csy::Rgb world{0.30F, 0.42F, 0.25F};     // W', the synthetic's world under the symbol
    const csy::Rgb clean{0.10F, 0.15F, 0.08F};     // C, the clean frame at the symbol's source
    const csy::Rgb emission{0.40F, 0.55F, 0.12F};  // E
    const float coverage = 0.8F;
    const auto composite = [&](bool alpha) {
        return alpha ? csy::recomposite(world, emission, coverage, clean)
                     : csy::Rgb{world.r + emission.r, world.g + emission.g, world.b + emission.b};
    };
    const float step = coverage * std::max({std::abs(clean.r - world.r), std::abs(clean.g - world.g),
                                      std::abs(clean.b - world.b)});
    xrfg::HudAlphaLatch latch;
    int changes = 0, changes_0049 = 0, latches = 0;
    float largest = 0.0F;
    csy::Rgb last{}, last_0049{};
    for (std::size_t frame = 1; frame < valid.size(); ++frame) {
        const auto decision = latch.decide(generation[frame], 0, valid[frame - 1], valid[frame]);
        latches += decision.latched_now ? 1 : 0;
        const csy::Rgb out = composite(decision.alpha);
        const csy::Rgb out_0049 = composite(valid[frame]); // 0049: the re-added frame's own flag
        if (frame > 1) {
            const float jump = std::max({std::abs(out.r - last.r), std::abs(out.g - last.g), std::abs(out.b - last.b)});
            largest = std::max(largest, jump);
            changes += jump > 0.0F ? 1 : 0;
            changes_0049 += (out_0049.r != last_0049.r || out_0049.g != last_0049.g || out_0049.b != last_0049.b) ? 1 : 0;
        }
        last = out;
        last_0049 = out_0049;
    }
    std::cout << "hud alpha: R96-like flicker over 11 pairs, 2 generations: the synthetic changes " << changes
              << " time(s) with the latch (0049: " << changes_0049 << "), the largest step " << largest
              << " = a |C - W'| " << step << "\n";
    // Generation 3: alpha, then the fall latches (one step); generation 4:
    // alpha again (one step back).
    require(latches == 1 && changes == 2 && changes_0049 >= 6, "hud alpha: one change per generation, not per flip");
    require(std::abs(largest - step) < 1.0e-5F, "hud alpha: no step beyond the composite difference");
}

// DCS Control (0054): a run of pairs through one synthesizer (FidelityFX,
// still frames), the frames' alpha_valid and generation as given; per pair
// the current frame's re-adds with coverage and the latches.
struct HudAlphaPair {
    std::uint64_t alpha_readds{};
    std::uint64_t latched{};
    std::uint64_t views{};
};

std::vector<HudAlphaPair> hud_alpha_run(Gpu& gpu, const HudScene& scene, const std::vector<std::uint8_t>& frame_bytes,
    const std::vector<bool>& valid, const std::vector<std::uint32_t>& generation) {
    const DXGI_FORMAT format = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
    const auto image = [&] {
        return hud_texture(gpu, kHudSynthWidth, kHudSynthHeight, format, 2, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET,
            D3D12_HEAP_FLAG_NONE, D3D12_RESOURCE_STATE_RENDER_TARGET);
    };
    std::array<ComPtr<ID3D12Resource>, 2> sources{image(), image()};
    auto current = image();
    auto synthetic = image();
    hud_upload(gpu, sources[0].Get(), frame_bytes, kHudSynthWidth * 4U, D3D12_RESOURCE_STATE_RENDER_TARGET);
    hud_upload(gpu, sources[1].Get(), frame_bytes, kHudSynthWidth * 4U, D3D12_RESOURCE_STATE_RENDER_TARGET);
    std::array<ID3D12Resource*, 2> input{sources[0].Get(), sources[1].Get()};
    std::array<ID3D12Resource*, 1> current_out{current.Get()};
    std::array<ID3D12Resource*, 1> synthetic_out{synthetic.Get()};
    auto history = std::make_shared<xrfg::D3D12SwapchainHistory>();
    require_hresult(history->initialize(gpu.device.Get(), gpu.queue.Get(), input, D3D12_RESOURCE_STATE_RENDER_TARGET),
        "hud alpha run: history");
    xrfg::D3D12NvidiaOpticalFlowOptions flow{};
    flow.cockpit_mask = true;
    flow.hud_symbology = true;
    std::vector<HudAlphaPair> pairs;
    xrfg::D3D12FrameSynthesizer synth;
    require_hresult(synth.initialize(gpu.device.Get(), gpu.queue.Get(), history, current_out, synthetic_out, format,
                        D3D12_RESOURCE_STATE_RENDER_TARGET, xrfg::D3D12OpticalFlowBackend::fidelity_fx, flow),
        "hud alpha run: initialize");
    const auto views = hud_synthesis_views();
    const auto mask_frame = [&](std::size_t number) {
        auto frame = hud_synthesis_frame(gpu, scene, true, static_cast<std::uint64_t>(number) + 1U, valid[number]);
        frame->hud_symbology.generation = generation[number];
        frame->display_time = 7000 + static_cast<std::int64_t>(number);
        return frame;
    };
    xrfg::D3D12HistoryCaptureTicket ticket{};
    xrfg::D3D12FrameSynthesisTicket output{};
    require_hresult(history->capture(0, &ticket), "hud alpha run: capture 0");
    require_hresult(history->commit(ticket), "hud alpha run: commit 0");
    synth.set_cockpit_mask(mask_frame(0));
    require_hresult(synth.submit_prime(ticket, views, 0, &output), "hud alpha run: prime");
    hud_run(gpu, [](ID3D12GraphicsCommandList*) {});
    for (std::size_t number = 1; number < valid.size(); ++number) {
        require_hresult(history->capture(static_cast<std::uint32_t>(number % 2), &ticket), "hud alpha run: capture");
        require_hresult(history->commit(ticket), "hud alpha run: commit");
        auto frame = mask_frame(number);
        synth.set_cockpit_mask(frame);
        require_hresult(
            synth.submit_pair(ticket, views, views, 0, 0, &output, std::nullopt, {}, false, 0.5F, std::nullopt),
            "hud alpha run: pair");
        hud_run(gpu, [](ID3D12GraphicsCommandList*) {});
        HudAlphaPair pair;
        pair.alpha_readds = frame->counters->hud_alpha_readds.load();
        pair.latched = frame->counters->hud_alpha_latched.load();
        pair.views = frame->counters->hud_views.load();
        pairs.push_back(pair);
    }
    require_hresult(synth.wait_for_idle(), "hud alpha run: idle");
    return pairs;
}

void test_hud_alpha_synthesis(Gpu& gpu) {
    // The scene of test_hud_synthesis: a green cross (class 1, coverage 0.85)
    // over a smooth world; still, and moved 8 px.
    const auto scene_at = [](int world_shift) {
        HudScene scene;
        scene.width = kHudSynthWidth;
        scene.height = kHudSynthHeight;
        scene.atlas_width = kHudSynthWidth;
        scene.atlas_height = kHudSynthHeight;
        scene.frame.assign(static_cast<std::size_t>(kHudSynthWidth) * kHudSynthHeight * 4U, 255);
        scene.emission.assign(static_cast<std::size_t>(kHudSynthWidth) * kHudSynthHeight * 8U, 0);
        scene.classes.assign(static_cast<std::size_t>(kHudSynthWidth) * kHudSynthHeight, 0);
        for (UINT y = 0; y < kHudSynthHeight; ++y) {
            for (UINT x = 0; x < kHudSynthWidth; ++x) {
                const std::size_t at = static_cast<std::size_t>(y) * kHudSynthWidth + x;
                const double wx = static_cast<double>(x) - world_shift;
                std::array<float, 3> f{};
                for (int ch = 0; ch < 3; ++ch) {
                    const double value = 0.5 + 0.35 * std::sin(wx * 0.21 + ch) * std::cos(y * 0.17 + 0.5 * ch);
                    f[ch] = hud_decode(static_cast<std::uint8_t>(std::clamp(value * 255.0, 0.0, 255.0)));
                }
                const bool symbol = ((x >= 60 && x < 64) && y >= 30 && y < 66) || ((y >= 46 && y < 50) && x >= 44 && x < 84);
                if (symbol) {
                    std::array<float, 4> e{};
                    const std::array<float, 3> green{0.1F, 0.9F, 0.15F};
                    for (int ch = 0; ch < 3; ++ch) {
                        const float mixed = 0.15F * f[ch] + 0.85F * green[ch];
                        e[ch] = mixed - f[ch];
                        f[ch] = mixed;
                    }
                    e[3] = 0.85F;
                    for (int ch = 0; ch < 4; ++ch) {
                        const std::uint16_t half = hud_half(e[ch]);
                        std::memcpy(&scene.emission[at * 8U + ch * 2U], &half, 2);
                    }
                    scene.classes[at] = 1;
                }
                for (int ch = 0; ch < 3; ++ch) {
                    scene.frame[at * 4U + ch] = hud_encode(f[ch]);
                }
            }
        }
        return scene;
    };
    const auto stereo = [](const std::vector<std::uint8_t>& eye) {
        std::vector<std::uint8_t> both(eye);
        both.insert(both.end(), eye.begin(), eye.end());
        return both;
    };
    const HudScene still = scene_at(0);
    const HudScene moved = scene_at(8);
    const auto frame_a = stereo(still.frame);
    const auto frame_b = stereo(moved.frame);
    // Pair-wide: with the world moving under the symbol the coverage
    // composite differs from the additive one; a pair with one frame's alpha
    // invalid (either one) is the additive pair, bit for bit.
    const auto pair = [&](bool previous_alpha, bool current_alpha) {
        return hud_synthesize(gpu, frame_a, frame_b, true,
            {hud_synthesis_frame(gpu, still, true, 1, previous_alpha),
                hud_synthesis_frame(gpu, moved, true, 2, current_alpha)})
            .synthetic;
    };
    const auto additive = pair(false, false);
    const auto both = pair(true, true);
    require(both != additive, "hud alpha: the coverage composite differs from the additive one (moving world)");
    require(pair(true, false) == additive && pair(false, true) == additive,
        "hud alpha: a pair with one frame's alpha invalid is composed additively");
    std::cout << "hud alpha: one frame of the pair without alpha_valid gives the additive pair bit for bit; both "
                 "valid differ by up to "
              << hud_max_difference(both, additive) << " code(s) (the composite difference)\n";
    // The latch over a run of pairs: generation 7 valid, valid, valid, a
    // fall, back valid twice; generation 8 valid twice.
    const std::vector<bool> valid{true, true, true, false, true, true, true, true};
    const std::vector<std::uint32_t> generation{7, 7, 7, 7, 7, 7, 8, 8};
    const auto pairs = hud_alpha_run(gpu, still, frame_a, valid, generation);
    require(pairs.size() == 7, "hud alpha run: seven pairs");
    const std::array<std::uint64_t, 7> alpha_expected{2, 2, 0, 0, 0, 2, 2};
    const std::array<std::uint64_t, 7> latch_expected{0, 0, 2, 0, 0, 0, 0};
    for (std::size_t index = 0; index < pairs.size(); ++index) {
        require(pairs[index].views == 2,
            "hud alpha run: pair " + std::to_string(index + 1) + " cleaned both views");
        require(pairs[index].alpha_readds == alpha_expected[index] && pairs[index].latched == latch_expected[index],
            "hud alpha run: pair " + std::to_string(index + 1) + " composed " +
                std::to_string(pairs[index].alpha_readds) + " view(s) with coverage, latched " +
                std::to_string(pairs[index].latched) + " (expected " + std::to_string(alpha_expected[index]) + ", " +
                std::to_string(latch_expected[index]) + ")");
    }
    std::cout << "hud alpha run: coverage on both eyes until the fall, additive (latched once per eye) for the rest "
                 "of generation 7 even with both frames valid again, coverage again in generation 8\n";
}

// DCS Control (0054): a view with collimated symbology only (the producer
// dropping the helmet class on overflow, HUD-only, instead of present = 0):
// 0049 reads the class plane per texel, so it is a view like any other. The
// removal takes out class 1 and nothing else, the re-add gives the frame
// back, with and without coverage; and nothing in 0049's view checks needs a
// helmet class (emission_flags without class_head_locked).
void test_hud_class1_only(Gpu& gpu) {
    xrfg::D3D12HudSymbologyPasses passes;
    require_hresult(passes.initialize(gpu.device.Get(), 1), "hud passes initialize");
    constexpr UINT width = 64, height = 48;
    HudSymbolModel model;
    const HudScene scene = hud_symbol_scene(width, height, {8, 6, 40, 30}, hud_noise_background, model,
        [](UINT x, UINT y) { return static_cast<std::uint8_t>((x * 3U + y) % 5U < 2U ? 1U : 0U); });
    std::size_t collimated = 0;
    for (const std::uint8_t klass : model.pixel_class) {
        require(klass == 0 || klass == 1, "hud class 1 only: the scene has no other class");
        collimated += klass == 1 ? 1U : 0U;
    }
    require(collimated > 400, "hud class 1 only: symbols in the window");
    HudTextures t = hud_textures(gpu, scene);
    hud_record_removal(gpu, passes, scene, t);
    const auto clean = hud_readback(gpu, t.clean.Get(), width * 4U);
    float worst_linear = 0.0F;
    for (UINT y = 0; y < height; ++y) {
        for (UINT x = 0; x < width; ++x) {
            const std::size_t at = static_cast<std::size_t>(y) * width + x;
            if (model.pixel_class[at] == 1) {
                const auto c = hud_noise_background(x, y);
                for (int ch = 0; ch < 3; ++ch) {
                    worst_linear = std::max(worst_linear, std::abs(hud_decode(clean[at * 4U + ch]) - hud_decode(c[ch])));
                }
            } else {
                require(std::memcmp(&clean[at * 4U], &scene.frame[at * 4U], 4) == 0,
                    "hud class 1 only: a pixel without symbology changed");
            }
        }
    }
    require(worst_linear < 0.006F, "hud class 1 only: the background under the symbols");
    for (const bool alpha : {false, true}) {
        hud_upload(gpu, t.destination.Get(), clean, width * 4U);
        hud_record_readd(gpu, passes, scene, t, xrfg::HudRotation{}, alpha);
        const int worst = hud_max_difference(hud_readback(gpu, t.destination.Get(), width * 4U), scene.frame);
        require(worst <= 1, "hud class 1 only: removal then re-add does not give the frame back within a code");
    }
    xrfg::D3D12HudSymbology symbology{};
    symbology.emission_flags = csy::emission_flags::hdr_overlay | csy::emission_flags::class_collimated |
        csy::emission_flags::common_excluded;
    symbology.views[0] = scene.eye.periphery;
    symbology.eyes[0].layout = true;
    symbology.eyes[0].focus_rect = scene.eye.focus_rect;
    require(symbology.eye_present(0) && !symbology.eye_present(1),
        "hud class 1 only: the view is present without a helmet class");
    std::cout << "hud symbology: a class-1-only view (HUD only, no helmet class) cleaned and re-added within a code, "
                 "worst linear "
              << worst_linear << "\n";
}

// DCS Control (0054): the allocation record (cockpit_mask result=22). The
// consumer against the fake producer, frames held as a synthesizer holds
// them (its pair: the previous and the current), the records captured: the
// private copies made are the frames held at once, not the ring's six; a
// retired generation frees them. Then the totals at a 2 x 2700^2 stereo,
// four-view config (Quad Views' periphery and focus per eye, the producer's
// default atlas 2560 x 1024), before (0049) and after, from the records.
void test_hud_allocations(Gpu& gpu) {
    {
        xrfg::HudAllocation allocation{};
        allocation.kind = xrfg::HudAllocationKind::symbology_class_copy;
        allocation.format = DXGI_FORMAT_R8_UINT;
        allocation.width = 2560;
        allocation.height = 1024;
        allocation.array_size = 1;
        allocation.count = 3;
        allocation.owner = 2;
        allocation.bytes = 2621440;
        std::uint64_t total = 0;
        const auto back =
            xrfg::hud_allocation_from_record(xrfg::hud_allocation_record(allocation, 200ULL << 20U), &total);
        require(back.kind == allocation.kind && back.format == allocation.format && back.width == 2560 &&
                back.height == 1024 && back.array_size == 1 && back.count == 3 && back.owner == 2 &&
                back.bytes == 2621440 && total == 200,
            "hud allocations: the record round-trips");
    }
    struct Logged {
        std::uint64_t a, b, c;
    };
    std::vector<Logged> records;
    xrfg::CockpitMaskConsumerStats after_run{};
    {
        const std::wstring suffix = test_suffix(L"hudalloc");
        FakeProducer producer(gpu, suffix);
        FakeSymbologyProducer hud(gpu, suffix, producer);
        auto options = test_options(suffix);
        options.hud_symbology = true;
        xrfg::CockpitMaskConsumer consumer;
        require_hresult(consumer.initialize(gpu.device.Get(),
                            [&records](std::int64_t code, std::uint64_t a, std::uint64_t b, std::uint64_t c) {
                                if (code == 22) {
                                    records.push_back({a, b, c});
                                }
                            },
                            options),
            "hud allocations: consumer initialize");
        std::vector<std::shared_ptr<xrfg::D3D12CockpitMaskFrame>> held;
        for (std::int64_t time = 14000; time < 14000 + 20; ++time) {
            const std::uint64_t seq = producer.commit(time, 255);
            hud.commit(producer);
            auto frame = consumer.acquire(time);
            require(frame != nullptr && frame->hud, "hud allocations: every frame paired with its symbology");
            producer.signal(seq);
            gpu.wait(frame->ready_fence.Get(), frame->ready_value);
            Sleep(2); // the copy queue's done signal, just behind the copy (an entry is free after it)
            held.push_back(std::move(frame));
            if (held.size() > 2) {
                held.erase(held.begin());
            }
        }
        after_run = consumer.stats();
        // The generation retired (export off with another generation): the
        // copies nobody holds are freed, the held ones as their entries go.
        held.clear();
        hud.header_.flags &= ~csy::header_flags::active;
        hud.header_.generation += 1;
        hud.publish();
        for (std::int64_t time = 14100; time < 14100 + 8; ++time) {
            const std::uint64_t seq = producer.commit(time, 255);
            auto frame = consumer.acquire(time);
            require(frame != nullptr && !frame->hud, "hud allocations: no symbology once retired");
            producer.signal(seq);
            gpu.wait(frame->ready_fence.Get(), frame->ready_value);
        }
        require(consumer.stats().hud_copies == 0 && consumer.stats().hud_copies_freed == after_run.hud_copies_made,
            "hud allocations: a retired generation frees the private copies");
    }
    std::size_t emission_copies = 0, class_copies = 0, imports = 0;
    for (const Logged& logged : records) {
        const auto allocation = xrfg::hud_allocation_from_record({logged.a, logged.b, logged.c});
        emission_copies += allocation.kind == xrfg::HudAllocationKind::symbology_copy ? 1U : 0U;
        class_copies += allocation.kind == xrfg::HudAllocationKind::symbology_class_copy ? 1U : 0U;
        imports += allocation.kind == xrfg::HudAllocationKind::producer_atlas ||
                allocation.kind == xrfg::HudAllocationKind::producer_class_atlas
            ? 1U
            : 0U;
        require(allocation.width == kHudAtlasWidth && allocation.height == kHudAtlasHeight,
            "hud allocations: every record at the producer's atlas size");
    }
    std::cout << "hud allocations: 20 frames, two held at a time: " << after_run.hud_copies_made
              << " private copies made, " << after_run.hud_copies_reused << " taken over (0049: one per ring entry, "
              << 6 << ")\n";
    // Three: the two held and the one being copied (a fourth only if the copy
    // queue's done signal lagged behind the frame's own fence).
    require(after_run.hud_copies_made >= 3 && after_run.hud_copies_made <= 4 &&
            emission_copies == after_run.hud_copies_made && class_copies == after_run.hud_copies_made &&
            imports == 2,
        "hud allocations: the private copies are the frames held at once, each logged once; the imports");

    // The config's totals, from the records the code writes (each kind's
    // record built as the code builds it, sizes from the device).
    constexpr std::uint32_t eye_side = 2700;
    constexpr std::uint32_t synthesizers = 2; // Quad Views: a swapchain per eye
    constexpr std::uint32_t ring_size = 6;    // CockpitMaskConsumerOptions::ring_size
    const std::uint32_t copies_after = static_cast<std::uint32_t>(after_run.hud_copies_made);
    ID3D12Device* device = gpu.device.Get();
    const auto record_total = [&](xrfg::HudAllocationKind kind, DXGI_FORMAT format, std::uint32_t w,
                                  std::uint32_t h, std::uint32_t count, D3D12_RESOURCE_FLAGS flags) {
        xrfg::HudAllocation allocation{};
        allocation.kind = kind;
        allocation.format = format;
        allocation.width = w;
        allocation.height = h;
        allocation.count = count;
        allocation.bytes = xrfg::hud_texture_bytes(device, w, h, 1U, format, flags);
        const auto back = xrfg::hud_allocation_from_record(xrfg::hud_allocation_record(allocation, 0));
        return back.bytes * back.count;
    };
    const auto mb = [](std::uint64_t bytes) {
        const std::uint64_t tenths = (bytes + 50000U) / 100000U;
        return std::to_string(tenths / 10U) + "." + std::to_string(tenths % 10U);
    };
    const std::uint64_t clean = record_total(xrfg::HudAllocationKind::clean_copy, DXGI_FORMAT_R8G8B8A8_TYPELESS,
        eye_side, eye_side, 2U * synthesizers, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET);
    const auto copies = [&](std::uint32_t count) {
        return record_total(xrfg::HudAllocationKind::symbology_copy, DXGI_FORMAT_R16G16B16A16_FLOAT,
                   csy::default_atlas_w, csy::default_atlas_h, count, D3D12_RESOURCE_FLAG_NONE) +
            record_total(xrfg::HudAllocationKind::symbology_class_copy, DXGI_FORMAT_R8_UINT, csy::default_atlas_w,
                csy::default_atlas_h, count, D3D12_RESOURCE_FLAG_NONE);
    };
    const std::uint64_t imported = copies(csy::slot_count);
    const std::uint64_t before = clean + copies(ring_size);
    const std::uint64_t after = clean + copies(copies_after);
    std::cout << "hud allocations at 2 x 2700^2 stereo, 4 views (atlas 2560 x 1024): clean copies " << mb(clean)
              << " MB (2 per synthesizer x " << synthesizers << "), private copies " << mb(copies(ring_size))
              << " MB before (ring " << ring_size << ") -> " << mb(copies(copies_after)) << " MB after ("
              << copies_after << " held), OFXR total " << mb(before) << " -> " << mb(after)
              << " MB; plus the producer atlases' imports " << mb(imported)
              << " MB counted in dedicated usage per generation opened\n";
    require(after < before && before - after == copies(ring_size - copies_after),
        "hud allocations: the private copies are the frames held, not the ring's");
}

// DCS Control (0055): the removal in place against 0049's full-size clean
// copies. A run of pairs through the synthesizer (FidelityFX on WARP): the
// frames alternate between two images (source 0 and 1), each frame with its
// own symbology; per pair the synthetic(s) and the real frame's copy, and at
// the end the sources themselves; the result=22 records the run logged.
std::vector<xrfg::HudAllocationRecord>& hud_observed_records() {
    static std::vector<xrfg::HudAllocationRecord> records;
    return records;
}

void hud_observe_record(const xrfg::HudAllocationRecord& record) {
    hud_observed_records().push_back(record);
}

// DCS Control (0056): and the result=24 records (the restores).
std::vector<xrfg::HudRestoreRecord>& hud_observed_restores() {
    static std::vector<xrfg::HudRestoreRecord> records;
    return records;
}

void hud_observe_restore(const xrfg::HudRestoreFields& fields) {
    hud_observed_restores().push_back(xrfg::hud_restore_from_fields(fields));
}

struct HudRunResult {
    std::vector<std::vector<std::uint8_t>> synthetic;
    std::vector<std::vector<std::uint8_t>> extra;
    std::vector<std::vector<std::uint8_t>> current;
    std::array<std::vector<std::uint8_t>, 2> sources;
    std::vector<xrfg::HudAllocation> allocations;
    // DCS Control (0056): the result=24 records, and how many had been
    // logged when each pair's submission returned.
    std::vector<xrfg::HudRestoreRecord> restores;
    std::vector<std::size_t> restores_after_pair;
    std::vector<HRESULT> pair_results; // DCS Control (0063)
};

// DCS Control (0056): `drop_restore`, the pairs' copy-back left out (the
// tests' hook): the history keeps the frames without their HUD.
HudRunResult hud_synthesize_run(Gpu& gpu, const std::array<std::vector<std::uint8_t>, 2>& images,
    const std::vector<std::shared_ptr<xrfg::D3D12CockpitMaskFrame>>& masks, bool full_copies, bool in_place_history,
    bool triple, bool drop_restore = false) {
    const DXGI_FORMAT format = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
    // In place, the history is the sources themselves, resting in COMMON (as
    // the D3D11 bridge's shared textures); else copied from RENDER_TARGET.
    const D3D12_RESOURCE_STATES source_state =
        in_place_history ? D3D12_RESOURCE_STATE_COMMON : D3D12_RESOURCE_STATE_RENDER_TARGET;
    const auto image = [&](D3D12_RESOURCE_STATES state) {
        return hud_texture(gpu, kHudSynthWidth, kHudSynthHeight, format, 2, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET,
            D3D12_HEAP_FLAG_NONE, state);
    };
    std::array<ComPtr<ID3D12Resource>, 2> sources{image(source_state), image(source_state)};
    auto current = image(D3D12_RESOURCE_STATE_RENDER_TARGET);
    auto synthetic = image(D3D12_RESOURCE_STATE_RENDER_TARGET);
    auto extra = image(D3D12_RESOURCE_STATE_RENDER_TARGET);
    for (std::size_t index = 0; index < 2; ++index) {
        hud_upload(gpu, sources[index].Get(), images[index], kHudSynthWidth * 4U, source_state);
    }
    std::array<ID3D12Resource*, 2> input{sources[0].Get(), sources[1].Get()};
    std::array<ID3D12Resource*, 1> current_out{current.Get()};
    std::array<ID3D12Resource*, 2> synthetic_out{synthetic.Get(), extra.Get()};
    auto history = std::make_shared<xrfg::D3D12SwapchainHistory>();
    require_hresult(in_place_history
                        ? history->initialize_in_place(gpu.device.Get(), gpu.queue.Get(), input, source_state)
                        : history->initialize(gpu.device.Get(), gpu.queue.Get(), input, source_state),
        "hud run: history");
    xrfg::D3D12NvidiaOpticalFlowOptions options{};
    options.cockpit_mask = true;
    options.hud_symbology = true;
    options.hud_full_clean_copies = full_copies;
    hud_observed_records().clear();
    xrfg::set_hud_allocation_observer(&hud_observe_record);
    hud_observed_restores().clear(); // DCS Control (0056)
    xrfg::set_hud_restore_observer(&hud_observe_restore);
    xrfg::set_hud_restore_drop_for_tests(drop_restore);
    HudRunResult result;
    {
        xrfg::D3D12FrameSynthesizer synth;
        require_hresult(synth.initialize(gpu.device.Get(), gpu.queue.Get(), history, current_out, synthetic_out,
                            format, D3D12_RESOURCE_STATE_RENDER_TARGET, xrfg::D3D12OpticalFlowBackend::fidelity_fx,
                            options),
            "hud run: initialize");
        const auto views = hud_synthesis_views();
        xrfg::D3D12HistoryCaptureTicket ticket{};
        xrfg::D3D12FrameSynthesisTicket output{};
        require_hresult(history->capture(0, &ticket), "hud run: capture 0");
        require_hresult(history->commit(ticket), "hud run: commit 0");
        synth.set_cockpit_mask(masks[0]);
        require_hresult(synth.submit_prime(ticket, views, 0, &output), "hud run: prime");
        hud_run(gpu, [](ID3D12GraphicsCommandList*) {});
        const std::optional<xrfg::D3D12ExtraSynthetic> extra_synthetic = triple
            ? std::optional<xrfg::D3D12ExtraSynthetic>(xrfg::D3D12ExtraSynthetic{1, 2.0F / 3.0F})
            : std::nullopt;
        for (std::size_t number = 1; number < masks.size(); ++number) {
            require_hresult(history->capture(static_cast<std::uint32_t>(number % 2U), &ticket), "hud run: capture");
            require_hresult(history->commit(ticket), "hud run: commit");
            synth.set_cockpit_mask(masks[number]);
            const HRESULT pair_result = synth.submit_pair(ticket, views, views, 0, 0, &output, std::nullopt, {},
                false, triple ? 1.0F / 3.0F : 0.5F, extra_synthetic);
            // DCS Control (0063): with the copy-back dropped the pair fails
            // (E_ABORT) and the run ends there.
            result.pair_results.push_back(pair_result);
            if (drop_restore && FAILED(pair_result)) {
                result.restores_after_pair.push_back(hud_observed_restores().size());
                break;
            }
            require_hresult(pair_result, "hud run: pair");
            result.restores_after_pair.push_back(hud_observed_restores().size()); // DCS Control (0056)
            hud_run(gpu, [](ID3D12GraphicsCommandList*) {});
            result.synthetic.push_back(
                hud_readback(gpu, synthetic.Get(), kHudSynthWidth * 4U, D3D12_RESOURCE_STATE_RENDER_TARGET));
            if (triple) {
                result.extra.push_back(
                    hud_readback(gpu, extra.Get(), kHudSynthWidth * 4U, D3D12_RESOURCE_STATE_RENDER_TARGET));
            }
            result.current.push_back(
                hud_readback(gpu, current.Get(), kHudSynthWidth * 4U, D3D12_RESOURCE_STATE_RENDER_TARGET));
        }
        const HRESULT idle = synth.wait_for_idle();
        if (!drop_restore) {
            require_hresult(idle, "hud run: idle");
        }
    }
    xrfg::set_hud_allocation_observer(nullptr);
    xrfg::set_hud_restore_observer(nullptr); // DCS Control (0056)
    xrfg::set_hud_restore_drop_for_tests(false);
    result.restores = hud_observed_restores();
    for (const xrfg::HudAllocationRecord& record : hud_observed_records()) {
        result.allocations.push_back(xrfg::hud_allocation_from_record(record));
    }
    for (std::size_t index = 0; index < 2; ++index) {
        result.sources[index] = hud_readback(gpu, sources[index].Get(), kHudSynthWidth * 4U, source_state);
    }
    return result;
}

// DCS Control (0056): a run's result=24 records: the summaries' sums (pairs
// in place, restored after the pair, none by the NVIDIA list, `lost`, pairs
// with full copies), and one path record, the one expected.
void hud_check_restore_records(const HudRunResult& run, const std::string& what, std::uint64_t pairs,
    std::uint64_t restored, std::uint64_t full_copy_pairs, xrfg::HudCleanPathReason reason, std::uint64_t lost = 0) {
    xrfg::HudRestoreCounts sum{};
    std::size_t summaries = 0, paths = 0;
    for (const xrfg::HudRestoreRecord& record : run.restores) {
        require(record.owner != 0, what + "a record without its owner synthesizer");
        if (record.kind == xrfg::HudRestoreRecordKind::summary) {
            ++summaries;
            sum.pairs += record.counts.pairs;
            sum.restored += record.counts.restored;
            sum.failure_restored += record.counts.failure_restored;
            sum.lost += record.counts.lost;
            sum.full_copy_pairs += record.counts.full_copy_pairs;
        } else if (record.kind == xrfg::HudRestoreRecordKind::path) {
            ++paths;
            const xrfg::HudCleanPath path =
                reason == xrfg::HudCleanPathReason::none ? xrfg::HudCleanPath::in_place : xrfg::HudCleanPath::full_copies;
            require(record.path == path && record.reason == reason,
                what + "the path record (path " + std::to_string(static_cast<std::uint32_t>(record.path)) +
                    ", reason " + std::to_string(static_cast<std::uint32_t>(record.reason)) + ")");
        }
    }
    require(summaries >= 1 && paths == 1,
        what + "a summary and one path record (" + std::to_string(summaries) + ", " + std::to_string(paths) + ")");
    require(sum.pairs == pairs && sum.restored == restored && sum.failure_restored == 0 && sum.lost == lost &&
            sum.full_copy_pairs == full_copy_pairs,
        what + "the summary's counts (pairs " + std::to_string(sum.pairs) + ", restored " +
            std::to_string(sum.restored) + ", failure " + std::to_string(sum.failure_restored) + ", lost " +
            std::to_string(sum.lost) + ", full copies " + std::to_string(sum.full_copy_pairs) + ")");
    // The fields round-trip (saturated widths aside).
    xrfg::HudRestoreRecord summary{};
    summary.kind = xrfg::HudRestoreRecordKind::summary;
    summary.owner = 3;
    summary.counts = {7, 6, 1, 1, 9, 10};
    const xrfg::HudRestoreRecord back = xrfg::hud_restore_from_fields(xrfg::hud_restore_fields(summary));
    require(back.owner == 3 && back.counts.pairs == 7 && back.counts.restored == 6 && back.counts.failure_restored == 1 &&
            back.counts.lost == 1 && back.counts.full_copy_pairs == 9 && back.counts.seconds == 10,
        what + "result=24's fields do not round-trip");
}

void test_hud_in_place(Gpu& gpu) {
    // The scene of test_hud_synthesis: a green cross (class 1, coverage 0.85)
    // over a smooth world, moved by `shift`; and a helmet bar (class 2).
    const auto scene_at = [](int shift) {
        HudScene scene;
        scene.width = kHudSynthWidth;
        scene.height = kHudSynthHeight;
        scene.atlas_width = kHudSynthWidth;
        scene.atlas_height = kHudSynthHeight;
        scene.frame.assign(static_cast<std::size_t>(kHudSynthWidth) * kHudSynthHeight * 4U, 255);
        scene.emission.assign(static_cast<std::size_t>(kHudSynthWidth) * kHudSynthHeight * 8U, 0);
        scene.classes.assign(static_cast<std::size_t>(kHudSynthWidth) * kHudSynthHeight, 0);
        for (UINT y = 0; y < kHudSynthHeight; ++y) {
            for (UINT x = 0; x < kHudSynthWidth; ++x) {
                const std::size_t at = static_cast<std::size_t>(y) * kHudSynthWidth + x;
                const double wx = static_cast<double>(x) - shift;
                std::array<float, 3> f{};
                for (int ch = 0; ch < 3; ++ch) {
                    const double value = 0.5 + 0.35 * std::sin(wx * 0.21 + ch) * std::cos(y * 0.17 + 0.5 * ch);
                    f[ch] = hud_decode(static_cast<std::uint8_t>(std::clamp(value * 255.0, 0.0, 255.0)));
                }
                const bool cross = ((x >= 60 && x < 64) && y >= 30 && y < 66) || ((y >= 46 && y < 50) && x >= 44 && x < 84);
                const bool helmet = y >= 68 && y < 71 && x >= 36 && x < 92;
                if (cross || helmet) {
                    std::array<float, 4> e{};
                    const std::array<float, 3> colour = cross ? std::array<float, 3>{0.1F, 0.9F, 0.15F}
                                                              : std::array<float, 3>{0.9F, 0.6F, 0.1F};
                    for (int ch = 0; ch < 3; ++ch) {
                        const float mixed = 0.15F * f[ch] + 0.85F * colour[ch];
                        e[ch] = mixed - f[ch];
                        f[ch] = mixed;
                    }
                    e[3] = 0.85F;
                    for (int ch = 0; ch < 4; ++ch) {
                        const std::uint16_t half = hud_half(e[ch]);
                        std::memcpy(&scene.emission[at * 8U + ch * 2U], &half, 2);
                    }
                    scene.classes[at] = cross ? 1 : 2;
                }
                for (int ch = 0; ch < 3; ++ch) {
                    scene.frame[at * 4U + ch] = hud_encode(f[ch]);
                }
            }
        }
        return scene;
    };
    const auto stereo = [](const std::vector<std::uint8_t>& eye) {
        std::vector<std::uint8_t> both(eye);
        both.insert(both.end(), eye.begin(), eye.end());
        return both;
    };
    const HudScene still = scene_at(0);
    const HudScene moved = scene_at(8);
    const std::array<std::vector<std::uint8_t>, 2> images{stereo(still.frame), stereo(moved.frame)};
    // Six frames alternating between the two images (pairs A-B, B-A, ...),
    // each with its own symbology; `alpha`: coverage valid; `gap`: frame 3
    // without symbology (its pairs composed as before, the next pair cleans
    // both frames anew).
    const auto masks = [&](bool alpha, bool gap) {
        std::vector<std::shared_ptr<xrfg::D3D12CockpitMaskFrame>> list;
        for (std::uint64_t number = 0; number < 6; ++number) {
            list.push_back(hud_synthesis_frame(
                gpu, number % 2U == 0U ? still : moved, !(gap && number == 3U), number + 1U, alpha));
        }
        return list;
    };
    struct Case {
        const char* name;
        bool alpha;
        bool gap;
        bool triple;
    };
    const std::array<Case, 4> cases{Case{"2X additive", false, false, false}, Case{"2X coverage", true, false, false},
        Case{"3X additive", false, false, true}, Case{"2X with a frame without symbology", false, true, false}};
    std::uint64_t window_bytes = 0;
    for (const Case& c : cases) {
        // Each run gets masks of its own (the counters, the latch's frames).
        const HudRunResult full = hud_synthesize_run(gpu, images, masks(c.alpha, c.gap), true, false, c.triple);
        const HudRunResult in_place = hud_synthesize_run(gpu, images, masks(c.alpha, c.gap), false, false, c.triple);
        const HudRunResult shared = hud_synthesize_run(gpu, images, masks(c.alpha, c.gap), false, true, c.triple);
        const std::string what = std::string("hud in place (") + c.name + "): ";
        require(full.synthetic.size() == 5 && in_place.synthetic.size() == 5 && shared.synthetic.size() == 5,
            what + "five pairs");
        for (std::size_t pair = 0; pair < full.synthetic.size(); ++pair) {
            const std::string at = what + "pair " + std::to_string(pair + 1) + ": ";
            require(in_place.synthetic[pair] == full.synthetic[pair] && shared.synthetic[pair] == full.synthetic[pair],
                at + "the synthetic is not bit-identical to 0049's clean copies");
            if (c.triple) {
                require(in_place.extra[pair] == full.extra[pair] && shared.extra[pair] == full.extra[pair],
                    at + "the 3X second synthetic is not bit-identical to 0049's clean copies");
            }
            // The real frame's displayed copy: the frame itself, untouched.
            const std::vector<std::uint8_t>& frame = images[(pair + 1U) % 2U];
            require(full.current[pair] == frame && in_place.current[pair] == frame && shared.current[pair] == frame,
                at + "the real frame's copy changed");
        }
        // The frames the pairs held, after them: the true originals.
        for (std::size_t index = 0; index < 2; ++index) {
            require(in_place.sources[index] == images[index] && shared.sources[index] == images[index],
                what + "a source frame is not its original after the run");
        }
        // result=22: in place, two window backups and no clean copy; 0049's
        // run, its two full-size clean copies.
        std::size_t full_clean = 0, full_windows = 0, place_clean = 0, place_windows = 0;
        for (const xrfg::HudAllocation& allocation : full.allocations) {
            full_clean += allocation.kind == xrfg::HudAllocationKind::clean_copy ? 1U : 0U;
            full_windows += allocation.kind == xrfg::HudAllocationKind::clean_window ? 1U : 0U;
        }
        for (const xrfg::HudAllocation& allocation : in_place.allocations) {
            place_clean += allocation.kind == xrfg::HudAllocationKind::clean_copy ? 1U : 0U;
            if (allocation.kind == xrfg::HudAllocationKind::clean_window) {
                ++place_windows;
                // The pass rectangle (30, 22)-(98, 74), 68 x 52, rounded to 64.
                require(allocation.width == 128 && allocation.height == 64 && allocation.array_size == 2 &&
                        allocation.format == DXGI_FORMAT_R8G8B8A8_TYPELESS,
                    what + "a window backup's size (" + std::to_string(allocation.width) + " x " +
                        std::to_string(allocation.height) + " x " + std::to_string(allocation.array_size) + ")");
                window_bytes = allocation.bytes;
            }
        }
        require(full_clean == 2 && full_windows == 0 && place_clean == 0 && place_windows == 2,
            what + "result=22: 0049's two clean copies, or two window backups in place (" + std::to_string(full_clean) +
                ", " + std::to_string(full_windows) + ", " + std::to_string(place_clean) + ", " +
                std::to_string(place_windows) + ")");
        // DCS Control (0056): result=24. Pairs cleaned: all five, or with
        // the gap the three whose two frames carry symbology.
        const std::uint64_t cleaned = c.gap ? 3U : 5U;
        hud_check_restore_records(full, what + "result=24 (0049's copies): ", 0, 0, cleaned,
            xrfg::HudCleanPathReason::full_copies_asked);
        hud_check_restore_records(in_place, what + "result=24 (in place): ", cleaned, cleaned, 0,
            xrfg::HudCleanPathReason::none);
        hud_check_restore_records(shared, what + "result=24 (in place, shared): ", cleaned, cleaned, 0,
            xrfg::HudCleanPathReason::none);
    }
    // DCS Control (0056): a pair whose copy-back is not in its list (the
    // tests' hook).
    // DCS Control (0063): the restore invariant. Before 0063 each such pair
    // was submitted and logged lost (record 2 reason 1), the history left
    // without its HUD. Now the pair is not submitted at all: its submission
    // fails (E_ABORT, a hard error: the frame passes through), record 2 with
    // reason 4 (pair_dropped) says so at once, nothing is counted lost, and
    // the history keeps its HUD (the sources are their originals).
    {
        const HudRunResult dropped = hud_synthesize_run(gpu, images, masks(false, false), false, true, false, true);
        const std::string what = "hud in place (copy-back dropped): ";
        require(dropped.pair_results.size() == 1 && dropped.pair_results[0] == E_ABORT,
            what + "the first pair was submitted without its copy-back");
        std::uint64_t dropped_pairs = 0;
        for (const xrfg::HudRestoreRecord& record : dropped.restores) {
            if (record.kind != xrfg::HudRestoreRecordKind::lost) {
                continue;
            }
            ++dropped_pairs;
            require(record.loss == xrfg::HudRestoreLoss::pair_dropped && record.losses == 0 &&
                    record.previous_views == 2 && record.current_views == 2 && record.owner != 0,
                what + "record 2's fields (reason " + std::to_string(static_cast<std::uint32_t>(record.loss)) +
                    ", loss " + std::to_string(record.losses) + ", views " + std::to_string(record.previous_views) +
                    "/" + std::to_string(record.current_views) + ")");
        }
        require(dropped_pairs == 1, what + "one record 2 (pair dropped) (" + std::to_string(dropped_pairs) + ")");
        require(!dropped.restores_after_pair.empty() && dropped.restores_after_pair[0] >= 1 &&
                dropped.restores[dropped.restores_after_pair[0] - 1U].kind == xrfg::HudRestoreRecordKind::lost,
            what + "the dropped pair logged with its submission");
        for (const xrfg::HudRestoreRecord& record : dropped.restores) {
            require(record.kind != xrfg::HudRestoreRecordKind::summary || record.counts.lost == 0,
                what + "a dropped pair counted as lost");
        }
        require(dropped.sources[0] == images[0] && dropped.sources[1] == images[1],
            what + "the history lost its HUD (a pair went out without its copy-back)");
    }
    std::cout << "hud restore log (result=24): in place 5 pairs -> 5 restored, 0049's copies 5 full-copy pairs, "
                 "a path record each; copy-back dropped -> pair not submitted (E_ABORT, record 2 reason 4), "
                 "history keeps its HUD; NVIDIA failure restore untestable on WARP\n";
    std::cout << "hud in place: 2X additive, 2X coverage, 3X and a gap over 5 pairs each: synthetics, 3X second "
                 "synthetics and the real frames' copies bit-identical to 0049's clean copies (private history and "
                 "in place), the sources their originals afterwards; two "
              << window_bytes << "-byte window backups instead of two full-size clean copies\n";
}

// DCS Control (0055): the clean copies' VRAM at the live config (R98: Pimax,
// 2 x 5424 x 5356, a swapchain per eye), before (0049: two full-size clean
// copies per synthesizer) and after (two window backups), from the result=22
// records the code writes, sizes from the device. The windows: the focus
// view's 1024^2 (focus 3000^2 at the eye's centre third) and the periphery's
// 512^2 (periphery at half the eye's resolution), centred.
void test_hud_clean_window_vram(Gpu& gpu) {
    require(xrfg::hud_clean_window_side(68, 128) == 128 && xrfg::hud_clean_window_side(64, 128) == 64 &&
            xrfg::hud_clean_window_side(1029, 5424) == 1088 && xrfg::hud_clean_window_side(5420, 5424) == 5424,
        "hud window side: rounded up to 64, at most the image");
    {
        std::uint64_t since = 0;
        require(!xrfg::hud_capture_fallback_allowed(false, since, 1000, 10000) && since == 1000 &&
                !xrfg::hud_capture_fallback_allowed(false, since, 10999, 10000) &&
                xrfg::hud_capture_fallback_allowed(false, since, 11000, 10000) &&
                !xrfg::hud_capture_fallback_allowed(true, since, 99000, 10000),
            "hud capture: the square only after 10 s without a block, never once one was seen");
    }
    constexpr std::uint32_t eye_width = 5424;
    constexpr std::uint32_t eye_height = 5356;
    constexpr std::uint32_t synthesizers = 2;
    xrfg::D3D12HudSymbology symbology{};
    xrfg::D3D12HudSymbologyView& periphery = symbology.views[0];
    periphery.present = true;
    periphery.out_width = eye_width / 2U;
    periphery.out_height = eye_height / 2U;
    periphery.window_width = 512;
    periphery.window_height = 512;
    periphery.window_x = (periphery.out_width - 512U) / 2U;
    periphery.window_y = (periphery.out_height - 512U) / 2U;
    xrfg::D3D12HudSymbologyView& focus = symbology.views[2];
    focus.present = true;
    focus.out_width = 3000;
    focus.out_height = 3000;
    focus.window_width = 1024;
    focus.window_height = 1024;
    focus.window_x = (3000U - 1024U) / 2U;
    focus.window_y = (3000U - 1024U) / 2U;
    symbology.eyes[0].layout = true;
    symbology.eyes[0].focus_rect = {1.0F / 3.0F, 1.0F / 3.0F, 2.0F / 3.0F, 2.0F / 3.0F};
    const D3D12_RECT box = xrfg::hud_pass_rect(xrfg::hud_eye_input(symbology, 0), {0, 0, eye_width, eye_height});
    const std::uint32_t box_width = static_cast<std::uint32_t>(box.right - box.left);
    const std::uint32_t box_height = static_cast<std::uint32_t>(box.bottom - box.top);
    ID3D12Device* device = gpu.device.Get();
    const auto record_bytes = [&](xrfg::HudAllocationKind kind, std::uint32_t w, std::uint32_t h,
                                  D3D12_RESOURCE_FLAGS flags) {
        xrfg::HudAllocation allocation{};
        allocation.kind = kind;
        allocation.format = DXGI_FORMAT_R8G8B8A8_TYPELESS;
        allocation.width = w;
        allocation.height = h;
        allocation.count = 1;
        allocation.bytes = xrfg::hud_texture_bytes(device, w, h, 1U, DXGI_FORMAT_R8G8B8A8_TYPELESS, flags);
        return xrfg::hud_allocation_from_record(xrfg::hud_allocation_record(allocation, 0)).bytes;
    };
    const std::uint64_t before = 2U * synthesizers *
        record_bytes(xrfg::HudAllocationKind::clean_copy, eye_width, eye_height, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET);
    const std::uint32_t side_w = xrfg::hud_clean_window_side(box_width, eye_width);
    const std::uint32_t side_h = xrfg::hud_clean_window_side(box_height, eye_height);
    const std::uint64_t after =
        2U * synthesizers * record_bytes(xrfg::HudAllocationKind::clean_window, side_w, side_h, D3D12_RESOURCE_FLAG_NONE);
    const auto mib = [](std::uint64_t bytes) {
        const std::uint64_t tenths = (bytes * 10U + (1U << 19U)) >> 20U;
        return std::to_string(tenths / 10U) + "." + std::to_string(tenths % 10U);
    };
    std::cout << "hud clean copies at 2 x 5424 x 5356 (focus 1024^2, periphery 512^2): pass rectangle " << box_width
              << " x " << box_height << ", 4 full-size clean copies " << mib(before) << " MiB (0049) -> 4 window backups "
              << side_w << " x " << side_h << " " << mib(after) << " MiB (0055)\n";
    require(box_width >= 1024 && box_width < 1100 && box_height >= 1024 && box_height < 1100,
        "hud clean window: the pass rectangle of the typical windows");
    require(before > (440ULL << 20U) && after <= (50ULL << 20U),
        "hud clean window: the clean-copy part at most 50 MiB (" + mib(after) + " MiB)");
}

// Foveated layers, round 4: the HUD symbology on two layers
// (xrfg::hud_layer_eye_input, D3D12FoveatedLink, HudRotation::helmet_by_tangents).

// The layer's input: its own view 1:1, no focus slot, a focus rectangle
// outside the image; present by its own view alone; the pass rectangle is the
// view's window.
void test_hud_layer_inputs() {
    xrfg::D3D12HudSymbology symbology{};
    symbology.views[0] = {true, 0, 0, 96, 64, 12, 6, 36, 30, 0};
    symbology.views[2] = {true, 96, 0, 64, 64, 4, 4, 20, 20, 0};
    symbology.views[3] = {true, 160, 0, 64, 64, 0, 0, 64, 64, 0};
    symbology.eyes[0].layout = true;
    symbology.eyes[0].focus_rect = {0.3F, 0.3F, 0.7F, 0.7F};
    symbology.focus_smoothing = 0.2F;
    symbology.focus_shape = 2.0F;
    const xrfg::HudEyeInput composed = xrfg::hud_eye_input(symbology, 0);
    require(composed.periphery.present && composed.focus.present && composed.focus_rect[0] == 0.3F &&
            composed.focus_smoothing == 0.2F && composed.focus_shape == 2.0F,
        "hud layers: the composed input changed");
    const xrfg::HudEyeInput periphery = xrfg::hud_layer_eye_input(symbology, 0, false);
    require(periphery.periphery.present && periphery.periphery.x == 0 && periphery.periphery.out_width == 96 &&
            periphery.periphery.window_x == 12 && periphery.periphery.window_width == 36 && !periphery.focus.present &&
            periphery.focus_rect == xrfg::kHudLayerNoFocusRect && periphery.focus_smoothing == 0.0F &&
            periphery.focus_shape == 0.0F,
        "hud layers: the periphery layer's input is not its periphery view alone");
    const xrfg::HudEyeInput focus = xrfg::hud_layer_eye_input(symbology, 0, true);
    require(focus.periphery.present && focus.periphery.x == 96 && focus.periphery.out_width == 64 &&
            focus.periphery.window_x == 4 && focus.periphery.window_width == 20 && !focus.focus.present &&
            focus.focus_rect == xrfg::kHudLayerNoFocusRect,
        "hud layers: the focus layer's input is not its focus view, 1:1");
    require(!xrfg::hud_layer_eye_input(symbology, 2, false).periphery.present &&
            !xrfg::hud_layer_eye_input(symbology, 2, true).periphery.present,
        "hud layers: an eye that does not exist has an input");
    // Eye 1: no periphery view, no focus layout, a focus view.
    require(!symbology.eye_present(1), "hud layers: the composed eye 1 is present without a layout");
    require(xrfg::hud_layer_eye_present(symbology, 0, false) && xrfg::hud_layer_eye_present(symbology, 0, true) &&
            !xrfg::hud_layer_eye_present(symbology, 1, false) && xrfg::hud_layer_eye_present(symbology, 1, true) &&
            !xrfg::hud_layer_eye_present(symbology, 2, true),
        "hud layers: present is the layer's own view");
    const D3D12_RECT focus_rect = xrfg::hud_pass_rect(focus, xrfg::HudImageRect{0, 0, 64, 64});
    const D3D12_RECT periphery_rect = xrfg::hud_pass_rect(periphery, xrfg::HudImageRect{0, 0, 96, 64});
    require(focus_rect.left == 2 && focus_rect.top == 2 && focus_rect.right == 26 && focus_rect.bottom == 26,
        "hud layers: the focus layer's pass rectangle is not its window (2 px around)");
    require(periphery_rect.left == 10 && periphery_rect.top == 4 && periphery_rect.right == 50 &&
            periphery_rect.bottom == 38,
        "hud layers: the periphery layer's pass rectangle is not its window (2 px around)");
    std::cout << "hud symbology: the layers' inputs (foveated layers, round 4)\n";
}

// The removal on each layer's own image: a constant periphery delta and a
// constant focus delta (test_hud_focus_mapping's atlas). The periphery
// layer's image loses the periphery delta at every pixel, inside the focus
// rectangle too; the focus layer's image the focus delta at every pixel.
// The composed model on the same periphery image differs inside the focus
// rectangle (or this would prove nothing).
void test_hud_layer_removal(Gpu& gpu) {
    xrfg::D3D12HudSymbologyPasses passes;
    require_hresult(passes.initialize(gpu.device.Get(), 1), "hud passes initialize");
    constexpr UINT width = 96, height = 64;
    constexpr UINT focus_size = 64;
    const float frame_linear = 0.8F;
    const std::array<float, 3> periphery_e{0.1F, 0.05F, 0.02F};
    const std::array<float, 3> focus_e{0.3F, 0.2F, 0.1F};
    xrfg::D3D12HudSymbology symbology{};
    symbology.views[0] = {true, 0, 0, width, height, 0, 0, width, height, 0};
    symbology.views[2] = {true, width, 0, focus_size, focus_size, 0, 0, focus_size, focus_size, 0};
    symbology.eyes[0].layout = true;
    symbology.eyes[0].focus_rect = {0.25F, 0.2F, 0.75F, 0.8F};
    symbology.focus_smoothing = 0.2F;
    symbology.focus_shape = 2.0F;
    const auto scene_of = [&](UINT image_width, UINT image_height, const xrfg::HudEyeInput& eye) {
        HudScene scene;
        scene.width = image_width;
        scene.height = image_height;
        scene.atlas_width = width + focus_size;
        scene.atlas_height = std::max(height, focus_size);
        scene.frame.assign(static_cast<std::size_t>(image_width) * image_height * 4U, 255);
        for (std::size_t pixel = 0; pixel < static_cast<std::size_t>(image_width) * image_height; ++pixel) {
            scene.frame[pixel * 4U] = scene.frame[pixel * 4U + 1U] = scene.frame[pixel * 4U + 2U] =
                hud_encode(frame_linear);
        }
        scene.emission.assign(static_cast<std::size_t>(scene.atlas_width) * scene.atlas_height * 8U, 0);
        scene.classes.assign(static_cast<std::size_t>(scene.atlas_width) * scene.atlas_height, 0);
        for (UINT y = 0; y < scene.atlas_height; ++y) {
            for (UINT x = 0; x < scene.atlas_width; ++x) {
                const bool in_periphery = x < width && y < height;
                const bool in_focus = x >= width && y < focus_size;
                if (!in_periphery && !in_focus) {
                    continue;
                }
                const std::size_t at = static_cast<std::size_t>(y) * scene.atlas_width + x;
                const auto& e = in_periphery ? periphery_e : focus_e;
                for (int ch = 0; ch < 3; ++ch) {
                    const std::uint16_t half = hud_half(e[ch]);
                    std::memcpy(&scene.emission[at * 8U + ch * 2U], &half, 2);
                }
                scene.classes[at] = in_periphery ? 1U : 2U;
            }
        }
        scene.eye = eye;
        return scene;
    };
    // How many pixels are more than a code from `frame - delta`.
    const auto off_by = [&](const HudScene& scene, const std::array<float, 3>& delta) {
        HudTextures t = hud_textures(gpu, scene);
        hud_record_removal(gpu, passes, scene, t);
        const auto clean = hud_readback(gpu, t.clean.Get(), scene.width * 4U);
        std::size_t wrong = 0;
        for (std::size_t pixel = 0; pixel < static_cast<std::size_t>(scene.width) * scene.height; ++pixel) {
            bool differs = false;
            for (int ch = 0; ch < 3; ++ch) {
                const std::uint8_t expected = hud_encode(hud_decode(hud_encode(frame_linear)) - delta[ch]);
                differs = differs || std::abs(int(clean[pixel * 4U + ch]) - int(expected)) > 1;
            }
            wrong += differs ? 1U : 0U;
        }
        return wrong;
    };
    const std::size_t periphery_wrong =
        off_by(scene_of(width, height, xrfg::hud_layer_eye_input(symbology, 0, false)), periphery_e);
    const std::size_t focus_wrong =
        off_by(scene_of(focus_size, focus_size, xrfg::hud_layer_eye_input(symbology, 0, true)), focus_e);
    const std::size_t composed_wrong = off_by(scene_of(width, height, xrfg::hud_eye_input(symbology, 0)), periphery_e);
    std::cout << "hud symbology: two layers, removal: periphery layer " << periphery_wrong
              << " pixel(s) off its own delta, focus layer " << focus_wrong
              << "; the composed model on the periphery image " << composed_wrong << "\n";
    require(periphery_wrong == 0, "hud layers: the periphery layer does not lose its periphery view's delta everywhere");
    require(focus_wrong == 0, "hud layers: the focus layer does not lose its focus view's delta everywhere");
    require(composed_wrong > 0, "hud layers: the composed model agrees with the layer's, so this proves nothing");
}

// The re-add from a frame whose field of view lay elsewhere (the focus box
// moved 0.1 of a tangent, 25.6 px, to the right; no head rotation): the
// collimated dot (class 1) is carried by the rotation's tangents as before,
// and with helmet_by_tangents the helmet dot (class 2) moves with it: the
// same tangent. Without it the helmet dot stays at its pixel (as before).
void test_hud_helmet_by_tangents(Gpu& gpu) {
    xrfg::D3D12HudSymbologyPasses passes;
    require_hresult(passes.initialize(gpu.device.Get(), 1), "hud passes initialize");
    constexpr UINT width = 512, height = 256;
    HudScene scene;
    scene.width = width;
    scene.height = height;
    scene.atlas_width = width;
    scene.atlas_height = height;
    scene.frame.assign(static_cast<std::size_t>(width) * height * 4U, 0);
    for (std::size_t pixel = 0; pixel < static_cast<std::size_t>(width) * height; ++pixel) {
        scene.frame[pixel * 4U + 3U] = 255;
    }
    scene.emission.assign(static_cast<std::size_t>(width) * height * 8U, 0);
    scene.classes.assign(static_cast<std::size_t>(width) * height, 0);
    const auto dot = [&](UINT cx, UINT cy, std::uint8_t klass) {
        for (UINT y = cy - 2; y <= cy + 2; ++y) {
            for (UINT x = cx - 2; x <= cx + 2; ++x) {
                const std::size_t at = static_cast<std::size_t>(y) * width + x;
                const std::uint16_t half = hud_half(0.5F);
                std::memcpy(&scene.emission[at * 8U + 2U], &half, 2);
                scene.classes[at] = klass;
            }
        }
    };
    dot(256, 128, 1);
    dot(160, 128, 2);
    scene.eye.periphery = {true, 0, 0, width, height, 0, 0, width, height, 0};
    scene.eye.focus_rect = xrfg::kHudLayerNoFocusRect;
    HudTextures t = hud_textures(gpu, scene);
    const auto centroids = [&](bool helmet_by_tangents, double& collimated, double& helmet) {
        xrfg::HudRotation rotation{};
        rotation.enabled = true;
        rotation.target_to_source = {0.0F, 0.0F, 0.0F, 1.0F};
        rotation.source_tangents = {-1.0F, 1.0F, 0.5F, -0.5F};
        rotation.target_tangents = {-0.9F, 1.1F, 0.5F, -0.5F};
        rotation.helmet_by_tangents = helmet_by_tangents;
        hud_upload(gpu, t.destination.Get(), scene.frame, width * 4U);
        hud_record_readd(gpu, passes, scene, t, rotation, false);
        const auto out = hud_readback(gpu, t.destination.Get(), width * 4U);
        const auto centroid = [&](UINT from, UINT to) {
            double sum = 0.0, weighted = 0.0;
            for (UINT y = 110; y < 146; ++y) {
                for (UINT x = from; x < to; ++x) {
                    const double value = hud_decode(out[(static_cast<std::size_t>(y) * width + x) * 4U + 1U]);
                    sum += value;
                    weighted += value * (static_cast<double>(x) + 0.5);
                }
            }
            return sum > 0.0 ? weighted / sum : -1.0;
        };
        helmet = centroid(100, 200);
        collimated = centroid(200, 300);
    };
    double collimated_with = 0.0, helmet_with = 0.0, collimated_without = 0.0, helmet_without = 0.0;
    centroids(true, collimated_with, helmet_with);
    centroids(false, collimated_without, helmet_without);
    std::cout << "hud symbology: a field of view moved 25.6 px: collimated dot at " << collimated_with
              << " (230.9), helmet dot by its tangent at " << helmet_with << " (134.9), without at "
              << helmet_without << " (160.5)\n";
    require(std::abs(collimated_with - 230.9) < 0.3 && std::abs(collimated_without - 230.9) < 0.3,
        "hud layers: the collimated dot is not at its tangent in the moved field of view");
    require(std::abs(helmet_with - 134.9) < 0.3, "hud layers: the helmet dot is not at its tangent");
    require(std::abs(helmet_without - 160.5) < 0.05, "hud layers: without the flag the helmet dot moved");
}

// The synthesis of one layer's swapchain (hud_synthesize with [ofxr]
// foveated_layers, the layer's role and the session's link, as the layer sets
// them before each submission).
HudSynthesisResult hud_synthesize_layer(Gpu& gpu, const std::vector<std::uint8_t>& a,
    const std::vector<std::uint8_t>& b, const std::array<std::shared_ptr<xrfg::D3D12CockpitMaskFrame>, 2>& frames,
    bool focus_layer, const std::shared_ptr<xrfg::D3D12FoveatedLink>& link) {
    const DXGI_FORMAT format = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
    const auto image = [&] {
        return hud_texture(gpu, kHudSynthWidth, kHudSynthHeight, format, 2, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET,
            D3D12_HEAP_FLAG_NONE, D3D12_RESOURCE_STATE_RENDER_TARGET);
    };
    std::array<ComPtr<ID3D12Resource>, 2> sources{image(), image()};
    auto current = image();
    auto synthetic = image();
    hud_upload(gpu, sources[0].Get(), a, kHudSynthWidth * 4U, D3D12_RESOURCE_STATE_RENDER_TARGET);
    hud_upload(gpu, sources[1].Get(), b, kHudSynthWidth * 4U, D3D12_RESOURCE_STATE_RENDER_TARGET);
    std::array<ID3D12Resource*, 2> input{sources[0].Get(), sources[1].Get()};
    std::array<ID3D12Resource*, 1> current_out{current.Get()};
    std::array<ID3D12Resource*, 1> synthetic_out{synthetic.Get()};
    auto history = std::make_shared<xrfg::D3D12SwapchainHistory>();
    require_hresult(history->initialize(gpu.device.Get(), gpu.queue.Get(), input, D3D12_RESOURCE_STATE_RENDER_TARGET),
        "hud layer synthesis: history");
    xrfg::D3D12NvidiaOpticalFlowOptions options{};
    options.cockpit_mask = true;
    options.hud_symbology = true;
    options.foveated_layers = true;
    xrfg::D3D12FrameSynthesizer synth;
    require_hresult(synth.initialize(gpu.device.Get(), gpu.queue.Get(), history, current_out, synthetic_out, format,
                        D3D12_RESOURCE_STATE_RENDER_TARGET, xrfg::D3D12OpticalFlowBackend::fidelity_fx, options),
        "hud layer synthesis: initialize");
    const auto views = hud_synthesis_views();
    xrfg::D3D12HistoryCaptureTicket ca{}, cb{};
    xrfg::D3D12FrameSynthesisTicket output{};
    require_hresult(history->capture(0, &ca), "hud layer synthesis: capture A");
    require_hresult(history->commit(ca), "hud layer synthesis: commit A");
    synth.set_foveated_focus(focus_layer);
    synth.set_foveated_link(link, true, 100);
    synth.set_cockpit_mask(frames[0]);
    require_hresult(synth.submit_prime(ca, views, 0, &output), "hud layer synthesis: prime");
    hud_run(gpu, [](ID3D12GraphicsCommandList*) {}); // the prime done (wait_for_idle would retire it)
    require_hresult(history->capture(1, &cb), "hud layer synthesis: capture B");
    require_hresult(history->commit(cb), "hud layer synthesis: commit B");
    synth.set_foveated_focus(focus_layer);
    synth.set_foveated_link(link, true, 200);
    synth.set_cockpit_mask(frames[1]);
    require_hresult(synth.submit_pair(cb, views, views, 0, 0, &output), "hud layer synthesis: pair");
    require_hresult(synth.wait_for_idle(), "hud layer synthesis: idle");
    HudSynthesisResult result;
    result.synthetic = hud_readback(gpu, synthetic.Get(), kHudSynthWidth * 4U, D3D12_RESOURCE_STATE_RENDER_TARGET);
    result.current = hud_readback(gpu, current.Get(), kHudSynthWidth * 4U, D3D12_RESOURCE_STATE_RENDER_TARGET);
    return result;
}

// A still world and a still HUD on one layer's swapchain, with an alpha that
// varies from pixel to pixel:
//  - the focus layer, linked, frames whose symbology is in the focus views
//    (2, 3) alone and without a focus layout: both views cleaned and re-added
//    (the composed model would find nothing: it needs the layout and reads the
//    periphery views), the synthetic the frame within 2 codes, its alpha the
//    frame's at every byte (the passes write no alpha), the real frame's copy
//    untouched;
//  - the same frames on the periphery layer, and periphery-view frames on the
//    focus layer: nothing is that layer's, nothing is cleaned;
//  - periphery-view frames on the periphery layer: cleaned and re-added;
//  - the focus layer without a link: round 2d's bypass, nothing cleaned;
//  - the other layer said it cannot take its symbology out: this one leaves
//    its own in (a format fallback), so the layers stay alike.
void test_hud_layer_synthesis(Gpu& gpu) {
    HudSymbolModel model;
    // test_hud_synthesis's green cross over a smooth world.
    HudScene still;
    still.width = kHudSynthWidth;
    still.height = kHudSynthHeight;
    still.atlas_width = kHudSynthWidth;
    still.atlas_height = kHudSynthHeight;
    still.frame.assign(static_cast<std::size_t>(kHudSynthWidth) * kHudSynthHeight * 4U, 255);
    still.emission.assign(static_cast<std::size_t>(kHudSynthWidth) * kHudSynthHeight * 8U, 0);
    still.classes.assign(static_cast<std::size_t>(kHudSynthWidth) * kHudSynthHeight, 0);
    for (UINT y = 0; y < kHudSynthHeight; ++y) {
        for (UINT x = 0; x < kHudSynthWidth; ++x) {
            const std::size_t at = static_cast<std::size_t>(y) * kHudSynthWidth + x;
            std::array<float, 3> f{};
            for (int ch = 0; ch < 3; ++ch) {
                const double value = 0.5 + 0.35 * std::sin(x * 0.21 + ch) * std::cos(y * 0.17 + 0.5 * ch);
                f[ch] = hud_decode(static_cast<std::uint8_t>(std::clamp(value * 255.0, 0.0, 255.0)));
            }
            const bool symbol = ((x >= 60 && x < 64) && y >= 30 && y < 66) || ((y >= 46 && y < 50) && x >= 44 && x < 84);
            if (symbol) {
                std::array<float, 4> e{};
                const std::array<float, 3> green{0.1F, 0.9F, 0.15F};
                for (int ch = 0; ch < 3; ++ch) {
                    const float mixed = 0.15F * f[ch] + 0.85F * green[ch];
                    e[ch] = mixed - f[ch];
                    f[ch] = mixed;
                }
                e[3] = 0.85F;
                for (int ch = 0; ch < 4; ++ch) {
                    const std::uint16_t half = hud_half(e[ch]);
                    std::memcpy(&still.emission[at * 8U + ch * 2U], &half, 2);
                }
                still.classes[at] = 1;
            }
            for (int ch = 0; ch < 3; ++ch) {
                still.frame[at * 4U + ch] = hud_encode(f[ch]);
            }
            // The focus layer's alpha: any function of the pixel.
            still.frame[at * 4U + 3U] = static_cast<std::uint8_t>(64U + (x * 7U + y * 13U) % 192U);
        }
    }
    static_cast<void>(model);
    std::vector<std::uint8_t> frame_a(still.frame);
    frame_a.insert(frame_a.end(), still.frame.begin(), still.frame.end());
    // A frame's symbology in the periphery views (as hud_synthesis_frame
    // makes it) or moved to the focus views, the layout gone.
    const auto frames_of = [&](bool focus_views) {
        std::array<std::shared_ptr<xrfg::D3D12CockpitMaskFrame>, 2> frames{
            hud_synthesis_frame(gpu, still, true, 1), hud_synthesis_frame(gpu, still, true, 2)};
        if (focus_views) {
            for (auto& frame : frames) {
                for (UINT eye = 0; eye < 2; ++eye) {
                    frame->hud_symbology.views[2U + eye] = frame->hud_symbology.views[eye];
                    frame->hud_symbology.views[eye] = {};
                    frame->hud_symbology.eyes[eye].layout = false;
                }
            }
        }
        return frames;
    };
    const auto alpha_differences = [&](const std::vector<std::uint8_t>& image) {
        std::size_t differences = 0;
        for (std::size_t at = 3; at < image.size() && at < frame_a.size(); at += 4U) {
            differences += image[at] != frame_a[at] ? 1U : 0U;
        }
        return differences;
    };
    const auto link = std::make_shared<xrfg::D3D12FoveatedLink>();
    // The focus layer, its own views.
    const auto focus_frames = frames_of(true);
    const auto focus = hud_synthesize_layer(gpu, frame_a, frame_a, focus_frames, true, link);
    const auto& focus_counters = *focus_frames[1]->counters;
    const int focus_worst = hud_max_difference(focus.synthetic, frame_a);
    const std::size_t focus_alpha = alpha_differences(focus.synthetic);
    std::cout << "hud layer synthesis: focus layer: views cleaned " << focus_counters.hud_views.load()
              << ", re-added from the current frame " << focus_counters.hud_from_current.load() << ", fallback views "
              << focus_counters.hud_fallback_views.load() << ", synthetic worst " << focus_worst
              << " code(s) from the frame, alpha bytes not the frame's " << focus_alpha << "\n";
    require(focus.current == frame_a, "hud layers: the focus layer's real frame changed");
    require(focus_counters.hud_views.load() == 2 && focus_counters.hud_from_current.load() == 2 &&
            focus_counters.hud_fallback_views.load() == 0,
        "hud layers: the focus layer's two views were not cleaned and re-added from its focus views");
    require(focus_worst <= 2, "hud layers: the focus layer's removal, composition and re-add do not give the frame back");
    require(focus_alpha == 0, "hud layers: the focus layer's synthetic alpha is not the current frame's");
    // Each layer only its own view.
    const auto focus_on_periphery = frames_of(true);
    const auto wrong_layer = hud_synthesize_layer(gpu, frame_a, frame_a, focus_on_periphery, false, link);
    const auto periphery_on_focus = frames_of(false);
    const auto wrong_views = hud_synthesize_layer(gpu, frame_a, frame_a, periphery_on_focus, true, link);
    require(focus_on_periphery[1]->counters->hud_views.load() == 0 &&
            periphery_on_focus[1]->counters->hud_views.load() == 0,
        "hud layers: a layer took the other layer's views");
    require(wrong_layer.current == frame_a && wrong_views.current == frame_a, "hud layers: a real frame changed");
    // The periphery layer, its own views.
    const auto periphery_frames = frames_of(false);
    const auto periphery = hud_synthesize_layer(gpu, frame_a, frame_a, periphery_frames, false, link);
    require(periphery_frames[1]->counters->hud_views.load() == 2 &&
            periphery_frames[1]->counters->hud_from_current.load() == 2 &&
            hud_max_difference(periphery.synthetic, frame_a) <= 2,
        "hud layers: the periphery layer's two views were not cleaned and re-added from its periphery views");
    // No link: the focus swapchain is bypassed as before round 4.
    const auto unlinked_frames = frames_of(true);
    const auto unlinked = hud_synthesize_layer(gpu, frame_a, frame_a, unlinked_frames, true, nullptr);
    require(unlinked_frames[1]->counters->hud_views.load() == 0 && unlinked.synthetic == wrong_views.synthetic,
        "hud layers: without a link the focus swapchain is not left alone");
    // The periphery layer cannot: the focus layer does not either.
    const auto refused_link = std::make_shared<xrfg::D3D12FoveatedLink>();
    refused_link->refuse_hud(false);
    require(refused_link->hud_refused(false) && !refused_link->hud_refused(true), "hud layers: the refusal's layer");
    const auto refused_frames = frames_of(true);
    const auto refused = hud_synthesize_layer(gpu, frame_a, frame_a, refused_frames, true, refused_link);
    require(refused_frames[1]->counters->hud_views.load() == 0 &&
            refused_frames[1]->counters->hud_fallback_views.load() != 0 && refused.synthetic == wrong_views.synthetic,
        "hud layers: the focus layer cleaned its symbology although the periphery layer cannot");
    std::cout << "hud layer synthesis: each layer its own view; no link and a refusal leave the symbology in\n";
}

// One view of a layer of four that nothing composes (a headset's own quad views), on a one-image swapchain of its
// own and marked as the layer marks it, in 3X. `previous`: its place in the older frame, where that differs.
HudSynthesisResult hud_synthesize_bare(Gpu& gpu, UINT view_index, const std::vector<std::uint8_t>& a,
    const std::vector<std::uint8_t>& b, const std::array<std::shared_ptr<xrfg::D3D12CockpitMaskFrame>, 2>& frames,
    const xrfg::D3D12HudDisplayPoses* display_poses = nullptr, const xrfg::D3D12FieldOfView* previous = nullptr) {
    const DXGI_FORMAT format = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
    const auto image = [&] {
        return hud_texture(gpu, kHudSynthWidth, kHudSynthHeight, format, 1, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET,
            D3D12_HEAP_FLAG_NONE, D3D12_RESOURCE_STATE_RENDER_TARGET);
    };
    std::array<ComPtr<ID3D12Resource>, 2> sources{image(), image()};
    auto current = image();
    auto synthetic = image();
    auto extra = image();
    hud_upload(gpu, sources[0].Get(), a, kHudSynthWidth * 4U, D3D12_RESOURCE_STATE_RENDER_TARGET);
    hud_upload(gpu, sources[1].Get(), b, kHudSynthWidth * 4U, D3D12_RESOURCE_STATE_RENDER_TARGET);
    std::array<ID3D12Resource*, 2> input{sources[0].Get(), sources[1].Get()};
    std::array<ID3D12Resource*, 1> current_out{current.Get()};
    std::array<ID3D12Resource*, 2> synthetic_out{synthetic.Get(), extra.Get()};
    auto history = std::make_shared<xrfg::D3D12SwapchainHistory>();
    require_hresult(history->initialize(gpu.device.Get(), gpu.queue.Get(), input, D3D12_RESOURCE_STATE_RENDER_TARGET),
        "bare views: history");
    xrfg::D3D12NvidiaOpticalFlowOptions options{};
    options.cockpit_mask = true;
    options.hud_symbology = true;
    xrfg::D3D12FrameSynthesizer synth;
    require_hresult(synth.initialize(gpu.device.Get(), gpu.queue.Get(), history, current_out, synthetic_out, format,
                        D3D12_RESOURCE_STATE_RENDER_TARGET, xrfg::D3D12OpticalFlowBackend::fidelity_fx, options),
        "bare views: initialize");
    std::array<xrfg::D3D12ReprojectionView, 1> view{hud_synthesis_views()[view_index & 1U]};
    view[0].array_slice = 0;
    if (view_index < 2U) {
        view[0].mask_view = view_index;
    }
    xrfg::mark_bare_view(view[0], view_index, 4);
    auto previous_view = view;
    if (previous != nullptr) {
        previous_view[0].fov = *previous;
    }
    xrfg::D3D12HistoryCaptureTicket ca{}, cb{};
    xrfg::D3D12FrameSynthesisTicket output{};
    require_hresult(history->capture(0, &ca), "bare views: capture A");
    require_hresult(history->commit(ca), "bare views: commit A");
    synth.set_cockpit_mask(frames[0]);
    require_hresult(synth.submit_prime(ca, previous_view, 0, &output), "bare views: prime");
    hud_run(gpu, [](ID3D12GraphicsCommandList*) {}); // the prime done (wait_for_idle would retire it)
    require_hresult(history->capture(1, &cb), "bare views: capture B");
    require_hresult(history->commit(cb), "bare views: commit B");
    synth.set_cockpit_mask(frames[1]);
    if (display_poses != nullptr) {
        synth.set_hud_display_poses(*display_poses);
    }
    require_hresult(synth.submit_pair(cb, view, view, 0, 0, &output, std::nullopt, {}, false, 1.0F / 3.0F,
                        std::optional<xrfg::D3D12ExtraSynthetic>(xrfg::D3D12ExtraSynthetic{1, 2.0F / 3.0F})),
        "bare views: pair");
    require_hresult(synth.wait_for_idle(), "bare views: idle");
    HudSynthesisResult result;
    result.synthetic = hud_readback(gpu, synthetic.Get(), kHudSynthWidth * 4U, D3D12_RESOURCE_STATE_RENDER_TARGET);
    result.extra = hud_readback(gpu, extra.Get(), kHudSynthWidth * 4U, D3D12_RESOURCE_STATE_RENDER_TARGET);
    result.current = hud_readback(gpu, current.Get(), kHudSynthWidth * 4U, D3D12_RESOURCE_STATE_RENDER_TARGET);
    return result;
}

// Four bare views over a black night: helmet symbols in the right eye alone, one bar in the wide view (1), another in
// the focus view (3), as the engine names them, beside the layout Quad Views would compose them by.
//  - each image loses and gets back its own bar and no other: the real frames, within 2 codes, and the left eye's
//    images as if there were no symbols at all;
//  - the head lock turns the right eye's bar by the right eye's turn (none), not by the left eye's;
//  - a focus image whose place moved between the frames: the older frame's bar comes back at its tangent.
void test_hud_bare_views(Gpu& gpu) {
    constexpr UINT kShift = 8; // the focus image's move, in pixels
    const std::array<std::size_t, 2> bars{44, 76}; // the wide view's bar, the focus view's
    const auto scene_of = [&](std::size_t bar, bool both) {
        HudScene scene;
        scene.width = scene.atlas_width = kHudSynthWidth;
        scene.height = scene.atlas_height = kHudSynthHeight;
        scene.frame.assign(static_cast<std::size_t>(kHudSynthWidth) * kHudSynthHeight * 4U, 255);
        scene.emission.assign(static_cast<std::size_t>(kHudSynthWidth) * kHudSynthHeight * 8U, 0);
        scene.classes.assign(static_cast<std::size_t>(kHudSynthWidth) * kHudSynthHeight, 0);
        const std::array<float, 3> green{0.1F, 0.9F, 0.15F};
        for (UINT y = 0; y < kHudSynthHeight; ++y) {
            for (UINT x = 0; x < kHudSynthWidth; ++x) {
                const std::size_t at = static_cast<std::size_t>(y) * kHudSynthWidth + x;
                const auto on = [&](std::size_t left) { return x >= left && x < left + 3U && y >= 34 && y < 62; };
                const bool drawn = on(bar);
                if (drawn || (both && (on(bars[0]) || on(bars[1])))) {
                    for (int ch = 0; ch < 3; ++ch) {
                        const std::uint16_t half = hud_half(green[ch]);
                        std::memcpy(&scene.emission[at * 8U + ch * 2U], &half, 2);
                    }
                    scene.classes[at] = 2;
                }
                for (int ch = 0; ch < 3; ++ch) {
                    scene.frame[at * 4U + ch] = drawn ? hud_encode(green[ch]) : 0;
                }
            }
        }
        return scene;
    };
    const HudScene wide = scene_of(bars[0], true);
    const HudScene focus = scene_of(bars[1], true);
    const std::vector<std::uint8_t> black = [&] {
        std::vector<std::uint8_t> image(wide.frame.size(), 0);
        for (std::size_t at = 3; at < image.size(); at += 4U) image[at] = 255;
        return image;
    }();
    const auto view_of = [](UINT window_x, UINT window_width) {
        xrfg::D3D12HudSymbologyView view{};
        view.present = true;
        view.x = kHudSynthWidth + window_x; // the atlas half of the right eye
        view.y = 24;
        view.out_width = kHudSynthWidth;
        view.out_height = kHudSynthHeight;
        view.window_x = window_x;
        view.window_y = 24;
        view.window_width = window_width;
        view.window_height = 48;
        return view;
    };
    const auto frames_of = [&](const HudScene& older, const HudScene& newer, bool present) {
        std::array<std::shared_ptr<xrfg::D3D12CockpitMaskFrame>, 2> frames{
            hud_synthesis_frame(gpu, older, false, 1), hud_synthesis_frame(gpu, newer, false, 2)};
        for (auto& frame : frames) {
            if (present) {
                frame->hud_symbology.views[1] = view_of(32, 32);
                frame->hud_symbology.views[3] = view_of(64, 32);
            }
            for (auto& eye : frame->hud_symbology.eyes) {
                eye.layout = true;
                eye.focus_rect = {0.25F, 0.2F, 0.75F, 0.8F};
            }
        }
        return frames;
    };
    // The left eye turned at the display time, the right one not.
    xrfg::D3D12HudDisplayPoses poses{};
    poses.requested = true;
    poses.valid = {true, true};
    for (auto& output : poses.eyes) {
        output[0] = {0.0F, std::sin(0.04F), 0.0F, std::cos(0.04F)};
        output[1] = {0.0F, 0.0F, 0.0F, 1.0F};
    }
    for (UINT view = 0; view < 4; ++view) {
        const bool right = (view & 1U) != 0U;
        const std::vector<std::uint8_t>& image = !right ? black : view == 1 ? wide.frame : focus.frame;
        const auto frames = frames_of(wide, wide, true);
        const auto shown = hud_synthesize_bare(gpu, view, image, image, frames, &poses);
        const auto& counters = *frames[1]->counters;
        const int worst = std::max(hud_max_difference(shown.synthetic, image), hud_max_difference(shown.extra, image));
        std::cout << "hud bare views: view " << view << ": cleaned " << counters.hud_views.load() << ", head-locked "
                  << counters.hud_helmet_locked.load() << " by at most "
                  << counters.hud_helmet_angle_max_mdeg.load() << " mdeg, generated images worst " << worst
                  << " code(s) from the frame\n";
        require(shown.current == image, "bare views: a real frame changed");
        require(counters.hud_views.load() == (right ? 1U : 0U), "bare views: a view did not clean its own symbols alone");
        require(counters.hud_helmet_locked.load() == (right ? 2U : 0U) && counters.hud_helmet_angle_max_mdeg.load() == 0,
            "bare views: a view's symbols are not turned by its own eye");
        require(worst <= 2, "bare views: a generated image does not show the view's own symbols in their place");
        if (!right) {
            const auto none = hud_synthesize_bare(gpu, view, image, image, frames_of(wide, wide, false));
            require(shown.synthetic == none.synthetic && shown.extra == none.extra,
                "bare views: the left eye's image was given the right eye's symbols");
        }
    }
    // The focus image moved to the right by kShift pixels: a head-locked bar stands that much further left in it.
    const HudScene before = scene_of(bars[1] + kShift, false);
    const HudScene after = scene_of(bars[1], false);
    const float step = 2.0F * std::tan(0.7F) / static_cast<float>(kHudSynthWidth) * static_cast<float>(kShift);
    const xrfg::D3D12FieldOfView older{
        std::atan(std::tan(-0.7F) - step), std::atan(std::tan(0.7F) - step), 0.55F, -0.55F};
    const auto moved =
        hud_synthesize_bare(gpu, 3, before.frame, after.frame, frames_of(before, after, true), nullptr, &older);
    const int moved_worst =
        std::max(hud_max_difference(moved.synthetic, after.frame), hud_max_difference(moved.extra, after.frame));
    std::cout << "hud bare views: a focus image moved " << kShift << " px: worst " << moved_worst << " code(s)\n";
    require(moved_worst <= 4, "bare views: a moved focus image's symbols are not at their tangent");
}

void test_hud_two_layers(Gpu& gpu) {
    test_hud_layer_inputs();
    test_hud_layer_removal(gpu);
    test_hud_helmet_by_tangents(gpu);
    test_hud_layer_synthesis(gpu);
    test_hud_bare_views(gpu);
}

// DCS Control (0230): the helmet symbology head-locked on the headset
// (xrfg/helmet_head_lock.hpp). The tracker of the shown offsets by refreshes
// before the real frame, the planned fallback, the restarts, and the
// rotation's composition.
void test_hud_helmet_head_lock_math() {
    namespace hl = xrfg::helmet_head_lock;
    hl::ShownOffsets offsets;
    require(!offsets.offset(1) && !offsets.offset(2) && !offsets.offset(0), "helmet lock: nothing before samples");
    // The keys: 2X's synthetic 1, 3X's 2 then 1, a 3X late-skip frame's 1; nothing past the frame's synthetics.
    require(hl::periods_before(2, false, 0) == 1 && hl::periods_before(2, false, 1) == 0, "helmet lock: 2X's key");
    require(hl::periods_before(3, false, 0) == 2 && hl::periods_before(3, false, 1) == 1, "helmet lock: 3X's keys");
    require(hl::periods_before(3, true, 0) == 1 && hl::periods_before(3, true, 1) == 0,
        "helmet lock: a late-skip frame's synthetic is in the second's slot");
    // 2X at 72 Hz: synthetic 13.9 ms before its frame's time, the real frame on it.
    const std::int64_t period = 13'888'889;
    std::int64_t rendered = 1'000'000'000;
    for (int pair = 0; pair < 2; ++pair) {
        offsets.note(1, rendered - period, rendered);
        offsets.note(0, rendered, rendered);
        rendered += 2 * period;
    }
    require(!offsets.offset(1), "helmet lock: two samples are not enough");
    offsets.note(1, rendered - period - 400'000, rendered);
    offsets.note(0, rendered + 5, rendered); // a repeat or a real frame: only the time
    require(offsets.offset(1) && *offsets.offset(1) == -period, "helmet lock: key 1's median");
    require(!offsets.offset(0) && !offsets.offset(2), "helmet lock: the real frame and key 2 are not recorded");
    rendered += 2 * period;
    // An offset out of range is not recorded (and the time itself is no stall).
    offsets.note(1, rendered - period, rendered + 300'000'000);
    require(offsets.offset(1) && *offsets.offset(1) == -period, "helmet lock: an offset out of range");
    // 2X -> 3X: the 3X second synthetic (a refresh before its frame) reads 2X's history at once; the first (two
    // refreshes) the plan until it has its own.
    const hl::PlannedTimes switched = hl::plan_times(offsets, rendered, 3, false, true, period);
    require(switched.time[0] == rendered - 2 * period && switched.time[1] == rendered - period &&
            switched.measured == 2U,
        "helmet lock: a 2X -> 3X switch uses 2X's offsets for the second synthetic at once");
    // A late-skip 3X frame: its one synthetic reads key 1 (where it is shown), not key 2.
    hl::ShownOffsets skip;
    for (int pair = 0; pair < 4; ++pair) {
        skip.note(2, rendered - 2 * period - 1'000'000, rendered); // ordinary 3X frames
        skip.note(1, rendered - period + 500'000, rendered);
        skip.note(0, rendered, rendered);
        rendered += 3 * period;
    }
    for (int pair = 0; pair < 3; ++pair) {
        skip.note(0, rendered - 2 * period, rendered); // the late skip's repeat ('P')
        skip.note(hl::periods_before(3, true, 0), rendered - period + 500'000, rendered);
        skip.note(0, rendered, rendered);
        rendered += 3 * period;
    }
    const hl::PlannedTimes skipped = hl::plan_times(skip, rendered, 3, true, false, period);
    require(skipped.time[0] == rendered - period + 500'000 && skipped.time[1] == 0 && skipped.measured == 1U,
        "helmet lock: a late-skip frame looks up the slot it is shown in");
    require(*skip.offset(2) == -2 * period - 1'000'000, "helmet lock: the repeats leave key 2 alone");
    // 3X's two keys.
    hl::ShownOffsets triple;
    for (int pair = 0; pair < 9; ++pair) {
        triple.note(2, rendered - 2 * period, rendered);
        triple.note(1, rendered - period, rendered);
        triple.note(0, rendered, rendered);
        rendered += 3 * period;
    }
    require(*triple.offset(2) == -2 * period && *triple.offset(1) == -period, "helmet lock: 3X's keys' offsets");
    // The display time: measured, else planned, else nothing.
    require(hl::display_time(triple, rendered, 2, period) == rendered - 2 * period, "helmet lock: measured time");
    hl::ShownOffsets empty;
    require(hl::display_time(empty, rendered, 2, period) == rendered - 2 * period, "helmet lock: planned time");
    require(hl::display_time(empty, rendered, 1, 0) == 0 && hl::display_time(empty, 0, 1, period) == 0 &&
            hl::display_time(triple, rendered, 0, period) == 0,
        "helmet lock: nothing without a period, a time or a synthetic");
    // The period: the presenter's while it runs (the runtime's smallest is stale or 0 then), else the runtime's.
    require(hl::planning_period(period, 0) == period && hl::planning_period(period, 2 * period) == period &&
            hl::planning_period(0, period) == period && hl::planning_period(0, 0) == 0,
        "helmet lock: the planning period");
    const hl::PlannedTimes presenter_on = hl::plan_times(empty, rendered, 2, false, false, hl::planning_period(period, 0));
    require(presenter_on.time[0] == rendered - period && presenter_on.measured == 0U,
        "helmet lock: the planned fallback with the presenter on is not 0");
    // Restarts: a stall (shown times 200 ms apart), a refresh rate change, a reset.
    hl::ShownOffsets restarted = triple;
    const std::uint32_t before = restarted.restarts();
    restarted.note(0, rendered + 300'000'000, rendered + 300'000'000);
    require(!restarted.offset(1) && !restarted.offset(2) && restarted.restarts() == before + 1U,
        "helmet lock: a stall starts the history over");
    hl::ShownOffsets rate = triple;
    rate.set_period(period);
    rate.set_period(period + period / 32); // jitter: kept
    require(rate.offset(1).has_value(), "helmet lock: a period within 1/16 keeps the history");
    rate.set_period(11'111'111); // 72 -> 90 Hz
    require(!rate.offset(1) && !rate.offset(2), "helmet lock: a refresh rate change starts the history over");
    hl::ShownOffsets cleared = triple;
    cleared.reset();
    require(!cleared.offset(1) && !cleared.offset(2), "helmet lock: reset forgets the history");
    cleared.note(0, rendered + 900'000'000, rendered); // no stall against the time before the reset
    require(cleared.restarts() == triple.restarts() + 1U, "helmet lock: reset forgets the last shown time");
    // The rotation: identity when the display pose is the target's; a yaw's angle.
    const float pi = 3.14159265358979F;
    const auto yaw = [&](float degrees) {
        const float half = degrees * pi / 360.0F;
        return hl::Quat{0.0F, std::sin(half), 0.0F, std::cos(half)};
    };
    const auto same = hl::target_to_display(yaw(30.0F), yaw(30.0F));
    require(same && std::abs(same->w - 1.0F) < 1.0e-6F && hl::angle_deg(*same) < 1.0e-3,
        "helmet lock: the same pose is no rotation");
    const auto turned = hl::target_to_display(yaw(31.5F), yaw(30.0F));
    require(turned && std::abs(hl::angle_deg(*turned) - 1.5) < 1.0e-3 && turned->y < 0.0F,
        "helmet lock: a 1.5 degree head turn");
    require(!hl::target_to_display(hl::Quat{0.0F, 0.0F, 0.0F, 0.0F}, yaw(1.0F)),
        "helmet lock: a zero quaternion gives nothing");
    std::cout << "helmet head lock: offsets by refreshes before the real frame (median of the last 8), cadence switch, late skip, planned fallback, restarts, rotation math\n";
}

// DCS Control (0230): the re-add's helmet rotation on its own: a helmet dot
// (class 2) and a collimated dot (class 1) as in test_hud_collimated_rotation.
// helmet_rotate with no rotation gives the same bytes as 0049's "where it
// was"; with a rotation the helmet dot lands where the CPU mapping puts it
// (f tan of the angle), and the collimated dot does not move with it.
void test_hud_helmet_rotation(Gpu& gpu) {
    xrfg::D3D12HudSymbologyPasses passes;
    require_hresult(passes.initialize(gpu.device.Get(), 1), "hud passes initialize");
    constexpr UINT width = 512, height = 256;
    HudScene scene;
    scene.width = width;
    scene.height = height;
    scene.atlas_width = width;
    scene.atlas_height = height;
    scene.frame.assign(static_cast<std::size_t>(width) * height * 4U, 0);
    for (std::size_t pixel = 0; pixel < static_cast<std::size_t>(width) * height; ++pixel) {
        scene.frame[pixel * 4U + 3U] = 255;
    }
    scene.emission.assign(static_cast<std::size_t>(width) * height * 8U, 0);
    scene.classes.assign(static_cast<std::size_t>(width) * height, 0);
    const auto dot = [&](UINT cx, UINT cy, std::uint8_t klass) {
        for (UINT y = cy - 2; y <= cy + 2; ++y) {
            for (UINT x = cx - 2; x <= cx + 2; ++x) {
                const std::size_t at = static_cast<std::size_t>(y) * width + x;
                const std::uint16_t half = hud_half(0.5F);
                std::memcpy(&scene.emission[at * 8U + 2U], &half, 2);
                scene.classes[at] = klass;
            }
        }
    };
    dot(256, 128, 1);
    dot(160, 128, 2);
    // The window: the dots and room around them (the pass rectangle must
    // reach where the helmet dot lands, outside the window).
    scene.eye.periphery = {true, 140, 100, width, height, 140, 100, 140, 60, 0};
    scene.eye.focus_rect = {0.95F, 0.95F, 0.99F, 0.99F};
    HudTextures t = hud_textures(gpu, scene);
    const auto run = [&](const xrfg::HudRotation& rotation) {
        hud_upload(gpu, t.destination.Get(), scene.frame, width * 4U);
        hud_record_readd(gpu, passes, scene, t, rotation, false);
        return hud_readback(gpu, t.destination.Get(), width * 4U);
    };
    xrfg::HudRotation base{};
    base.enabled = true;
    base.target_to_source = {0.0F, 0.0F, 0.0F, 1.0F};
    base.target_tangents = {-1.0F, 1.0F, 0.5F, -0.5F};
    base.source_tangents = base.target_tangents;
    const auto before = run(base);
    xrfg::HudRotation identity = base;
    identity.helmet_rotate = true;
    require(run(identity) == before, "helmet lock: no rotation does not give 0049's bytes");
    // The pass says whether it drew the rotation: asked and valid yes, not asked or refused no.
    const auto rotated = [&](const xrfg::HudRotation& rotation) {
        bool drawn = true;
        hud_upload(gpu, t.destination.Get(), scene.frame, width * 4U);
        hud_record_readd(gpu, passes, scene, t, rotation, false, &drawn);
        return drawn;
    };
    xrfg::HudRotation refused = identity;
    refused.helmet_to_source = {std::numeric_limits<float>::quiet_NaN(), 0.0F, 0.0F, 1.0F};
    require(rotated(identity) && !rotated(base) && !rotated(refused),
        "helmet lock: the re-add reports the helmet rotation it drew");
    require(run(refused) == before, "helmet lock: a refused rotation is not 0049's bytes");
    const float pi = 3.14159265358979F;
    // A head turning 30 deg/s, the synthetic shown one 72 Hz refresh early.
    const float angle = 30.0F * pi / 180.0F / 72.0F;
    xrfg::HudRotation turned = base;
    turned.helmet_rotate = true;
    turned.helmet_to_source = {0.0F, std::sin(-angle * 0.5F), 0.0F, std::cos(-angle * 0.5F)};
    const auto out = run(turned);
    const auto centroid = [&](UINT from, UINT to) {
        double sum = 0.0, weighted = 0.0;
        for (UINT y = 110; y < 146; ++y) {
            for (UINT x = from; x < to; ++x) {
                const double value = hud_decode(out[(static_cast<std::size_t>(y) * width + x) * 4U + 1U]);
                sum += value;
                weighted += value * (static_cast<double>(x) + 0.5);
            }
        }
        return sum > 0.0 ? weighted / sum : -1.0;
    };
    const double helmet = centroid(100, 210);
    const double collimated = centroid(210, 300);
    double expected = -1.0;
    for (double x = 140.0; x < 180.0; x += 0.001) {
        float su = 0.0F, sv = 0.0F;
        require(xrfg::hud_helmet_rotate_uv(turned, static_cast<float>(x / width), 0.5F, su, sv), "helmet rotate");
        if (su * width >= 160.5F) {
            expected = x;
            break;
        }
    }
    // The display pose yawed +angle from the frame's (the head turned left):
    // the runtime moves the image right by that angle, so the dot is put
    // left of where it was by f (tan(a - angle) - tan a), f = 256 px.
    const double analytic = 256.0 + 256.0 * std::tan(std::atan((160.5 - 256.0) / 256.0) - angle);
    std::cout << "helmet head lock: 30 deg/s over one 72 Hz refresh: helmet dot at " << helmet << " (expected "
              << expected << ", analytic " << analytic << "), collimated dot at " << collimated << " (256.5)\n";
    require(std::abs(helmet - expected) < 0.25, "helmet lock: the helmet dot is not where the rotation takes it");
    require(std::abs(expected - analytic) < 0.05, "helmet lock: the rotation's shift is not the head's angle");
    require(expected < 160.5 - 2.0, "helmet lock: the test's rotation moves the dot left");
    require(std::abs(collimated - 256.5) < 0.05, "helmet lock: the collimated dot moved with the helmet");
}

// DCS Control (0230): the synthesizer end to end (FidelityFX on WARP): a
// still world with a helmet bar (class 2) in both frames, composed with and
// without display poses. Without them the synthetic is 0049's (the counters
// say unlocked); with the eyes' display pose turned from the frames' the bar
// moves by the CPU mapping's amount, nothing else in the image changes, and
// where the bar was the world shows again.
void test_hud_helmet_head_lock_synthesis(Gpu& gpu) {
    HudScene scene;
    scene.width = kHudSynthWidth;
    scene.height = kHudSynthHeight;
    scene.atlas_width = kHudSynthWidth;
    scene.atlas_height = kHudSynthHeight;
    scene.frame.assign(static_cast<std::size_t>(kHudSynthWidth) * kHudSynthHeight * 4U, 255);
    scene.emission.assign(static_cast<std::size_t>(kHudSynthWidth) * kHudSynthHeight * 8U, 0);
    scene.classes.assign(static_cast<std::size_t>(kHudSynthWidth) * kHudSynthHeight, 0);
    std::vector<std::uint8_t> world(scene.frame.size(), 255);
    const auto bar = [](UINT x, UINT y) { return x >= 60 && x < 63 && y >= 34 && y < 62; };
    for (UINT y = 0; y < kHudSynthHeight; ++y) {
        for (UINT x = 0; x < kHudSynthWidth; ++x) {
            const std::size_t at = static_cast<std::size_t>(y) * kHudSynthWidth + x;
            std::array<float, 3> f{};
            for (int ch = 0; ch < 3; ++ch) {
                const double value = 0.45 + 0.25 * std::sin(x * 0.11 + ch) * std::cos(y * 0.09 + 0.5 * ch);
                f[ch] = hud_decode(static_cast<std::uint8_t>(std::clamp(value * 255.0, 0.0, 255.0)));
                world[at * 4U + ch] = hud_encode(f[ch]);
            }
            if (bar(x, y)) {
                std::array<float, 4> e{};
                const std::array<float, 3> green{0.1F, 0.95F, 0.2F};
                for (int ch = 0; ch < 3; ++ch) {
                    const float mixed = 0.1F * f[ch] + 0.9F * green[ch];
                    e[ch] = mixed - f[ch];
                    f[ch] = mixed;
                }
                e[3] = 0.9F;
                for (int ch = 0; ch < 4; ++ch) {
                    const std::uint16_t half = hud_half(e[ch]);
                    std::memcpy(&scene.emission[at * 8U + ch * 2U], &half, 2);
                }
                scene.classes[at] = 2;
            }
            for (int ch = 0; ch < 3; ++ch) {
                scene.frame[at * 4U + ch] = hud_encode(f[ch]);
            }
        }
    }
    std::vector<std::uint8_t> frame(scene.frame);
    frame.insert(frame.end(), scene.frame.begin(), scene.frame.end());
    const auto frames = [&] {
        return std::array<std::shared_ptr<xrfg::D3D12CockpitMaskFrame>, 2>{
            hud_synthesis_frame(gpu, scene, true, 1), hud_synthesis_frame(gpu, scene, true, 2)};
    };
    const auto plain_frames = frames();
    const auto plain = hud_synthesize(gpu, frame, frame, true, plain_frames);
    require(plain_frames[1]->counters->hud_helmet_locked.load() == 0 &&
            plain_frames[1]->counters->hud_helmet_unlocked.load() == 0,
        "helmet lock synthesis: the key off counts nothing (no result=26)");
    // The key on but no pose for the output: re-added as before, counted as such.
    xrfg::D3D12HudDisplayPoses none{};
    none.requested = true;
    const auto none_frames = frames();
    const auto unposed = hud_synthesize(gpu, frame, frame, true, none_frames, false, &none);
    require(unposed.synthetic == plain.synthetic, "helmet lock synthesis: no pose changes the image");
    require(none_frames[1]->counters->hud_helmet_locked.load() == 0 &&
            none_frames[1]->counters->hud_helmet_unlocked.load() == 2,
        "helmet lock synthesis: without poses both views are re-added as before");
    // No rotation (the display pose is the frames'): the same bytes.
    xrfg::D3D12HudDisplayPoses same{};
    same.requested = true;
    same.valid = {true, true};
    const auto same_frames = frames();
    const auto unrotated = hud_synthesize(gpu, frame, frame, true, same_frames, false, &same);
    require(unrotated.synthetic == plain.synthetic, "helmet lock synthesis: the frames' own pose changes the image");
    require(same_frames[1]->counters->hud_helmet_locked.load() == 2,
        "helmet lock synthesis: with poses both views are head-locked");
    // The eyes 4.5 degrees to the left at the synthetic's display time.
    const float pi = 3.14159265358979F;
    const float angle = 4.5F * pi / 180.0F;
    xrfg::D3D12HudDisplayPoses turned{};
    turned.requested = true;
    turned.valid = {true, true};
    for (auto& eye : turned.eyes[0]) {
        eye = {0.0F, std::sin(angle * 0.5F), 0.0F, std::cos(angle * 0.5F)};
    }
    const auto turned_frames = frames();
    const auto locked = hud_synthesize(gpu, frame, frame, true, turned_frames, false, &turned);
    require(locked.current == frame, "helmet lock synthesis: the real frame's copy changed");
    // 0242: two non-zero but equal drags must cancel. Missing R
    // must keep every 0230 byte even for a non-identity synthetic pose.
    auto relative = turned;
    relative.relative = true;
    relative.real = turned.eyes[0];
    const auto aligned = hud_synthesize(gpu, frame, frame, true, frames(), false, &relative);
    require(aligned.synthetic == plain.synthetic && aligned.current == frame, "equal drag must cancel");
    for (auto& q : relative.real) q = {0,0,0,0};
    const auto fallback = hud_synthesize(gpu, frame, frame, true, frames(), false, &relative);
    require(fallback.synthetic == locked.synthetic && fallback.current == locked.current, "invalid R changed 0230 bytes");
    relative.relative = false;
    relative.real = turned.eyes[0];
    const auto disabled = hud_synthesize(gpu, frame, frame, true, frames(), false, &relative);
    require(disabled.synthetic == locked.synthetic && disabled.current == locked.current, "disabled B changed 0230 bytes");
    const auto& counters = *turned_frames[1]->counters;
    const double mean_mdeg = static_cast<double>(counters.hud_helmet_angle_mdeg.load()) / 2.0;
    require(counters.hud_helmet_locked.load() == 2 && std::abs(mean_mdeg - 4500.0) < 2.0 &&
            std::abs(static_cast<double>(counters.hud_helmet_angle_max_mdeg.load()) - 4500.0) < 2.0,
        "helmet lock synthesis: the counters' angle");
    // Where the CPU mapping takes the bar's centre (x 61.5), with the views' tangents.
    xrfg::HudRotation rotation{};
    rotation.helmet_to_source = {0.0F, -std::sin(angle * 0.5F), 0.0F, std::cos(angle * 0.5F)};
    rotation.target_tangents = {std::tan(-0.7F), std::tan(0.7F), std::tan(0.55F), std::tan(-0.55F)};
    rotation.source_tangents = rotation.target_tangents;
    double expected = -1.0;
    for (double x = 40.0; x < 90.0; x += 0.001) {
        float su = 0.0F, sv = 0.0F;
        require(xrfg::hud_helmet_rotate_uv(rotation, static_cast<float>(x / kHudSynthWidth), 0.5F, su, sv),
            "helmet rotate");
        if (su * kHudSynthWidth >= 61.5F) {
            expected = x;
            break;
        }
    }
    // The bar's centroid by its green excess over the world, left eye.
    const auto centroid = [&](const std::vector<std::uint8_t>& image) {
        double sum = 0.0, weighted = 0.0;
        for (UINT y = 38; y < 58; ++y) {
            for (UINT x = 30; x < 100; ++x) {
                const std::size_t at = static_cast<std::size_t>(y) * kHudSynthWidth + x;
                const double excess =
                    std::max(0.0, double(hud_decode(image[at * 4U + 1U])) - double(hud_decode(world[at * 4U + 1U])) - 0.05);
                sum += excess;
                weighted += excess * (static_cast<double>(x) + 0.5);
            }
        }
        return sum > 0.0 ? weighted / sum : -1.0;
    };
    namespace hl = xrfg::helmet_head_lock;
    auto omit = none;
    omit.mode = 5;
    const auto hidden = hud_synthesize(gpu, frame, frame, true, frames(), false, &omit);
    require(centroid(hidden.synthetic) < 0 && hidden.current == frame, "mode 5 left the helmet or changed R");
    for (int fail : {0, 1, -1}) {
        hl::trial.reset();
        hl::fail_reserve_role_for_tests.store(fail);
        auto warm = turned;
        warm.reserve_views = 8;
        const auto tried = hud_synthesize(gpu, frame, frame, true, frames(), false, &warm);
        require(tried.current == locked.current && tried.synthetic == locked.synthetic, "prewarm changed 0230");
        require(hl::trial.failed.load() == (fail >= 0) && hl::trial.ready.load() == (fail < 0 ? 8u : 0u),
            "optional backup failure or readiness");
    }
    hl::trial.reset();
    const double at_plain = centroid(plain.synthetic);
    const double at_locked = centroid(locked.synthetic);
    // Opposite drags, like an early S and late R. +3 minus -1.5 degrees
    // must move the generated bar exactly as far as 0230 at +4.5.
    relative.relative = true;
    for (auto& q : relative.eyes[0]) q = {0, std::sin(angle / 3), 0, std::cos(angle / 3)};
    for (auto& q : relative.real) q = {0, -std::sin(angle / 6), 0, std::cos(angle / 6)};
    const auto split = hud_synthesize(gpu, frame, frame, true, frames(), false, &relative);
    require(std::abs(centroid(split.synthetic) - at_locked) < .02 && split.current == frame,
        "pair-relative early/late sign or real bytes");
    // DCS Control (0274): 3X in a steady 30 deg/s turn, as a pilot sees it: where the headset shows the bar in each
    // of the three images once the compositor has turned each from the submitted pose to the head's at its display.
    // The timing is GitHub #64's package of 2026-12-22 at 90 Hz: the frame's pose is 38 ms old when the symbols are
    // placed, the real frame is shown 57 ms after that pose, the synthetics two and one refreshes before it. Run
    // with a runtime that answers every locate with the pose of the call (Pimax's) and with one that predicts.
    {
        constexpr double kRate = 30.0;    // deg/s, to the left
        constexpr double kPeriod = 100.0 / 9.0; // ms
        constexpr double kCall = 38.0;    // the locates, ms after the submitted pose
        constexpr double kReal = 57.0;    // the real frame shown
        const auto yaw = [&](double ms) {
            const double half = kRate * ms / 1000.0 * pi / 360.0;
            return hl::Quat{0.0F, static_cast<float>(std::sin(half)), 0.0F, static_cast<float>(std::cos(half))};
        };
        const auto both = [](const hl::Quat& q) { return std::array<hl::Quat, 2>{q, q}; };
        const auto run = [&](bool predicts, bool aligned, bool answers, hl::RealSource& source) {
            const auto located = [&](double call, double shown) { return both(yaw(predicts ? shown : call)); };
            hl::HeadTurn head;
            hl::PairEyes pair{};
            const std::array<std::uint32_t, 2> before{hl::periods_before(3, false, 0), hl::periods_before(3, false, 1)};
            for (int step = -3; step <= 0; ++step) {
                const double at = step * 3.0 * kPeriod;
                pair = {};
                pair.valid = {true, true};
                pair.synthetic = {located(at + kCall, at + kReal - 2.0 * kPeriod), located(at + kCall, at + kReal - kPeriod)};
                head.note(7, static_cast<std::int64_t>((at + 1000.0) * 1.0e6), pair.synthetic[0]);
                const auto answer = located(at + kCall, at + kReal);
                if (aligned) {
                    head.align(pair, before, static_cast<std::int64_t>(kPeriod * 1.0e6), answers ? &answer : nullptr);
                }
            }
            source = pair.source;
            xrfg::D3D12HudDisplayPoses poses{};
            poses.requested = true;
            poses.valid = pair.valid;
            poses.relative = pair.source != hl::RealSource::none;
            for (std::size_t eye = 0; eye < 2; ++eye) {
                for (std::size_t output = 0; output < 2; ++output) {
                    const hl::Quat& q = pair.synthetic[output][eye];
                    poses.eyes[output][eye] = {q.x, q.y, q.z, q.w};
                }
                poses.real[eye] = {pair.real[eye].x, pair.real[eye].y, pair.real[eye].z, pair.real[eye].w};
            }
            const auto images = hud_synthesize(gpu, frame, frame, true, frames(), true, &poses);
            require(images.current == frame, "3X pair: the real frame's bytes changed");
            const auto seen = [&](const std::vector<std::uint8_t>& image, double shown) {
                const double x = centroid(image) / kHudSynthWidth * 2.0 - 1.0;
                return -std::atan(x * std::tan(0.7)) * 180.0 / pi - kRate * shown / 1000.0;
            };
            const double real = seen(frame, kReal);
            return std::array<double, 2>{seen(images.synthetic, kReal - 2.0 * kPeriod) - real,
                seen(images.extra, kReal - kPeriod) - real};
        };
        for (const bool predicts : {false, true}) {
            hl::RealSource source{};
            const auto old = run(predicts, false, true, source);
            require(source == hl::RealSource::none && std::abs(old[0]) > 1.0 && std::abs(old[1]) > 1.0,
                "3X pair: 0230 alone no longer shows the double this test is about");
            const auto now = run(predicts, hl::uses_head_turn(3, false), true, source);
            std::cout << "helmet at 3X, 30 deg/s, runtime " << (predicts ? "predicts" : "answers with the current pose")
                      << ": synthetics off their real frame by " << now[0] << " and " << now[1] << " deg (0230 "
                      << old[0] << " and " << old[1] << ")\n";
            require(std::abs(now[0]) < 0.1 && std::abs(now[1]) < 0.1,
                "3X pair: a synthetic's helmet symbols are not where its real frame's are");
            require(source == (predicts ? hl::RealSource::runtime : hl::RealSource::measured), "3X pair: the source");
            const auto refused = run(predicts, true, false, source);
            require(source == hl::RealSource::measured && std::abs(refused[0]) < 0.1 && std::abs(refused[1]) < 0.1,
                "3X pair: no answer for the real frame's time must fall back to the measured turn");
        }
    }
    // Nothing moves but the bar: every pixel away from both places is the same.
    const double shift = expected - 61.5;
    int changed_elsewhere = 0;
    int world_where_it_was = 0;
    for (UINT eye = 0; eye < 2; ++eye) {
        for (UINT y = 0; y < kHudSynthHeight; ++y) {
            for (UINT x = 0; x < kHudSynthWidth; ++x) {
                const std::size_t at = (static_cast<std::size_t>(eye) * kHudSynthHeight + y) * kHudSynthWidth + x;
                const bool near_old = x + 3 >= 60 && x < 66 && y + 3 >= 34 && y < 65;
                const double moved = static_cast<double>(x) - shift;
                const bool near_new = moved + 4.0 >= 60.0 && moved < 67.0 && y + 3 >= 34 && y < 65;
                if (!near_old && !near_new) {
                    changed_elsewhere += std::memcmp(&locked.synthetic[at * 4U], &plain.synthetic[at * 4U], 3) != 0;
                } else if (bar(x, y) && !near_new) {
                    const std::size_t w = static_cast<std::size_t>(y) * kHudSynthWidth + x;
                    for (int ch = 0; ch < 3; ++ch) {
                        world_where_it_was =
                            std::max(world_where_it_was, std::abs(int(locked.synthetic[at * 4U + ch]) - int(world[w * 4U + ch])));
                    }
                }
            }
        }
    }
    std::cout << "helmet head lock synthesis: 4.5 deg head turn: bar at " << at_locked << " (expected " << expected
              << "; without poses " << at_plain << "), " << changed_elsewhere << " pixel(s) changed elsewhere, world "
              << world_where_it_was << " code(s) off where the bar was\n";
    require(std::abs(at_plain - 61.5) < 0.3, "helmet lock synthesis: without poses the bar is where it was");
    require(std::abs(at_locked - expected) < 0.4, "helmet lock synthesis: the bar is not where the head turn takes it");
    require(shift < -4.0, "helmet lock synthesis: a head turned left puts the bar left");
    require(changed_elsewhere == 0, "helmet lock synthesis: pixels away from the bar changed");
    // 0049's cleaning through the half-float delta of a 90 % bar leaves up to
    // ~0.005 linear (the class-1-only test's worst), a few sRGB codes; the bar
    // itself is ~150 codes of green.
    require(world_where_it_was <= 4, "helmet lock synthesis: the bar left a trace where it was");
}

void test_hud_helmet_head_lock(Gpu& gpu) {
    test_hud_helmet_head_lock_math();
    test_hud_helmet_rotation(gpu);
    test_hud_helmet_head_lock_synthesis(gpu);
}

// DCS Control (0230): XRFG_TEST_HUD_HELMET_BENCH=1 (label bench, hardware
// GPU; exit 77 without one): the re-add's GPU time with the helmet rotation
// against 0049's at a Pimax flight's size: one eye image 3200 x 3200, a
// symbology window 1600 x 1400 (the IHADSS / JHMCS union seen in the R96
// grabs), 30 % of its texels symbology (two thirds helmet), collimated
// rotation on in both, additive (two draws). Times printed, nothing required.
int run_hud_helmet_bench() {
    ComPtr<IDXGIFactory4> factory;
    require_hresult(CreateDXGIFactory2(0, IID_PPV_ARGS(factory.GetAddressOf())), "bench: factory");
    ComPtr<IDXGIAdapter1> adapter;
    for (UINT index = 0; factory->EnumAdapters1(index, adapter.ReleaseAndGetAddressOf()) != DXGI_ERROR_NOT_FOUND;
         ++index) {
        DXGI_ADAPTER_DESC1 description{};
        adapter->GetDesc1(&description);
        if ((description.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) == 0) {
            break;
        }
        adapter.Reset();
    }
    if (!adapter) {
        std::cout << "hud helmet bench: no hardware adapter, skipped\n";
        return 77;
    }
    Gpu gpu(adapter.Get());
    constexpr UINT width = 3200, height = 3200;
    const std::array<UINT, 4> window{800, 900, 1600, 1400};
    HudSymbolModel model;
    const HudScene scene = hud_symbol_scene(width, height, window, hud_noise_background, model,
        [](UINT x, UINT y) {
            const UINT h = (x * 7U + y * 13U) % 10U;
            return static_cast<std::uint8_t>(h < 2U ? 2U : (h < 3U ? 1U : 0U));
        });
    HudTextures t = hud_textures(gpu, scene);
    xrfg::D3D12HudSymbologyPasses passes;
    require_hresult(passes.initialize(gpu.device.Get(), 1), "bench: passes");
    D3D12_QUERY_HEAP_DESC heap_description{};
    heap_description.Type = D3D12_QUERY_HEAP_TYPE_TIMESTAMP;
    constexpr UINT kRuns = 64;
    heap_description.Count = kRuns * 2U;
    ComPtr<ID3D12QueryHeap> heap;
    require_hresult(gpu.device->CreateQueryHeap(&heap_description, IID_PPV_ARGS(heap.GetAddressOf())), "bench: heap");
    D3D12_HEAP_PROPERTIES readback_heap{};
    readback_heap.Type = D3D12_HEAP_TYPE_READBACK;
    D3D12_RESOURCE_DESC buffer{};
    buffer.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    buffer.Width = heap_description.Count * sizeof(std::uint64_t);
    buffer.Height = 1;
    buffer.DepthOrArraySize = 1;
    buffer.MipLevels = 1;
    buffer.SampleDesc.Count = 1;
    buffer.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    ComPtr<ID3D12Resource> readback;
    require_hresult(gpu.device->CreateCommittedResource(&readback_heap, D3D12_HEAP_FLAG_NONE, &buffer,
                        D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(readback.GetAddressOf())),
        "bench: readback");
    UINT64 frequency = 0;
    require_hresult(gpu.queue->GetTimestampFrequency(&frequency), "bench: frequency");
    const float angle = 1.0F * 3.14159265358979F / 180.0F;
    const auto time = [&](bool helmet) {
        xrfg::HudRotation rotation{};
        rotation.enabled = true;
        rotation.target_to_source = {0.0F, std::sin(0.3F * angle), 0.0F, std::cos(0.3F * angle)};
        rotation.target_tangents = {-1.2F, 1.2F, 1.2F, -1.2F};
        rotation.source_tangents = rotation.target_tangents;
        rotation.helmet_rotate = helmet;
        rotation.helmet_to_source = {0.0F, std::sin(-0.5F * angle), 0.0F, std::cos(-0.5F * angle)};
        hud_run(gpu, [&](ID3D12GraphicsCommandList* list) {
            const std::array<D3D12_RESOURCE_BARRIER, 2> before{
                hud_transition(t.clean.Get(), D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE),
                hud_transition(t.destination.Get(), D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_RENDER_TARGET)};
            list->ResourceBarrier(2, before.data());
            for (UINT run = 0; run < kRuns; ++run) {
                list->EndQuery(heap.Get(), D3D12_QUERY_TYPE_TIMESTAMP, run * 2U);
                require(passes.record_readd(list, 0, run % xrfg::D3D12HudSymbologyPasses::kCallsPerSlot,
                            t.destination.Get(), DXGI_FORMAT_R8G8B8A8_UNORM_SRGB, 0, {0, 0, width, height}, scene.eye,
                            t.emission.Get(), t.classes.Get(), t.clean.Get(), rotation, false),
                    "bench: re-add");
                list->EndQuery(heap.Get(), D3D12_QUERY_TYPE_TIMESTAMP, run * 2U + 1U);
            }
            list->ResolveQueryData(heap.Get(), D3D12_QUERY_TYPE_TIMESTAMP, 0, kRuns * 2U, readback.Get(), 0);
            const std::array<D3D12_RESOURCE_BARRIER, 2> after{
                hud_transition(t.clean.Get(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COMMON),
                hud_transition(t.destination.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_COMMON)};
            list->ResourceBarrier(2, after.data());
        });
        std::uint64_t* stamps = nullptr;
        require_hresult(readback->Map(0, nullptr, reinterpret_cast<void**>(&stamps)), "bench: map");
        std::vector<double> us;
        for (UINT run = 4; run < kRuns; ++run) { // the first few warm up
            us.push_back(static_cast<double>(stamps[run * 2U + 1U] - stamps[run * 2U]) * 1e6 /
                static_cast<double>(frequency));
        }
        readback->Unmap(0, nullptr);
        std::sort(us.begin(), us.end());
        return std::array<double, 2>{us[us.size() / 2U], us[us.size() * 9U / 10U]};
    };
    for (int round = 0; round < 3; ++round) {
        const auto off = time(false);
        const auto on = time(true);
        std::cout << "hud helmet bench round " << round + 1 << ": re-add of one eye (3200^2, window 1600x1400) "
                  << "median " << off[0] << " us (p90 " << off[1] << ") without the helmet rotation, " << on[0]
                  << " us (p90 " << on[1] << ") with it: " << on[0] - off[0] << " us\n";
    }
    return 0;
}

void test_hud_symbology(Gpu& gpu) {
    test_hud_alpha_latch(); // DCS Control (0054)
    test_hud_nearest_frame();
    test_hud_pairing_and_copies(gpu);
    test_hud_held_set(gpu);
    test_hud_removal_readd(gpu);
    test_hud_shifted_background(gpu);
    test_hud_focus_mapping(gpu);
    test_hud_collimated_rotation(gpu);
    test_hud_mask_overlay_dilation(gpu);
    test_hud_synthesis(gpu);
    test_hud_capture(gpu); // DCS Control (0053)
    test_hud_alpha_synthesis(gpu); // DCS Control (0054)
    test_hud_class1_only(gpu);
    test_hud_allocations(gpu);
    test_hud_in_place(gpu); // DCS Control (0055)
    test_hud_clean_window_vram(gpu);
    test_hud_two_layers(gpu); // foveated layers, round 4
    test_hud_helmet_head_lock(gpu); // DCS Control (0230)
}
