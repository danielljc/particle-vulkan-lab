#pragma once
#include "VulkanRuntime.hpp"

namespace particles {
// Independent offscreen reference renderer. One submission is retired at a
// time so diagnostics never inspect a buffer still owned by the queue.
class Renderer {
public:
    Renderer();
    Renderer(const Renderer &) = delete;
    Renderer &operator=(const Renderer &) = delete;
    void reset(const Snapshot &source);
    void render(U32 count, float progress, bool indirect, bool readback = true);
    std::span<const std::uint8_t> pixels() const;
    std::span<const Sprite> states() const;
    std::span<const U32> selected() const;
    const std::string &deviceName() const {
        return gpu_.deviceName();
    }
    bool software() const {
        return gpu_.software();
    }

private:
    void createTarget();
    Program graphics(std::span<const U32> vertex, std::span<const U32> fragment,
                     std::initializer_list<Buffer> buffers);
    void draw(const Parameters &frame);
    Runtime gpu_;
    Buffer snapshot_, seeds_, states_, mask_, readback_;
    Selection selection_;
    Kernel capture_, simulate_;
    VkImage target_{};
    VkRenderPass pass_{};
    VkFramebuffer framebuffer_{};
    Program background_{}, particles_{};
    Parameters current_{};
    bool ready_ = false;
    bool readable_ = false;

};
void checkClipping();
} // namespace particles
