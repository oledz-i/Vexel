#include "gpu.h"

namespace vexel {

static Gpu g_gpu;
Gpu &gpu() { return g_gpu; }

#define VX_CHECK(x)                                              \
    do {                                                         \
        HRESULT hr_ = (x);                                       \
        if (FAILED(hr_)) {                                       \
            vexel::log("D3D12 error 0x%08X at %s", (unsigned)hr_, #x); \
            return false;                                        \
        }                                                        \
    } while (0)

bool Gpu::init(winrt::Windows::UI::Core::CoreWindow const &window) {
    VX_CHECK(CreateDXGIFactory2(0, IID_PPV_ARGS(&factory_)));

    // Pick the first hardware adapter that does D3D12
    ComPtr<IDXGIAdapter1> adapter;
    for (UINT i = 0; factory_->EnumAdapters1(i, &adapter) != DXGI_ERROR_NOT_FOUND; ++i) {
        DXGI_ADAPTER_DESC1 desc{};
        adapter->GetDesc1(&desc);
        if (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) {
            adapter.Reset();
            continue;
        }
        if (SUCCEEDED(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device_)))) {
            adapter_name_ = narrow(desc.Description);
            break;
        }
        adapter.Reset();
    }
    if (!device_)
        VX_CHECK(D3D12CreateDevice(nullptr, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device_)));
    log("GPU: %s", adapter_name_.c_str());

    D3D12_COMMAND_QUEUE_DESC qd{};
    qd.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    VX_CHECK(device_->CreateCommandQueue(&qd, IID_PPV_ARGS(&queue_)));
    VX_CHECK(device_->CreateCommandQueue(&qd, IID_PPV_ARGS(&copy_queue_)));

    auto bounds = window.Bounds();
    float dpi = winrt::Windows::Graphics::Display::DisplayInformation::GetForCurrentView().LogicalDpi();
    width_ = std::max<uint32_t>(1, (uint32_t)std::lround(bounds.Width * dpi / 96.f));
    height_ = std::max<uint32_t>(1, (uint32_t)std::lround(bounds.Height * dpi / 96.f));

    window_ = window;
    if (!create_swapchain())
        return false;

    D3D12_DESCRIPTOR_HEAP_DESC rd{};
    rd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
    rd.NumDescriptors = kFrames;
    VX_CHECK(device_->CreateDescriptorHeap(&rd, IID_PPV_ARGS(&rtv_heap_)));
    rtv_size_ = device_->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);

    D3D12_DESCRIPTOR_HEAP_DESC hd{};
    hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
    hd.NumDescriptors = kSrvCount;
    hd.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
    VX_CHECK(device_->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&srv_heap_)));
    srv_size_ = device_->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    for (uint32_t i = kSrvCount; i-- > 0;)
        srv_free_.push_back(i);

    for (int i = 0; i < kFrames; ++i)
        VX_CHECK(device_->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocators_[i])));
    VX_CHECK(device_->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocators_[0].Get(), nullptr, IID_PPV_ARGS(&list_)));
    list_->Close();

    VX_CHECK(device_->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence_)));
    fence_event_ = CreateEventEx(nullptr, nullptr, 0, EVENT_ALL_ACCESS);

    VX_CHECK(device_->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&upload_alloc_)));
    VX_CHECK(device_->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, upload_alloc_.Get(), nullptr, IID_PPV_ARGS(&upload_list_)));
    upload_list_->Close();
    VX_CHECK(device_->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&upload_fence_)));
    upload_event_ = CreateEventEx(nullptr, nullptr, 0, EVENT_ALL_ACCESS);

    create_targets();
    return true;
}

bool Gpu::create_swapchain() {
    DXGI_SWAP_CHAIN_DESC1 sd{};
    sd.Width = width_;
    sd.Height = height_;
    sd.Format = kFormat;
    sd.SampleDesc.Count = 1;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.BufferCount = kFrames;
    sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    sd.Scaling = DXGI_SCALING_STRETCH;
    sd.AlphaMode = DXGI_ALPHA_MODE_IGNORE;
    ComPtr<IDXGISwapChain1> sc1;
    HRESULT hr = factory_->CreateSwapChainForCoreWindow(queue_.Get(), winrt::get_unknown(window_), &sd, nullptr, &sc1);
    if (FAILED(hr) && (width_ > 1920 || height_ > 1080)) {
        log("CreateSwapChainForCoreWindow %ux%u failed 0x%08X, trying 1920x1080", width_, height_, (unsigned)hr);
        width_ = sd.Width = 1920;
        height_ = sd.Height = 1080;
        hr = factory_->CreateSwapChainForCoreWindow(queue_.Get(), winrt::get_unknown(window_), &sd, nullptr, &sc1);
    }
    if (FAILED(hr)) {
        log("CreateSwapChainForCoreWindow failed 0x%08X", (unsigned)hr);
        return false;
    }
    sc1.As(&swapchain_);
    return true;
}

void Gpu::release_swapchain() {
    if (!swapchain_)
        return;
    wait_idle();
    destroy_targets();
    swapchain_.Reset();
    log("App swapchain released for the game");
}

bool Gpu::restore_swapchain() {
    if (swapchain_)
        return true;
    wait_idle();
    // The window may still be held by the game's swapchain for a moment after it stops
    for (int attempt = 0; attempt < 20; ++attempt) {
        if (create_swapchain()) {
            create_targets();
            log("App swapchain restored");
            return true;
        }
        Sleep(50);
    }
    return false;
}

void Gpu::create_targets() {
    D3D12_CPU_DESCRIPTOR_HANDLE h = rtv_heap_->GetCPUDescriptorHandleForHeapStart();
    for (int i = 0; i < kFrames; ++i) {
        swapchain_->GetBuffer(i, IID_PPV_ARGS(&targets_[i]));
        device_->CreateRenderTargetView(targets_[i].Get(), nullptr, h);
        h.ptr += rtv_size_;
    }
    frame_index_ = swapchain_->GetCurrentBackBufferIndex();
}

void Gpu::destroy_targets() {
    for (auto &t : targets_)
        t.Reset();
}

void Gpu::resize(uint32_t width, uint32_t height) {
    if (!swapchain_ || width == 0 || height == 0 || (width == width_ && height == height_))
        return;
    wait_idle();
    destroy_targets();
    width_ = width;
    height_ = height;
    swapchain_->ResizeBuffers(kFrames, width_, height_, kFormat, 0);
    create_targets();
}

void Gpu::wait_idle() {
    if (!queue_)
        return;
    uint64_t v = next_fence_++;
    queue_->Signal(fence_.Get(), v);
    if (fence_->GetCompletedValue() < v) {
        fence_->SetEventOnCompletion(v, fence_event_);
        WaitForSingleObjectEx(fence_event_, INFINITE, FALSE);
    }
    flush_deferred_frees();
}

ID3D12GraphicsCommandList *Gpu::begin_frame(const float clear[4]) {
    if (!swapchain_)
        return nullptr;
    frame_index_ = swapchain_->GetCurrentBackBufferIndex();
    if (fence_->GetCompletedValue() < fence_values_[frame_index_]) {
        fence_->SetEventOnCompletion(fence_values_[frame_index_], fence_event_);
        WaitForSingleObjectEx(fence_event_, INFINITE, FALSE);
    }
    flush_deferred_frees();

    allocators_[frame_index_]->Reset();
    list_->Reset(allocators_[frame_index_].Get(), nullptr);

    D3D12_RESOURCE_BARRIER b{};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition.pResource = targets_[frame_index_].Get();
    b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    b.Transition.StateBefore = D3D12_RESOURCE_STATE_PRESENT;
    b.Transition.StateAfter = D3D12_RESOURCE_STATE_RENDER_TARGET;
    list_->ResourceBarrier(1, &b);

    D3D12_CPU_DESCRIPTOR_HANDLE rtv = rtv_heap_->GetCPUDescriptorHandleForHeapStart();
    rtv.ptr += (SIZE_T)frame_index_ * rtv_size_;
    list_->ClearRenderTargetView(rtv, clear, 0, nullptr);
    list_->OMSetRenderTargets(1, &rtv, FALSE, nullptr);
    D3D12_VIEWPORT vp{0, 0, (float)width_, (float)height_, 0, 1};
    D3D12_RECT sc{0, 0, (LONG)width_, (LONG)height_};
    list_->RSSetViewports(1, &vp);
    list_->RSSetScissorRects(1, &sc);
    ID3D12DescriptorHeap *heaps[] = {srv_heap_.Get()};
    list_->SetDescriptorHeaps(1, heaps);
    return list_.Get();
}

void Gpu::end_frame(bool vsync) {
    if (!swapchain_)
        return;
    D3D12_RESOURCE_BARRIER b{};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition.pResource = targets_[frame_index_].Get();
    b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    b.Transition.StateBefore = D3D12_RESOURCE_STATE_RENDER_TARGET;
    b.Transition.StateAfter = D3D12_RESOURCE_STATE_PRESENT;
    list_->ResourceBarrier(1, &b);
    list_->Close();
    ID3D12CommandList *lists[] = {list_.Get()};
    queue_->ExecuteCommandLists(1, lists);
    swapchain_->Present(vsync ? 1 : 0, 0);
    uint64_t v = next_fence_++;
    queue_->Signal(fence_.Get(), v);
    fence_values_[frame_index_] = v;
}

void Gpu::alloc_srv(D3D12_CPU_DESCRIPTOR_HANDLE *cpu, D3D12_GPU_DESCRIPTOR_HANDLE *gpuh) {
    std::lock_guard<std::mutex> lock(srv_mutex_);
    uint32_t idx = 0;
    if (!srv_free_.empty()) {
        idx = srv_free_.back();
        srv_free_.pop_back();
    } else {
        log("Out of texture descriptors");
    }
    cpu->ptr = srv_heap_->GetCPUDescriptorHandleForHeapStart().ptr + (SIZE_T)idx * srv_size_;
    gpuh->ptr = srv_heap_->GetGPUDescriptorHandleForHeapStart().ptr + (UINT64)idx * srv_size_;
}

void Gpu::free_srv(D3D12_CPU_DESCRIPTOR_HANDLE cpu) {
    std::lock_guard<std::mutex> lock(srv_mutex_);
    uint32_t idx = (uint32_t)((cpu.ptr - srv_heap_->GetCPUDescriptorHandleForHeapStart().ptr) / srv_size_);
    srv_free_.push_back(idx);
}

TexturePtr Gpu::create_texture_rgba(const uint8_t *pixels, int width, int height) {
    if (!device_ || !pixels || width <= 0 || height <= 0)
        return nullptr;
    auto tex = TexturePtr(new Texture, [](Texture *t) { gpu().release_texture(*t); delete t; });
    tex->width = width;
    tex->height = height;

    D3D12_HEAP_PROPERTIES hp{};
    hp.Type = D3D12_HEAP_TYPE_DEFAULT;
    D3D12_RESOURCE_DESC rd{};
    rd.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    rd.Width = (UINT64)width;
    rd.Height = (UINT)height;
    rd.DepthOrArraySize = 1;
    rd.MipLevels = 1;
    rd.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    rd.SampleDesc.Count = 1;
    if (FAILED(device_->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&tex->resource))))
        return nullptr;

    UINT64 upload_size = 0;
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT fp{};
    UINT rows = 0;
    UINT64 row_size = 0;
    device_->GetCopyableFootprints(&rd, 0, 1, 0, &fp, &rows, &row_size, &upload_size);

    D3D12_HEAP_PROPERTIES up{};
    up.Type = D3D12_HEAP_TYPE_UPLOAD;
    D3D12_RESOURCE_DESC bd{};
    bd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    bd.Width = upload_size;
    bd.Height = 1;
    bd.DepthOrArraySize = 1;
    bd.MipLevels = 1;
    bd.SampleDesc.Count = 1;
    bd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    ComPtr<ID3D12Resource> upload;
    if (FAILED(device_->CreateCommittedResource(&up, D3D12_HEAP_FLAG_NONE, &bd, D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&upload))))
        return nullptr;
    uint8_t *mapped = nullptr;
    D3D12_RANGE none{0, 0};
    upload->Map(0, &none, (void **)&mapped);
    for (UINT y = 0; y < rows; ++y)
        memcpy(mapped + fp.Offset + (size_t)y * fp.Footprint.RowPitch, pixels + (size_t)y * width * 4, (size_t)width * 4);
    upload->Unmap(0, nullptr);

    {
        std::lock_guard<std::mutex> lock(upload_mutex_);
        upload_alloc_->Reset();
        upload_list_->Reset(upload_alloc_.Get(), nullptr);
        D3D12_TEXTURE_COPY_LOCATION dst{};
        dst.pResource = tex->resource.Get();
        dst.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        D3D12_TEXTURE_COPY_LOCATION src{};
        src.pResource = upload.Get();
        src.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        src.PlacedFootprint = fp;
        upload_list_->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
        D3D12_RESOURCE_BARRIER b{};
        b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        b.Transition.pResource = tex->resource.Get();
        b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        b.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST;
        b.Transition.StateAfter = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
        upload_list_->ResourceBarrier(1, &b);
        upload_list_->Close();
        ID3D12CommandList *lists[] = {upload_list_.Get()};
        copy_queue_->ExecuteCommandLists(1, lists);
        uint64_t v = ++upload_value_;
        copy_queue_->Signal(upload_fence_.Get(), v);
        if (upload_fence_->GetCompletedValue() < v) {
            upload_fence_->SetEventOnCompletion(v, upload_event_);
            WaitForSingleObjectEx(upload_event_, INFINITE, FALSE);
        }
    }

    alloc_srv(&tex->cpu, &tex->gpu);
    D3D12_SHADER_RESOURCE_VIEW_DESC sv{};
    sv.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    sv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    sv.Texture2D.MipLevels = 1;
    device_->CreateShaderResourceView(tex->resource.Get(), &sv, tex->cpu);
    return tex;
}

void Gpu::release_texture(Texture &tex) {
    if (!tex.resource)
        return;
    std::lock_guard<std::mutex> lock(free_mutex_);
    deferred_.push_back({next_fence_, tex.resource, tex.cpu});
    tex.resource.Reset();
}

void Gpu::flush_deferred_frees() {
    std::lock_guard<std::mutex> lock(free_mutex_);
    uint64_t done = fence_->GetCompletedValue();
    for (size_t i = 0; i < deferred_.size();) {
        if (deferred_[i].fence <= done) {
            if (deferred_[i].cpu.ptr)
                free_srv(deferred_[i].cpu);
            deferred_[i] = deferred_.back();
            deferred_.pop_back();
        } else {
            ++i;
        }
    }
}

void Gpu::shutdown() {
    wait_idle();
    destroy_targets();
    if (fence_event_)
        CloseHandle(fence_event_);
    if (upload_event_)
        CloseHandle(upload_event_);
}

} // namespace vexel
