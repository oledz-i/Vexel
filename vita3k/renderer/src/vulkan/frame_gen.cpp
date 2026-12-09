// Vexel frame generation (Xbox).
//
// Each finished game frame is copied into a history image. When the game runs at
// half the display rate or less, a frame halfway between the previous and the new
// one is built (block motion search + motion-compensated blend) and presented
// before the new frame, so a 30 fps game is shown at 60.
#include <renderer/vulkan/frame_gen.h>

#include <renderer/vulkan/screen_renderer.h>
#include <renderer/vulkan/state.h>

#include <util/log.h>
#include <vkutil/vkutil.h>

namespace renderer::vulkan {

std::atomic<bool> vexel_frame_generation{ true };
std::atomic<float> vexel_fsr_sharpening{ 0.2f };

namespace {
struct FgParams {
    int32_t size[2];
    int32_t blocks[2];
};
constexpr uint32_t kBlock = 16;
constexpr uint64_t kWait = 1'000'000'000ull; // 1 s
} // namespace

FrameGenerator::FrameGenerator(ScreenRenderer &screen)
    : screen(screen) {}

FrameGenerator::~FrameGenerator() {
    destroy_resources();
}

void FrameGenerator::destroy_resources() {
    if (!ready)
        return;
    vk::Device device = screen.state.device;
    device.waitIdle();
    for (auto &h : history)
        h.destroy();
    motion.destroy();
    output.destroy();
    device.destroy(motion_pipeline);
    device.destroy(interp_pipeline);
    device.destroy(pipeline_layout);
    device.destroy(pool);
    device.destroy(set_layout);
    device.destroy(motion_shader);
    device.destroy(interp_shader);
    device.destroy(sampler);
    for (auto f : fences)
        device.destroy(f);
    for (auto s : acquire_semaphores)
        device.destroy(s);
    for (auto s : ready_semaphores)
        device.destroy(s);
    acquire_semaphores.clear();
    ready_semaphores.clear();
    device.freeCommandBuffers(screen.state.general_command_pool, cmds);
    ready = false;
}

void FrameGenerator::reset() {
    captured = 0;
}

bool FrameGenerator::ensure_resources() {
    if (failed)
        return false;
    if (ready && size == screen.extent && ready_semaphores.size() == screen.swapchain_size)
        return true;
    destroy_resources();
    size = screen.extent;
    captured = 0;

    try {
        vk::Device device = screen.state.device;
        const fs::path shaders = screen.state.static_assets / "shaders-builtin/vulkan";
        motion_shader = vkutil::load_shader(device, shaders / "vexel_fg_motion.comp.spv");
        interp_shader = vkutil::load_shader(device, shaders / "vexel_fg_interp.comp.spv");
        if (!motion_shader || !interp_shader) {
            LOG_ERROR("Frame generation: shaders missing, turning it off");
            failed = true;
            return false;
        }

        for (auto &h : history) {
            h.width = size.width;
            h.height = size.height;
            h.format = vk::Format::eR8G8B8A8Unorm;
            h.init_image(vk::ImageUsageFlagBits::eSampled | vk::ImageUsageFlagBits::eTransferDst);
        }
        const uint32_t bw = (size.width + kBlock - 1) / kBlock, bh = (size.height + kBlock - 1) / kBlock;
        motion.width = bw;
        motion.height = bh;
        motion.format = vk::Format::eR16G16Sfloat;
        motion.init_image(vk::ImageUsageFlagBits::eStorage);
        output.width = size.width;
        output.height = size.height;
        output.format = vk::Format::eR8G8B8A8Unorm;
        output.init_image(vk::ImageUsageFlagBits::eStorage | vk::ImageUsageFlagBits::eTransferSrc);

        sampler = device.createSampler(vk::SamplerCreateInfo{
            .magFilter = vk::Filter::eLinear,
            .minFilter = vk::Filter::eLinear,
            .addressModeU = vk::SamplerAddressMode::eClampToEdge,
            .addressModeV = vk::SamplerAddressMode::eClampToEdge,
            .addressModeW = vk::SamplerAddressMode::eClampToEdge });

        std::array<vk::DescriptorSetLayoutBinding, 4> bindings = {
            vk::DescriptorSetLayoutBinding{ .binding = 0, .descriptorType = vk::DescriptorType::eCombinedImageSampler, .descriptorCount = 1, .stageFlags = vk::ShaderStageFlagBits::eCompute },
            vk::DescriptorSetLayoutBinding{ .binding = 1, .descriptorType = vk::DescriptorType::eCombinedImageSampler, .descriptorCount = 1, .stageFlags = vk::ShaderStageFlagBits::eCompute },
            vk::DescriptorSetLayoutBinding{ .binding = 2, .descriptorType = vk::DescriptorType::eStorageImage, .descriptorCount = 1, .stageFlags = vk::ShaderStageFlagBits::eCompute },
            vk::DescriptorSetLayoutBinding{ .binding = 3, .descriptorType = vk::DescriptorType::eStorageImage, .descriptorCount = 1, .stageFlags = vk::ShaderStageFlagBits::eCompute },
        };
        vk::DescriptorSetLayoutCreateInfo layout_info{};
        layout_info.setBindings(bindings);
        set_layout = device.createDescriptorSetLayout(layout_info);

        std::array<vk::DescriptorPoolSize, 2> pool_sizes = {
            vk::DescriptorPoolSize{ vk::DescriptorType::eCombinedImageSampler, 4 },
            vk::DescriptorPoolSize{ vk::DescriptorType::eStorageImage, 4 },
        };
        vk::DescriptorPoolCreateInfo pool_info{ .maxSets = 2 };
        pool_info.setPoolSizes(pool_sizes);
        pool = device.createDescriptorPool(pool_info);
        std::array<vk::DescriptorSetLayout, 2> layouts = { set_layout, set_layout };
        vk::DescriptorSetAllocateInfo alloc_info{ .descriptorPool = pool };
        alloc_info.setSetLayouts(layouts);
        auto allocated = device.allocateDescriptorSets(alloc_info);
        sets = { allocated[0], allocated[1] };

        for (int k = 0; k < 2; ++k) {
            vk::DescriptorImageInfo prev_info{ .sampler = sampler, .imageView = history[k ^ 1].view, .imageLayout = vk::ImageLayout::eShaderReadOnlyOptimal };
            vk::DescriptorImageInfo cur_info{ .sampler = sampler, .imageView = history[k].view, .imageLayout = vk::ImageLayout::eShaderReadOnlyOptimal };
            vk::DescriptorImageInfo motion_info{ .imageView = motion.view, .imageLayout = vk::ImageLayout::eGeneral };
            vk::DescriptorImageInfo out_info{ .imageView = output.view, .imageLayout = vk::ImageLayout::eGeneral };
            std::array<vk::WriteDescriptorSet, 4> writes{};
            writes[0].setDstSet(sets[k]).setDstBinding(0).setDescriptorType(vk::DescriptorType::eCombinedImageSampler).setImageInfo(prev_info);
            writes[1].setDstSet(sets[k]).setDstBinding(1).setDescriptorType(vk::DescriptorType::eCombinedImageSampler).setImageInfo(cur_info);
            writes[2].setDstSet(sets[k]).setDstBinding(2).setDescriptorType(vk::DescriptorType::eStorageImage).setImageInfo(motion_info);
            writes[3].setDstSet(sets[k]).setDstBinding(3).setDescriptorType(vk::DescriptorType::eStorageImage).setImageInfo(out_info);
            device.updateDescriptorSets(writes, {});
        }

        vk::PushConstantRange push{ .stageFlags = vk::ShaderStageFlagBits::eCompute, .offset = 0, .size = sizeof(FgParams) };
        vk::PipelineLayoutCreateInfo pl_info{};
        pl_info.setSetLayouts(set_layout).setPushConstantRanges(push);
        pipeline_layout = device.createPipelineLayout(pl_info);

        vk::ComputePipelineCreateInfo cp{
            .stage = { .stage = vk::ShaderStageFlagBits::eCompute, .module = motion_shader, .pName = "main" },
            .layout = pipeline_layout
        };
        motion_pipeline = device.createComputePipeline(nullptr, cp).value;
        cp.stage.module = interp_shader;
        interp_pipeline = device.createComputePipeline(nullptr, cp).value;

        vk::CommandBufferAllocateInfo cmd_info{ .commandPool = screen.state.general_command_pool, .level = vk::CommandBufferLevel::ePrimary, .commandBufferCount = 2 };
        auto allocated_cmds = device.allocateCommandBuffers(cmd_info);
        cmds = { allocated_cmds[0], allocated_cmds[1] };
        for (auto &f : fences)
            f = device.createFence(vk::FenceCreateInfo{ .flags = vk::FenceCreateFlagBits::eSignaled });
        acquire_semaphores.resize(screen.swapchain_size + 1);
        for (auto &s : acquire_semaphores)
            s = device.createSemaphore({});
        ready_semaphores.resize(screen.swapchain_size);
        for (auto &s : ready_semaphores)
            s = device.createSemaphore({});
    } catch (const std::exception &e) {
        LOG_ERROR("Frame generation could not start: {}", e.what());
        failed = true;
        return false;
    }
    ready = true;
    LOG_INFO("Frame generation ready at {}x{}", size.width, size.height);
    return true;
}

void FrameGenerator::capture(vk::CommandBuffer cmd, vk::Image swapchain_image) {
    // pacing: measure the time between game frames
    const auto now = std::chrono::steady_clock::now();
    if (last_frame.time_since_epoch().count() != 0) {
        const double ms = std::chrono::duration<double, std::milli>(now - last_frame).count();
        if (ms < 250.0)
            avg_interval_ms = avg_interval_ms * 0.85 + ms * 0.15;
    }
    last_frame = now;

    if (!vexel_frame_generation || !ensure_resources())
        return;

    cur ^= 1;
    vkutil::Image &dst = history[cur];

    // swapchain image: present -> transfer src
    vk::ImageMemoryBarrier to_src{
        .srcAccessMask = vk::AccessFlagBits::eColorAttachmentWrite,
        .dstAccessMask = vk::AccessFlagBits::eTransferRead,
        .oldLayout = vk::ImageLayout::ePresentSrcKHR,
        .newLayout = vk::ImageLayout::eTransferSrcOptimal,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .image = swapchain_image,
        .subresourceRange = vkutil::color_subresource_range
    };
    cmd.pipelineBarrier(vk::PipelineStageFlagBits::eColorAttachmentOutput, vk::PipelineStageFlagBits::eTransfer, {}, {}, {}, to_src);
    dst.transition_to_discard(cmd, vkutil::ImageLayout::TransferDst);

    const vk::ImageSubresourceLayers layers{ .aspectMask = vk::ImageAspectFlagBits::eColor, .mipLevel = 0, .baseArrayLayer = 0, .layerCount = 1 };
    vk::ImageBlit blit{};
    blit.srcSubresource = layers;
    blit.srcOffsets[1] = vk::Offset3D{ static_cast<int32_t>(size.width), static_cast<int32_t>(size.height), 1 };
    blit.dstSubresource = layers;
    blit.dstOffsets[1] = blit.srcOffsets[1];
    cmd.blitImage(swapchain_image, vk::ImageLayout::eTransferSrcOptimal, dst.image, vk::ImageLayout::eTransferDstOptimal, blit, vk::Filter::eNearest);

    dst.transition_to(cmd, vkutil::ImageLayout::SampledImage);
    vk::ImageMemoryBarrier back{
        .srcAccessMask = vk::AccessFlagBits::eTransferRead,
        .dstAccessMask = {},
        .oldLayout = vk::ImageLayout::eTransferSrcOptimal,
        .newLayout = vk::ImageLayout::ePresentSrcKHR,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .image = swapchain_image,
        .subresourceRange = vkutil::color_subresource_range
    };
    cmd.pipelineBarrier(vk::PipelineStageFlagBits::eTransfer, vk::PipelineStageFlagBits::eBottomOfPipe, {}, {}, {}, back);
    captured++;
}

bool FrameGenerator::should_generate() {
    if (!vexel_frame_generation || !ready || captured < 2)
        return false;
    // Only with v-sync (FIFO) and when the game runs at half the display rate or less:
    // at full rate there's nothing to fill in, and an extra present would slow the game down.
    if (screen.present_mode != vk::PresentModeKHR::eFifo)
        return false;
    return avg_interval_ms > 23.0;
}

void FrameGenerator::present_generated() {
    vk::Device device = screen.state.device;
    slot ^= 1;
    if (device.waitForFences(fences[slot], VK_TRUE, kWait) != vk::Result::eSuccess)
        return;

    acquire_index = (acquire_index + 1) % acquire_semaphores.size();
    vk::Semaphore acquired = acquire_semaphores[acquire_index];
    uint32_t image_idx = 0;
    vk::Result r = device.acquireNextImageKHR(screen.swapchain, kWait, acquired, vk::Fence(), &image_idx);
    if (r != vk::Result::eSuccess && r != vk::Result::eSuboptimalKHR)
        return;
    device.resetFences(fences[slot]);

    vk::CommandBuffer cmd = cmds[slot];
    cmd.reset();
    cmd.begin(vk::CommandBufferBeginInfo{ .flags = vk::CommandBufferUsageFlagBits::eOneTimeSubmit });

    // wait for the frame copy made by the previous submit
    vk::MemoryBarrier mem{ .srcAccessMask = vk::AccessFlagBits::eTransferWrite, .dstAccessMask = vk::AccessFlagBits::eShaderRead };
    cmd.pipelineBarrier(vk::PipelineStageFlagBits::eTransfer, vk::PipelineStageFlagBits::eComputeShader, {}, mem, {}, {});

    const uint32_t bw = (size.width + kBlock - 1) / kBlock, bh = (size.height + kBlock - 1) / kBlock;
    FgParams params{ { static_cast<int32_t>(size.width), static_cast<int32_t>(size.height) }, { static_cast<int32_t>(bw), static_cast<int32_t>(bh) } };

    motion.transition_to_discard(cmd, vkutil::ImageLayout::StorageImage);
    output.transition_to_discard(cmd, vkutil::ImageLayout::StorageImage);
    cmd.bindDescriptorSets(vk::PipelineBindPoint::eCompute, pipeline_layout, 0, sets[cur], {});
    cmd.pushConstants(pipeline_layout, vk::ShaderStageFlagBits::eCompute, 0, sizeof(params), &params);

    cmd.bindPipeline(vk::PipelineBindPoint::eCompute, motion_pipeline);
    cmd.dispatch((bw + 7) / 8, (bh + 7) / 8, 1);

    vk::MemoryBarrier motion_done{ .srcAccessMask = vk::AccessFlagBits::eShaderWrite, .dstAccessMask = vk::AccessFlagBits::eShaderRead };
    cmd.pipelineBarrier(vk::PipelineStageFlagBits::eComputeShader, vk::PipelineStageFlagBits::eComputeShader, {}, motion_done, {}, {});

    cmd.bindPipeline(vk::PipelineBindPoint::eCompute, interp_pipeline);
    cmd.dispatch((size.width + 7) / 8, (size.height + 7) / 8, 1);

    output.transition_to(cmd, vkutil::ImageLayout::TransferSrc);
    vk::Image target = screen.swapchain_images[image_idx];
    vk::ImageMemoryBarrier to_dst{
        .srcAccessMask = {},
        .dstAccessMask = vk::AccessFlagBits::eTransferWrite,
        .oldLayout = vk::ImageLayout::eUndefined,
        .newLayout = vk::ImageLayout::eTransferDstOptimal,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .image = target,
        .subresourceRange = vkutil::color_subresource_range
    };
    cmd.pipelineBarrier(vk::PipelineStageFlagBits::eTransfer, vk::PipelineStageFlagBits::eTransfer, {}, {}, {}, to_dst);
    const vk::ImageSubresourceLayers layers{ .aspectMask = vk::ImageAspectFlagBits::eColor, .mipLevel = 0, .baseArrayLayer = 0, .layerCount = 1 };
    vk::ImageBlit blit{};
    blit.srcSubresource = layers;
    blit.srcOffsets[1] = vk::Offset3D{ static_cast<int32_t>(size.width), static_cast<int32_t>(size.height), 1 };
    blit.dstSubresource = layers;
    blit.dstOffsets[1] = blit.srcOffsets[1];
    cmd.blitImage(output.image, vk::ImageLayout::eTransferSrcOptimal, target, vk::ImageLayout::eTransferDstOptimal, blit, vk::Filter::eNearest);
    vk::ImageMemoryBarrier to_present{
        .srcAccessMask = vk::AccessFlagBits::eTransferWrite,
        .dstAccessMask = {},
        .oldLayout = vk::ImageLayout::eTransferDstOptimal,
        .newLayout = vk::ImageLayout::ePresentSrcKHR,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .image = target,
        .subresourceRange = vkutil::color_subresource_range
    };
    cmd.pipelineBarrier(vk::PipelineStageFlagBits::eTransfer, vk::PipelineStageFlagBits::eBottomOfPipe, {}, {}, {}, to_present);
    cmd.end();

    vk::PipelineStageFlags wait_stage = vk::PipelineStageFlagBits::eTransfer;
    vk::SubmitInfo submit{};
    submit.setWaitSemaphores(acquired).setWaitDstStageMask(wait_stage).setCommandBuffers(cmd).setSignalSemaphores(ready_semaphores[image_idx]);
    vk::PresentInfoKHR present{
        .waitSemaphoreCount = 1,
        .pWaitSemaphores = &ready_semaphores[image_idx],
        .swapchainCount = 1,
        .pSwapchains = &screen.swapchain,
        .pImageIndices = &image_idx,
    };
    std::lock_guard<std::mutex> lock(screen.state.queue_mutex);
    screen.state.general_queue.submit(submit, fences[slot]);
    (void)screen.state.general_queue.presentKHR(&present);
}

} // namespace renderer::vulkan
