// Vexel frame generation (Xbox): one generated frame between every two game frames.
#pragma once

#include <vkutil/objects.h>

#include <array>
#include <atomic>
#include <chrono>
#include <vector>

namespace renderer::vulkan {

class ScreenRenderer;

// Set by the Vexel app before a game boots
extern std::atomic<bool> vexel_frame_generation;
// FSR RCAS sharpening in stops (0 = sharpest)
extern std::atomic<float> vexel_fsr_sharpening;

class FrameGenerator {
public:
    explicit FrameGenerator(ScreenRenderer &screen);
    ~FrameGenerator();

    // Called with the command buffer of a finished frame, after its render pass ended.
    // Copies the frame (still in present layout) so it can be interpolated against the next one.
    void capture(vk::CommandBuffer cmd, vk::Image swapchain_image);

    // Whether to show a generated frame before the frame that was just captured
    bool should_generate();

    // Acquires a swapchain image, builds the in-between frame into it and presents it.
    void present_generated();

    void reset();

private:
    bool ensure_resources();
    void destroy_resources();

    ScreenRenderer &screen;
    bool ready = false;
    bool failed = false;
    vk::Extent2D size{};

    std::array<vkutil::Image, 2> history;
    int cur = 0; // history index of the newest frame
    int captured = 0; // frames captured since the last reset
    vkutil::Image motion;
    vkutil::Image output;

    vk::ShaderModule motion_shader;
    vk::ShaderModule interp_shader;
    vk::DescriptorSetLayout set_layout;
    vk::DescriptorPool pool;
    std::array<vk::DescriptorSet, 2> sets{}; // [k] reads prev = history[k ^ 1], cur = history[k]
    vk::PipelineLayout pipeline_layout;
    vk::Pipeline motion_pipeline;
    vk::Pipeline interp_pipeline;
    vk::Sampler sampler;

    std::array<vk::CommandBuffer, 2> cmds{};
    std::array<vk::Fence, 2> fences{};
    int slot = 0;
    std::vector<vk::Semaphore> acquire_semaphores;
    std::vector<vk::Semaphore> ready_semaphores;
    uint32_t acquire_index = 0;

    // pacing: average time between game frames
    std::chrono::steady_clock::time_point last_frame{};
    double avg_interval_ms = 16.7;
};

} // namespace renderer::vulkan
