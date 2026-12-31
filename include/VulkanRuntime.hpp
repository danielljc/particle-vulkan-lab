#pragma once
#include "Model.hpp"
#include <functional>
#include <initializer_list>
#include <span>
#include <string>
#include <vector>
#include <vulkan/vulkan.h>

namespace particles {
void check(VkResult result, const char *operation);
void require(bool condition, const char *message);

struct Buffer {
    VkBuffer handle;
    VkDeviceSize bytes;
    void *mapped;
    template <class T> std::span<T> view() const {
        require(mapped && bytes % sizeof(T) == 0, "buffer layout mismatch");
        return {static_cast<T *>(mapped), size_t(bytes / sizeof(T))};
    }
};

struct Program {
    VkPipeline pipeline;
    VkPipelineLayout layout;
    VkDescriptorSet set;
    VkPipelineBindPoint bindPoint;
    VkShaderStageFlags stages;
};

enum class Extent { Items, Groups, One };
struct Binding {
    Buffer buffer;
    U32 stride;
    Extent extent = Extent::Items;
};

// Bindings are immutable for the lifetime of the program. Different in-flight
// frames use independent buffers. No per-dispatch descriptor rewrites.
class Runtime {
public:
    Runtime();
    Runtime(const Runtime &) = delete;
    Runtime &operator=(const Runtime &) = delete;
    ~Runtime();
    Buffer allocate(VkDeviceSize bytes, VkBufferUsageFlags extra = 0);
    std::uint32_t memoryType(U32 mask, VkMemoryPropertyFlags flags) const;
    VkShaderModule shader(std::span<const U32> spirv);
    Program layout(std::span<const Buffer> buffers, VkShaderStageFlags stages);
    void keep(VkPipeline pipeline);
    void begin();
    void submit();
    void bind(const Program &program, const Parameters &parameters) const;
    void barrier(VkPipelineStageFlags source, VkAccessFlags writes,
                 VkPipelineStageFlags destination, VkAccessFlags reads) const;
    VkDevice device() const {
        return device_;
    }
    VkCommandBuffer commands() const {
        return commands_;
    }
    const std::string &deviceName() const {
        return name_;
    }
    bool software() const {
        return cpu_;
    }
    VkDeviceSize storageLimit() const {
        return limit_;
    }
    void defer(std::function<void()> operation);

private:
    void initialize();
    void release() noexcept;
    VkInstance instance_{};
    VkPhysicalDevice physical_{};
    VkDevice device_{};
    VkQueue queue_{};
    VkCommandPool pool_{};
    VkCommandBuffer commands_{};
    VkDescriptorPool descriptors_{};
    VkFence fence_{};
    VkDeviceSize limit_{};
    std::string name_;
    bool cpu_{};
    std::vector<std::function<void()>> cleanup_;
};

class Kernel {
public:
    Kernel(Runtime &runtime, std::span<const U32> code, std::initializer_list<Binding> bindings,
           bool reduction = false);
    void dispatch(const Parameters &frame) const;

private:
    Runtime &runtime_;
    Program program_{};
    std::vector<Binding> bindings_;
    bool reduction_;
};

class Selection {
public:
    Selection(Runtime &gpu, Buffer mask);
    void run(const Parameters &frame) const;
    Buffer indices() const {
        return indices_;
    }
    Buffer arguments() const {
        return arguments_;
    }

private:
    Runtime &gpu_;
    Buffer offsets_, totals_, indices_, arguments_;
    Kernel local_, blocks_, scatter_;
};
} // namespace particles
