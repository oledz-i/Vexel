#pragma once
#include "pch.h"

namespace vexel {

// A GPU texture usable by the UI (ImTextureID = GPU descriptor handle).
struct Texture {
    ComPtr<ID3D12Resource> resource;
    D3D12_CPU_DESCRIPTOR_HANDLE cpu{};
    D3D12_GPU_DESCRIPTOR_HANDLE gpu{};
    int width = 0, height = 0;
    uint64_t id() const { return gpu.ptr; }
};
using TexturePtr = std::shared_ptr<Texture>;

class Gpu {
public:
    static constexpr int kFrames = 3;
    static constexpr DXGI_FORMAT kFormat = DXGI_FORMAT_R8G8B8A8_UNORM;

    bool init(winrt::Windows::UI::Core::CoreWindow const &window);
    void resize(uint32_t width, uint32_t height);
    // A game's Vulkan (Dozen) swapchain takes over the window while it runs
    void release_swapchain();
    bool restore_swapchain();
    bool has_swapchain() const { return swapchain_ != nullptr; }
    void shutdown();

    // Frame
    ID3D12GraphicsCommandList *begin_frame(const float clear[4]);
    void end_frame(bool vsync);
    void wait_idle();

    // Textures (thread safe: may be called from worker threads)
    TexturePtr create_texture_rgba(const uint8_t *pixels, int width, int height);
    void release_texture(Texture &tex);

    // Descriptor heap shared with ImGui
    ID3D12DescriptorHeap *srv_heap() const { return srv_heap_.Get(); }
    void alloc_srv(D3D12_CPU_DESCRIPTOR_HANDLE *cpu, D3D12_GPU_DESCRIPTOR_HANDLE *gpu);
    void free_srv(D3D12_CPU_DESCRIPTOR_HANDLE cpu);

    ID3D12Device *device() const { return device_.Get(); }
    ID3D12CommandQueue *queue() const { return queue_.Get(); }
    uint32_t width() const { return width_; }
    uint32_t height() const { return height_; }
    std::string adapter_name() const { return adapter_name_; }

private:
    bool create_swapchain();
    void create_targets();
    void destroy_targets();
    void flush_deferred_frees();

    ComPtr<IDXGIFactory4> factory_;
    ComPtr<ID3D12Device> device_;
    ComPtr<ID3D12CommandQueue> queue_;
    ComPtr<IDXGISwapChain3> swapchain_;
    ComPtr<ID3D12DescriptorHeap> rtv_heap_;
    ComPtr<ID3D12DescriptorHeap> srv_heap_;
    ComPtr<ID3D12Resource> targets_[kFrames];
    ComPtr<ID3D12CommandAllocator> allocators_[kFrames];
    ComPtr<ID3D12GraphicsCommandList> list_;
    ComPtr<ID3D12Fence> fence_;
    HANDLE fence_event_ = nullptr;
    uint64_t fence_values_[kFrames] = {};
    uint64_t next_fence_ = 1;
    uint32_t frame_index_ = 0;
    uint32_t width_ = 0, height_ = 0;
    UINT rtv_size_ = 0, srv_size_ = 0;
    std::string adapter_name_;
    winrt::Windows::UI::Core::CoreWindow window_{nullptr};

    // SRV allocator
    std::mutex srv_mutex_;
    std::vector<uint32_t> srv_free_;
    static constexpr uint32_t kSrvCount = 4096;

    // Upload path for textures (own queue so worker threads don't touch the frame list)
    std::mutex upload_mutex_;
    ComPtr<ID3D12CommandQueue> copy_queue_;
    ComPtr<ID3D12CommandAllocator> upload_alloc_;
    ComPtr<ID3D12GraphicsCommandList> upload_list_;
    ComPtr<ID3D12Fence> upload_fence_;
    uint64_t upload_value_ = 0;
    HANDLE upload_event_ = nullptr;

    // Textures freed by the UI wait until the GPU is done with them
    std::mutex free_mutex_;
    struct Deferred {
        uint64_t fence;
        ComPtr<ID3D12Resource> res;
        D3D12_CPU_DESCRIPTOR_HANDLE cpu;
    };
    std::vector<Deferred> deferred_;
};

Gpu &gpu();

} // namespace vexel
