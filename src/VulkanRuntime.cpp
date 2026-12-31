#include "VulkanRuntime.hpp"
#include "blocks.comp.hpp"
#include "local.comp.hpp"
#include "scatter.comp.hpp"
#include <algorithm>
#include <stdexcept>
#include <utility>

namespace particles {
void require(bool condition, const char *message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}
void check(VkResult result, const char *operation) {
    if (result != VK_SUCCESS) {
        throw std::runtime_error(std::string(operation) + " returned " + std::to_string(result));
    }
}

Runtime::Runtime() {
    try {
        initialize();
    } catch (...) {
        release();
        throw;
    }
}
Runtime::~Runtime() {
    release();
}

void Runtime::release() noexcept {
    if (device_) {
        vkDeviceWaitIdle(device_);
        for (auto it = cleanup_.rbegin(); it != cleanup_.rend(); ++it) {
            (*it)();
        }
        if (fence_) {
            vkDestroyFence(device_, fence_, nullptr);
        }
        if (descriptors_) {
            vkDestroyDescriptorPool(device_, descriptors_, nullptr);
        }
        if (pool_) {
            vkDestroyCommandPool(device_, pool_, nullptr);
        }
        vkDestroyDevice(device_, nullptr);
    }
    if (instance_) {
        vkDestroyInstance(instance_, nullptr);
    }
}
void Runtime::defer(std::function<void()> operation) {
    cleanup_.push_back(std::move(operation));
}

void Runtime::initialize() {
    cleanup_.reserve(128);
    VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
    app.pApplicationName = "Particle Vulkan Lab";
    app.apiVersion = VK_API_VERSION_1_0;
    VkInstanceCreateInfo create{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    create.pApplicationInfo = &app;
    check(vkCreateInstance(&create, nullptr, &instance_), "vkCreateInstance");
    U32 count = 0;
    check(vkEnumeratePhysicalDevices(instance_, &count, nullptr), "enumerate device count");
    require(count > 0, "no Vulkan device");
    std::vector<VkPhysicalDevice> devices(count);
    check(vkEnumeratePhysicalDevices(instance_, &count, devices.data()), "enumerate devices");
    U32 family = 0;
    for (auto candidate : devices) {
        VkPhysicalDeviceProperties props{};
        vkGetPhysicalDeviceProperties(candidate, &props);
        const auto &limits = props.limits;
        if (limits.maxComputeWorkGroupInvocations < blockWidth ||
            limits.maxComputeWorkGroupSize[0] < blockWidth ||
            limits.maxComputeWorkGroupCount[0] < groupCount(capacity) ||
            limits.maxStorageBufferRange < capacity * sizeof(Point) ||
            limits.maxPerStageDescriptorStorageBuffers < 4) {
            continue;
        }
        U32 families = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(candidate, &families, nullptr);
        std::vector<VkQueueFamilyProperties> queues(families);
        vkGetPhysicalDeviceQueueFamilyProperties(candidate, &families, queues.data());
        constexpr VkQueueFlags required = VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT;
        for (U32 index = 0; index < families; ++index) {
            if ((queues[index].queueFlags & required) != required) {
                continue;
            }
            physical_ = candidate;
            name_ = props.deviceName;
            cpu_ = props.deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU;
            limit_ = limits.maxStorageBufferRange;
            family = index;
            break;
        }
        if (physical_ && !cpu_) {
            break;
        }
    }
    require(physical_ != VK_NULL_HANDLE, "no compatible combined compute/graphics queue");
    const float priority = 1;
    VkDeviceQueueCreateInfo q{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
    q.queueFamilyIndex = family;
    q.queueCount = 1;
    q.pQueuePriorities = &priority;
    VkDeviceCreateInfo d{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
    d.queueCreateInfoCount = 1;
    d.pQueueCreateInfos = &q;
    check(vkCreateDevice(physical_, &d, nullptr, &device_), "vkCreateDevice");
    vkGetDeviceQueue(device_, family, 0, &queue_);
    VkCommandPoolCreateInfo p{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    p.queueFamilyIndex = family;
    p.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    check(vkCreateCommandPool(device_, &p, nullptr, &pool_), "create command pool");
    VkCommandBufferAllocateInfo a{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    a.commandPool = pool_;
    a.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    a.commandBufferCount = 1;
    check(vkAllocateCommandBuffers(device_, &a, &commands_), "allocate commands");
    VkDescriptorPoolSize size{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 128};
    VkDescriptorPoolCreateInfo descriptors{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    descriptors.maxSets = 32;
    descriptors.poolSizeCount = 1;
    descriptors.pPoolSizes = &size;
    check(vkCreateDescriptorPool(device_, &descriptors, nullptr, &descriptors_),
          "create descriptor pool");
    VkFenceCreateInfo fence{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    check(vkCreateFence(device_, &fence, nullptr, &fence_), "create fence");
}

U32 Runtime::memoryType(U32 mask, VkMemoryPropertyFlags needed) const {
    VkPhysicalDeviceMemoryProperties props{};
    vkGetPhysicalDeviceMemoryProperties(physical_, &props);
    for (U32 i = 0; i < props.memoryTypeCount; ++i) {
        if ((mask & (1u << i)) && (props.memoryTypes[i].propertyFlags & needed) == needed) {
            return i;
        }
    }
    throw std::runtime_error("no compatible memory type");
}

Buffer Runtime::allocate(VkDeviceSize bytes, VkBufferUsageFlags extra) {
    require(bytes && bytes <= limit_, "storage allocation exceeds device limit");
    VkBufferCreateInfo create{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    create.size = bytes;
    create.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | extra;
    create.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    VkBuffer handle{};
    check(vkCreateBuffer(device_, &create, nullptr, &handle), "create buffer");
    VkDeviceMemory memory{};
    void *mapped = nullptr;
    try {
        VkMemoryRequirements needs{};
        vkGetBufferMemoryRequirements(device_, handle, &needs);
        VkMemoryAllocateInfo alloc{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        alloc.allocationSize = needs.size;
        alloc.memoryTypeIndex =
            memoryType(needs.memoryTypeBits,
                       VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        check(vkAllocateMemory(device_, &alloc, nullptr, &memory), "allocate coherent memory");
        check(vkBindBufferMemory(device_, handle, memory, 0), "bind storage");
        check(vkMapMemory(device_, memory, 0, bytes, 0, &mapped), "map storage");
        defer([this, handle, memory] {
            vkUnmapMemory(device_, memory);
            vkDestroyBuffer(device_, handle, nullptr);
            vkFreeMemory(device_, memory, nullptr);
        });
    } catch (...) {
        if (mapped) {
            vkUnmapMemory(device_, memory);
        }
        vkDestroyBuffer(device_, handle, nullptr);
        if (memory) {
            vkFreeMemory(device_, memory, nullptr);
        }
        throw;
    }
    return {handle, bytes, mapped};
}

VkShaderModule Runtime::shader(std::span<const U32> code) {
    require(code.size() > 5 && code.front() == 0x07230203, "invalid SPIR-V");
    VkShaderModuleCreateInfo desc{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    desc.codeSize = code.size_bytes();
    desc.pCode = code.data();
    VkShaderModule module{};
    check(vkCreateShaderModule(device_, &desc, nullptr, &module), "create shader");
    defer([this, module] { vkDestroyShaderModule(device_, module, nullptr); });
    return module;
}

Program Runtime::layout(std::span<const Buffer> buffers, VkShaderStageFlags stages) {
    require(!buffers.empty() && buffers.size() <= 4, "invalid binding count");
    std::vector<VkDescriptorSetLayoutBinding> bindings;
    for (U32 i = 0; i < buffers.size(); ++i) {
        require(buffers[i].handle && buffers[i].bytes && buffers[i].bytes <= limit_,
                "invalid buffer");
        for (U32 j = 0; j < i; ++j) {
            require(buffers[i].handle != buffers[j].handle, "aliased buffer");
        }
        bindings.push_back({i, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, stages, nullptr});
    }
    VkDescriptorSetLayoutCreateInfo desc{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    desc.bindingCount = U32(bindings.size());
    desc.pBindings = bindings.data();
    VkDescriptorSetLayout layout{};
    check(vkCreateDescriptorSetLayout(device_, &desc, nullptr, &layout), "descriptor layout");
    defer([this, layout] { vkDestroyDescriptorSetLayout(device_, layout, nullptr); });
    VkPushConstantRange range{stages, 0, sizeof(Parameters)};
    VkPipelineLayoutCreateInfo pipeline{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    pipeline.setLayoutCount = 1;
    pipeline.pSetLayouts = &layout;
    pipeline.pushConstantRangeCount = 1;
    pipeline.pPushConstantRanges = &range;
    Program program{};
    program.stages = stages;
    program.bindPoint = stages == VK_SHADER_STAGE_COMPUTE_BIT ? VK_PIPELINE_BIND_POINT_COMPUTE
                                                              : VK_PIPELINE_BIND_POINT_GRAPHICS;
    check(vkCreatePipelineLayout(device_, &pipeline, nullptr, &program.layout), "pipeline layout");
    defer([this, handle = program.layout] { vkDestroyPipelineLayout(device_, handle, nullptr); });
    VkDescriptorSetAllocateInfo alloc{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    alloc.descriptorPool = descriptors_;
    alloc.descriptorSetCount = 1;
    alloc.pSetLayouts = &layout;
    check(vkAllocateDescriptorSets(device_, &alloc, &program.set), "allocate descriptors");
    for (U32 i = 0; i < buffers.size(); ++i) {
        VkDescriptorBufferInfo buffer{buffers[i].handle, 0, buffers[i].bytes};
        VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        write.dstSet = program.set;
        write.dstBinding = i;
        write.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        write.descriptorCount = 1;
        write.pBufferInfo = &buffer;
        vkUpdateDescriptorSets(device_, 1, &write, 0, nullptr);
    }
    return program;
}
void Runtime::keep(VkPipeline handle) {
    defer([this, handle] { vkDestroyPipeline(device_, handle, nullptr); });
}
void Runtime::begin() {
    check(vkResetCommandBuffer(commands_, 0), "reset commands");
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    check(vkBeginCommandBuffer(commands_, &begin), "begin commands");
}
void Runtime::submit() {
    check(vkEndCommandBuffer(commands_), "end commands");
    check(vkResetFences(device_, 1, &fence_), "reset fence");
    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &commands_;
    check(vkQueueSubmit(queue_, 1, &submit, fence_), "queue submit");
    check(vkWaitForFences(device_, 1, &fence_, VK_TRUE, 30000000000ULL), "wait for frame");
}
void Runtime::bind(const Program &p, const Parameters &frame) const {
    vkCmdBindPipeline(commands_, p.bindPoint, p.pipeline);
    vkCmdBindDescriptorSets(commands_, p.bindPoint, p.layout, 0, 1, &p.set, 0, nullptr);
    vkCmdPushConstants(commands_, p.layout, p.stages, 0, sizeof(frame), &frame);
}
void Runtime::barrier(VkPipelineStageFlags source, VkAccessFlags writes,
                      VkPipelineStageFlags destination, VkAccessFlags reads) const {
    VkMemoryBarrier memory{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    memory.srcAccessMask = writes;
    memory.dstAccessMask = reads;
    vkCmdPipelineBarrier(commands_, source, destination, 0, 1, &memory, 0, nullptr, 0, nullptr);
}

Kernel::Kernel(Runtime &gpu, std::span<const U32> code, std::initializer_list<Binding> bindings,
               bool reduction)
    : runtime_(gpu), bindings_(bindings), reduction_(reduction) {
    std::vector<Buffer> buffers;
    for (const auto &binding : bindings_) {
        require(binding.stride > 0, "zero element size");
        buffers.push_back(binding.buffer);
    }
    program_ = gpu.layout(buffers, VK_SHADER_STAGE_COMPUTE_BIT);
    VkComputePipelineCreateInfo create{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    create.layout = program_.layout;
    create.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    create.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    create.stage.module = gpu.shader(code);
    create.stage.pName = "main";
    check(vkCreateComputePipelines(gpu.device(), VK_NULL_HANDLE, 1, &create, nullptr,
                                   &program_.pipeline),
          "build compute pipeline");
    gpu.keep(program_.pipeline);
}

void Kernel::dispatch(const Parameters &frame) const {
    require(frame.count <= capacity, "grid exceeds capacity");
    const auto groups = groupCount(frame.count);
    for (const auto &binding : bindings_) {
        U32 needed = frame.count;
        if (binding.extent == Extent::Groups) {
            needed = groups;
        }
        if (binding.extent == Extent::One) {
            needed = 1;
        }
        require(needed <= binding.buffer.bytes / binding.stride, "undersized storage binding");
    }
    if (!groups && !reduction_) {
        return;
    }
    runtime_.bind(program_, frame);
    vkCmdDispatch(runtime_.commands(), reduction_ ? 1 : groups, 1, 1);
}

Selection::Selection(Runtime &gpu, Buffer mask)
    : gpu_(gpu), offsets_(gpu.allocate(capacity * sizeof(U32))),
      totals_(gpu.allocate(groupCount(capacity) * sizeof(U32))),
      indices_(gpu.allocate(capacity * sizeof(U32))),
      arguments_(gpu.allocate(sizeof(VkDrawIndirectCommand), VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT)),
      local_(gpu, spv::local_comp, {{mask, 4}, {offsets_, 4}, {totals_, 4, Extent::Groups}}),
      blocks_(gpu, spv::blocks_comp, {{totals_, 4, Extent::Groups}, {arguments_, 16, Extent::One}},
              true),
      scatter_(gpu, spv::scatter_comp,
               {{mask, 4}, {offsets_, 4}, {totals_, 4, Extent::Groups}, {indices_, 4}}) {
    static_assert(sizeof(VkDrawIndirectCommand) == 16);
}

void Selection::run(const Parameters &frame) const {
    // A group scan overwrites totals as well as reading them.
    auto dependency = [&] {
        gpu_.barrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT,
                     VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                     VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT);
    };
    dependency();
    local_.dispatch(frame);
    dependency();
    blocks_.dispatch(frame);
    dependency();
    scatter_.dispatch(frame);
}
} // namespace particles
