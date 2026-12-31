#include "Renderer.hpp"
#include "capture.comp.hpp"
#include "clip.comp.hpp"
#include "simulate.comp.hpp"
#include "source.frag.hpp"
#include "source.vert.hpp"
#include "sprite.frag.hpp"
#include "sprite.vert.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>

namespace particles {
namespace {
constexpr auto format = VK_FORMAT_R8G8B8A8_UNORM;
constexpr VkDeviceSize maxPixels = 1024 * 1024;
constexpr VkDeviceSize imageBytes = width * height * 4;
constexpr VkPipelineStageFlags compute = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
} // namespace

Renderer::Renderer()
    : snapshot_(gpu_.allocate(maxPixels * 4)), seeds_(gpu_.allocate(capacity * sizeof(Point))),
      states_(gpu_.allocate(capacity * sizeof(Sprite))), mask_(gpu_.allocate(capacity * 4)),
      readback_(gpu_.allocate(imageBytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT)),
      selection_(gpu_, mask_),
      capture_(gpu_, spv::capture_comp, {{snapshot_, 4, Extent::One}, {seeds_, sizeof(Point)}}),
      simulate_(gpu_, spv::simulate_comp,
                {{seeds_, sizeof(Point)}, {states_, sizeof(Sprite)}, {mask_, 4}}) {
    createTarget();
    background_ = graphics(spv::source_vert, spv::source_frag, {snapshot_});
    particles_ = graphics(spv::sprite_vert, spv::sprite_frag, {states_, selection_.indices()});
}

void Renderer::createTarget() {
    const auto device = gpu_.device();
    VkImageCreateInfo image{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    image.imageType = VK_IMAGE_TYPE_2D;
    image.format = format;
    image.extent = {width, height, 1};
    image.mipLevels = 1;
    image.arrayLayers = 1;
    image.samples = VK_SAMPLE_COUNT_1_BIT;
    image.tiling = VK_IMAGE_TILING_OPTIMAL;
    image.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    image.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    check(vkCreateImage(device, &image, nullptr, &target_), "create RGBA target");
    VkDeviceMemory memory{};
    try {
        VkMemoryRequirements needs{};
        vkGetImageMemoryRequirements(device, target_, &needs);
        VkMemoryAllocateInfo allocation{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        allocation.allocationSize = needs.size;
        allocation.memoryTypeIndex =
            gpu_.memoryType(needs.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        check(vkAllocateMemory(device, &allocation, nullptr, &memory), "allocate target");
        check(vkBindImageMemory(device, target_, memory, 0), "bind target");
        gpu_.defer([device, target = target_, memory] {
            vkDestroyImage(device, target, nullptr);
            vkFreeMemory(device, memory, nullptr);
        });
    } catch (...) {
        vkDestroyImage(device, target_, nullptr);
        if (memory) {
            vkFreeMemory(device, memory, nullptr);
        }
        throw;
    }
    VkImageViewCreateInfo viewInfo{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    viewInfo.image = target_;
    viewInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
    viewInfo.format = format;
    viewInfo.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    VkImageView view{};
    check(vkCreateImageView(device, &viewInfo, nullptr, &view), "create color view");
    gpu_.defer([device, view] { vkDestroyImageView(device, view, nullptr); });

    VkAttachmentDescription color{};
    color.format = format;
    color.samples = VK_SAMPLE_COUNT_1_BIT;
    color.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    color.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    color.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    color.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    color.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    color.finalLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    VkAttachmentReference attachment{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkSubpassDescription subpass{};
    subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    subpass.colorAttachmentCount = 1;
    subpass.pColorAttachments = &attachment;
    VkSubpassDependency exportColor{};
    exportColor.srcSubpass = 0;
    exportColor.dstSubpass = VK_SUBPASS_EXTERNAL;
    exportColor.srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    exportColor.dstStageMask = VK_PIPELINE_STAGE_TRANSFER_BIT;
    exportColor.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    exportColor.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    VkRenderPassCreateInfo pass{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
    pass.attachmentCount = 1;
    pass.pAttachments = &color;
    pass.subpassCount = 1;
    pass.pSubpasses = &subpass;
    pass.dependencyCount = 1;
    pass.pDependencies = &exportColor;
    check(vkCreateRenderPass(device, &pass, nullptr, &pass_), "create render pass");
    gpu_.defer([device, handle = pass_] { vkDestroyRenderPass(device, handle, nullptr); });
    VkFramebufferCreateInfo fb{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
    fb.renderPass = pass_;
    fb.attachmentCount = 1;
    fb.pAttachments = &view;
    fb.width = width;
    fb.height = height;
    fb.layers = 1;
    check(vkCreateFramebuffer(device, &fb, nullptr, &framebuffer_), "create framebuffer");
    gpu_.defer([device, handle = framebuffer_] { vkDestroyFramebuffer(device, handle, nullptr); });
}

Program Renderer::graphics(std::span<const U32> vertex, std::span<const U32> fragment,
                           std::initializer_list<Buffer> buffers) {
    auto program = gpu_.layout(buffers, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT);
    VkPipelineShaderStageCreateInfo stages[2]{};
    stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    stages[0].module = gpu_.shader(vertex);
    stages[0].pName = "main";
    stages[1] = stages[0];
    stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    stages[1].module = gpu_.shader(fragment);
    VkPipelineVertexInputStateCreateInfo inputs{
        VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    VkPipelineInputAssemblyStateCreateInfo assembly{
        VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
    assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP;
    VkViewport viewport{0, 0, float(width), float(height), 0, 1};
    VkRect2D scissor{{0, 0}, {width, height}};
    VkPipelineViewportStateCreateInfo view{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
    view.viewportCount = 1;
    view.pViewports = &viewport;
    view.scissorCount = 1;
    view.pScissors = &scissor;
    VkPipelineRasterizationStateCreateInfo raster{
        VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
    raster.polygonMode = VK_POLYGON_MODE_FILL;
    raster.lineWidth = 1.f;
    raster.cullMode = VK_CULL_MODE_NONE;
    VkPipelineMultisampleStateCreateInfo ms{
        VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
    ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    VkPipelineColorBlendAttachmentState blend{};
    blend.blendEnable = VK_TRUE;
    blend.srcColorBlendFactor = blend.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
    blend.dstColorBlendFactor = blend.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    blend.colorBlendOp = blend.alphaBlendOp = VK_BLEND_OP_ADD;
    blend.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                           VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
    VkPipelineColorBlendStateCreateInfo output{
        VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
    output.attachmentCount = 1;
    output.pAttachments = &blend;
    VkGraphicsPipelineCreateInfo pipeline{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
    pipeline.layout = program.layout;
    pipeline.renderPass = pass_;
    pipeline.stageCount = 2;
    pipeline.pStages = stages;
    pipeline.pVertexInputState = &inputs;
    pipeline.pInputAssemblyState = &assembly;
    pipeline.pViewportState = &view;
    pipeline.pRasterizationState = &raster;
    pipeline.pMultisampleState = &ms;
    pipeline.pColorBlendState = &output;
    check(vkCreateGraphicsPipelines(gpu_.device(), VK_NULL_HANDLE, 1, &pipeline, nullptr,
                                    &program.pipeline),
          "create graphics pipeline");
    gpu_.keep(program.pipeline);
    return program;
}

void Renderer::reset(const Snapshot &source) {
    auto frame = parameters(capacity, 0, source, false);
    require(source.pixels.size() <= maxPixels, "snapshot exceeds one megapixel");
    ready_ = false;
    readable_ = false;
    std::memcpy(snapshot_.mapped, source.pixels.data(), source.pixels.size() * sizeof(U32));
    gpu_.begin();
    capture_.dispatch(frame);
    gpu_.barrier(compute, VK_ACCESS_SHADER_WRITE_BIT, compute, VK_ACCESS_SHADER_READ_BIT);
    gpu_.submit();
    current_ = frame;
    ready_ = true;
}

void Renderer::draw(const Parameters &frame) {
    auto commands = gpu_.commands();
    VkClearValue clear{};
    clear.color = {{12.f / 255, 18.f / 255, 32.f / 255, 1}};
    VkRenderPassBeginInfo pass{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    pass.renderPass = pass_;
    pass.framebuffer = framebuffer_;
    pass.renderArea = {{0, 0}, {width, height}};
    pass.clearValueCount = 1;
    pass.pClearValues = &clear;
    vkCmdBeginRenderPass(commands, &pass, VK_SUBPASS_CONTENTS_INLINE);
    gpu_.bind(background_, frame);
    vkCmdDraw(commands, 4, 1, 0, 0);
    gpu_.bind(particles_, frame);
    if (frame.indirect) {
        vkCmdDrawIndirect(commands, selection_.arguments().handle, 0, 1,
                          sizeof(VkDrawIndirectCommand));
    } else {
        vkCmdDraw(commands, 4, frame.count, 0, 0);
    }
    vkCmdEndRenderPass(commands);
}

void Renderer::render(U32 count, float progress, bool indirect, bool readback) {
    require(ready_, "no snapshot");
    updateFrame(current_, count, progress, indirect);
    readable_ = false;
    gpu_.begin();
    simulate_.dispatch(current_);
    if (indirect) {
        selection_.run(current_);
    }
    // Shader storage reads and command-processor reads are distinct consumers.
    gpu_.barrier(compute, VK_ACCESS_SHADER_WRITE_BIT,
                 VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT,
                 VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_INDIRECT_COMMAND_READ_BIT);
    draw(current_);
    if (readback) {
        VkBufferImageCopy copy{};
        copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        copy.imageExtent = {width, height, 1};
        vkCmdCopyImageToBuffer(gpu_.commands(), target_, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                               readback_.handle, 1, &copy);
        gpu_.barrier(compute | VK_PIPELINE_STAGE_TRANSFER_BIT,
                     VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT,
                     VK_PIPELINE_STAGE_HOST_BIT, VK_ACCESS_HOST_READ_BIT);
    }
    gpu_.submit();
    readable_ = readback;
}
std::span<const std::uint8_t> Renderer::pixels() const {
    require(readable_, "frame pixels not available");
    return readback_.view<const std::uint8_t>();
}
std::span<const Sprite> Renderer::states() const {
    require(readable_, "frame state not available");
    return states_.view<const Sprite>().first(current_.count);
}
std::span<const U32> Renderer::selected() const {
    require(readable_ && current_.indirect, "selection not available");
    const auto args = selection_.arguments().view<const VkDrawIndirectCommand>()[0];
    require(args.vertexCount == 4 && args.instanceCount <= current_.count && !args.firstInstance &&
                !args.firstVertex,
            "invalid indirect draw range");
    return selection_.indices().view<const U32>().first(args.instanceCount);
}

void checkClipping() {
    Runtime gpu;
    using Rect = std::array<float, 4>;
    constexpr U32 count = 1025;
    auto bounds = gpu.allocate(sizeof(Rect) * count);
    auto damage = gpu.allocate(sizeof(Rect));
    auto mask = gpu.allocate(count * 4);
    Selection selection(gpu, mask);
    Kernel clip(gpu, spv::clip_comp,
                {{bounds, sizeof(Rect)}, {mask, 4}, {damage, sizeof(Rect), Extent::One}});
    auto rects = bounds.view<Rect>();
    for (U32 i = 0; i < count; ++i) {
        float x = float(i % 32) * 10, y = float(i / 32) * 10;
        rects[i] = {x, y, x + 12, y + 12};
    }
    rects[0] = {0, 0, 0, 12};
    rects[255] = {12, 3, 2, 8};
    rects[256] = {NAN, 1, 2, 3};
    rects[511] = {0, 1, INFINITY, 3};
    const Rect cases[] = {{0, 0, 512, 512}, {12, 12, 30, 40},  {1, 1, 1, 9},    {1, 0, 2, 321},
                          {0, 0, 1, NAN},   {0, 310, 32, 340}, {-10, -10, 0, 0}};
    for (auto window : cases) {
        damage.view<Rect>()[0] = window;
        Parameters parameters{};
        parameters.count = count;
        gpu.begin();
        clip.dispatch(parameters);
        selection.run(parameters);
        gpu.barrier(compute, VK_ACCESS_SHADER_WRITE_BIT, VK_PIPELINE_STAGE_HOST_BIT,
                     VK_ACCESS_HOST_READ_BIT);
        gpu.submit();
        const auto args = selection.arguments().view<VkDrawIndirectCommand>()[0];
        const auto ids = selection.indices().view<U32>();
        U32 kept = 0;
        for (U32 index = 0; index < count; ++index) {
            const auto &r = rects[index];
            bool hit = true;
            for (U32 k = 0; k < 4; ++k) {
                hit = hit && std::isfinite(r[k]) && std::isfinite(window[k]);
            }
            for (U32 k = 0; k < 2; ++k) {
                hit = hit && std::max(r[k], window[k]) < std::min(r[k + 2], window[k + 2]);
            }
            if (hit) {
                require(ids[kept++] == index, "quad order mismatch");
            }
        }
        require(kept == args.instanceCount, "quad count mismatch");
    }
}
} // namespace particles
