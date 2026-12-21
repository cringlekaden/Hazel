// Standalone headless qualification only. No engine, window, RT, or SDK runtime tools.
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#define VULKAN_HPP_ENABLE_DYNAMIC_LOADER_TOOL 0
#endif
#include <vulkan/vulkan_raii.hpp>
#include "Records.h"
#include "Shaders.h"
#include <algorithm>
#include <cstdlib>
#include <iostream>

namespace {
namespace vr = vk::raii;
using namespace Publication;
using Stage = vk::PipelineStageFlagBits2;
using Access = vk::AccessFlagBits2;

std::string Version(uint32_t v)
{
    return std::to_string(VK_API_VERSION_MAJOR(v)) + "." + std::to_string(VK_API_VERSION_MINOR(v))
        + "." + std::to_string(VK_API_VERSION_PATCH(v));
}

void Probe(const vr::PhysicalDevice& gpu, uint32_t family, bool portability)
{
    const float priority = 1;
    vk::DeviceQueueCreateInfo queueInfo({}, family, 1, &priority);
    vk::PhysicalDeviceVulkan12Features f12;
    f12.setTimelineSemaphore(true).setShaderStorageBufferArrayNonUniformIndexing(true);
    vk::PhysicalDeviceVulkan13Features f13;
    f13.setSynchronization2(true).setPNext(&f12);
    vk::DeviceCreateInfo info({}, queueInfo);
    info.setPNext(&f13);
    const char* subset = "VK_KHR_portability_subset";
    if (portability) info.setPEnabledExtensionNames(subset);
    vr::Device device(gpu, info);
    vr::Queue queue(device, family, 0);

    // Eight aligned slices per slot. Coherent memory is a condition of this small test only.
    const auto stride = std::max<vk::DeviceSize>(256, gpu.getProperties().limits.minStorageBufferOffsetAlignment);
    const auto usage = vk::BufferUsageFlagBits::eStorageBuffer | vk::BufferUsageFlagBits::eTransferSrc |
        vk::BufferUsageFlagBits::eTransferDst;
    vr::DeviceMemory memory(nullptr);
    vr::Buffer buffer(device, vk::BufferCreateInfo({}, 25 * stride, usage));
    const auto req = buffer.getMemoryRequirements();
    const auto types = gpu.getMemoryProperties();
    const auto flags = vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent;
    uint32_t type = 0;
    for (; type < types.memoryTypeCount; ++type)
        if ((req.memoryTypeBits & (1u << type)) && (types.memoryTypes[type].propertyFlags & flags) == flags)
            break;
    if (type == types.memoryTypeCount) throw std::runtime_error("No coherent host-visible test buffer type");
    memory = vr::DeviceMemory(device, vk::MemoryAllocateInfo(req.size, type));
    buffer.bindMemory(*memory, 0);
    auto* bytes = static_cast<unsigned char*>(memory.mapMemory(0, req.size));
    struct Mapping { vr::DeviceMemory& m; ~Mapping() { m.unmapMemory(); } } mapping{memory};

    constexpr auto storage = vk::DescriptorType::eStorageBuffer;
    constexpr auto compute = vk::ShaderStageFlagBits::eCompute;
    const vk::DescriptorSetLayoutBinding bindings[] = {
        {0, storage, 1, compute}, {1, storage, 1, compute}, {2, storage, 2, compute}, {3, storage, 1, compute}};
    vr::DescriptorSetLayout setLayout(device, vk::DescriptorSetLayoutCreateInfo({}, bindings));
    vr::PipelineLayout layout(device, vk::PipelineLayoutCreateInfo({}, *setLayout));
    const vk::DescriptorPoolSize resources(storage, 15);
    vr::DescriptorPool descriptors(device, vk::DescriptorPoolCreateInfo(
        vk::DescriptorPoolCreateFlagBits::eFreeDescriptorSet, 3, resources));
    const std::array<vk::DescriptorSetLayout, 3> layouts{*setLayout, *setLayout, *setLayout};
    vr::DescriptorSets sets(device, vk::DescriptorSetAllocateInfo(*descriptors, layouts));
    auto pipeline = [&](const auto& words) {
        vr::ShaderModule shader(device, vk::ShaderModuleCreateInfo({}, sizeof(words), words));
        return vr::Pipeline(device, nullptr, vk::ComputePipelineCreateInfo({}, {{}, compute, *shader, "main"}, *layout));
    };
    auto resolve = pipeline(producer);
    auto consume = pipeline(consumer);
    vr::CommandPool pool(device, vk::CommandPoolCreateInfo(vk::CommandPoolCreateFlagBits::eResetCommandBuffer, family));
    vr::CommandBuffers commands(device, vk::CommandBufferAllocateInfo(*pool, vk::CommandBufferLevel::ePrimary, 3));
    vk::SemaphoreTypeCreateInfo timeline(vk::SemaphoreType::eTimeline);
    vk::SemaphoreCreateInfo semaphore({}, &timeline);
    vr::Semaphore gate(device, semaphore), completed(device, semaphore);

    auto encode = [&](uint32_t slot, const Input& records, uint32_t payload) {
        const auto base = slot * 8 * stride;
        std::memcpy(bytes + base, &records, sizeof(records));
        const uint32_t constant = 123;
        std::memcpy(bytes + base + 4 * stride, &constant, sizeof(constant));
        const vk::DescriptorBufferInfo ranges[] = {
            {*buffer, base + stride, sizeof(Input)}, {*buffer, base + 2 * stride, sizeof(Results)},
            {*buffer, base + 4 * stride, 4}, {*buffer, payload * stride, 4},
            {*buffer, base + 3 * stride, sizeof(Results)}};
        for (uint32_t i = 0; i < 4; ++i) {
            vk::WriteDescriptorSet write(*sets[slot], i, 0, i == 2 ? 2 : 1, storage, nullptr, &ranges[i == 3 ? 4 : i]);
            device.updateDescriptorSets(write, {});
        }
        auto& cmd = commands[slot];
        cmd.begin(vk::CommandBufferBeginInfo{});
        auto barrier = [&](Stage src, Access written, Stage dst, Access read) {
            vk::MemoryBarrier2 edge(src, written, dst, read);
            cmd.pipelineBarrier2(vk::DependencyInfo({}, edge));
        };
        cmd.copyBuffer(*buffer, *buffer, vk::BufferCopy(base, base + stride, sizeof(Input)));
        barrier(Stage::eCopy, Access::eTransferWrite, Stage::eComputeShader, Access::eShaderStorageRead);
        cmd.bindDescriptorSets(vk::PipelineBindPoint::eCompute, *layout, 0, *sets[slot], {});
        cmd.bindPipeline(vk::PipelineBindPoint::eCompute, *resolve);
        cmd.dispatch(1, 1, 1);
        barrier(Stage::eComputeShader, Access::eShaderStorageWrite, Stage::eComputeShader, Access::eShaderStorageRead);
        cmd.bindPipeline(vk::PipelineBindPoint::eCompute, *consume);
        cmd.dispatch(1, 1, 1);
        barrier(Stage::eComputeShader, Access::eShaderStorageWrite, Stage::eCopy, Access::eTransferRead);
        cmd.copyBuffer(*buffer, *buffer, vk::BufferCopy(base + 3 * stride, base + 6 * stride, sizeof(Results)));
        barrier(Stage::eCopy, Access::eTransferWrite, Stage::eHost, Access::eHostRead);
        cmd.end();
    };
    for (uint32_t i = 0; i < 3; ++i) {
        const uint32_t value = 1001 + i;
        std::memcpy(bytes + (8 * i + 5) * stride, &value, 4);
        encode(i, Records(i + 1), i * 8 + 5);
    }
    auto submit = [&](uint32_t slot, uint64_t serial) {
        const vk::SemaphoreSubmitInfo wait(*gate, 1, Stage::eAllCommands);
        const vk::CommandBufferSubmitInfo command(*commands[slot]);
        const vk::SemaphoreSubmitInfo done(*completed, serial, Stage::eAllCommands);
        queue.submit2(vk::SubmitInfo2({}, wait, command, done));
    };
    auto finish = [&](uint64_t serial) {
        if (device.waitSemaphores(vk::SemaphoreWaitInfo({}, 1, &*completed, &serial), 10000000000ull)
            != vk::Result::eSuccess) throw std::runtime_error("GPU timeout");
    };
    // Never unwind native objects while a gated submission might still use them.
    bool pending = false;
    Input next{};
    try {
        for (uint32_t i = 0; i < 3; ++i) submit(i, i + 1);
        next = Records(4);
        const uint32_t updated = 1004;
        std::memcpy(bytes + 24 * stride, &updated, 4);
        pending = completed.getCounterValue() == 0;
        device.signalSemaphore(vk::SemaphoreSignalInfo(*gate, 1));
        finish(3);
    } catch (const std::exception& error) {
        std::cout << "FAIL gated submit " << error.what() << std::endl;
        std::_Exit(1);
    }
    if (!pending) throw std::runtime_error("Timeline gate failed");
    for (uint32_t i = 0; i < 3; ++i) Verify(bytes + (8 * i + 6) * stride, i + 1);
    commands[0].reset();
    encode(0, next, 24);
    try {
        submit(0, 4);
        finish(4);
    } catch (const std::exception& error) {
        std::cout << "FAIL slot reuse " << error.what() << std::endl;
        std::_Exit(1);
    }
    Verify(bytes + 6 * stride, 4);
    std::cout << "PASS indexed storage pending=3 revisions=4 rows=16 reuse=1\n";
}

bool Inspect(const vr::PhysicalDevice& gpu, uint32_t loader)
{
    const auto p = gpu.getProperties();
    std::cout << "GPU " << p.deviceName.data() << " type=" << vk::to_string(p.deviceType)
              << " vendor=" << p.vendorID << " device=" << p.deviceID << " api=" << Version(p.apiVersion)
              << " driverRaw=" << p.driverVersion << "\n";
    const auto extensions = gpu.enumerateDeviceExtensionProperties();
    auto has = [&](const char* name) {
        return std::any_of(extensions.begin(), extensions.end(), [&](const auto& e) {
            return !std::strcmp(e.extensionName, name);
        });
    };
    const bool portable = has("VK_KHR_portability_subset");
    std::cout << "extensions swapchain=" << has("VK_KHR_swapchain") << " budget=" << has("VK_EXT_memory_budget")
              << " AS=" << has("VK_KHR_acceleration_structure") << " rayQuery=" << has("VK_KHR_ray_query")
              << " rayPipeline=" << has("VK_KHR_ray_tracing_pipeline") << " portability=" << portable << "\n";
    const auto heaps = gpu.getMemoryProperties();
    for (uint32_t i = 0; i < heaps.memoryHeapCount; ++i)
        std::cout << "heap " << i << " MiB=" << (heaps.memoryHeaps[i].size >> 20)
                  << " flags=" << vk::to_string(heaps.memoryHeaps[i].flags) << "\n";
    const auto queues = gpu.getQueueFamilyProperties();
    uint32_t family = UINT32_MAX;
    for (uint32_t i = 0; i < queues.size(); ++i) {
        std::cout << "queue " << i << " count=" << queues[i].queueCount
                  << " flags=" << vk::to_string(queues[i].queueFlags) << "\n";
        if (family == UINT32_MAX && (queues[i].queueFlags & vk::QueueFlagBits::eCompute)) family = i;
    }
    const auto api = std::min(loader, p.apiVersion);
    if (api >= VK_API_VERSION_1_2) {
        const auto props = gpu.getProperties2<vk::PhysicalDeviceProperties2, vk::PhysicalDeviceDriverProperties>();
        const auto& d = props.get<vk::PhysicalDeviceDriverProperties>();
        std::cout << "driver=" << d.driverName.data() << " " << d.driverInfo.data() << "\n";
    }
    if (api < VK_API_VERSION_1_3) {
        std::cout << "SKIP storage probe requires Vulkan 1.3\n";
        return false;
    }
    const auto chain = gpu.getFeatures2<vk::PhysicalDeviceFeatures2, vk::PhysicalDeviceVulkan12Features,
                                        vk::PhysicalDeviceVulkan13Features>();
    const auto& f = chain.get<vk::PhysicalDeviceVulkan12Features>();
    const auto& g = chain.get<vk::PhysicalDeviceVulkan13Features>();
    std::cout << "sync2=" << g.synchronization2 << " timeline=" << f.timelineSemaphore
              << " storageNonUniform=" << f.shaderStorageBufferArrayNonUniformIndexing
              << " sampledNonUniform=" << f.shaderSampledImageArrayNonUniformIndexing
              << " runtimeArrays=" << f.runtimeDescriptorArray << " deviceAddress=" << f.bufferDeviceAddress
              << " indirectCount=" << f.drawIndirectCount << " dynamicRendering=" << g.dynamicRendering
              << " maxStageStorage=" << p.limits.maxPerStageDescriptorStorageBuffers
              << " maxStageImages=" << p.limits.maxPerStageDescriptorSampledImages << "\n";
    if (!g.synchronization2 || !f.timelineSemaphore || !f.shaderStorageBufferArrayNonUniformIndexing ||
        p.limits.maxPerStageDescriptorStorageBuffers < 5 || family == UINT32_MAX) {
        std::cout << "SKIP missing probe capabilities\n";
        return false;
    }
    Probe(gpu, family, portable);
    return true;
}
}

int main()
try {
    std::cout << std::unitbuf << "Hazel scene publication v1 | headless compute only | no RT required\n";
#ifdef _WIN32
    auto loader = LoadLibraryExW(L"vulkan-1.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!loader) throw std::runtime_error("System Vulkan loader unavailable");
    auto proc = reinterpret_cast<PFN_vkGetInstanceProcAddr>(GetProcAddress(loader, "vkGetInstanceProcAddr"));
    if (!proc) throw std::runtime_error("Missing Vulkan entry point");
    vr::Context context(proc);
#else
    vr::Context context;
#endif
    const uint32_t api = context.getDispatcher()->vkEnumerateInstanceVersion ?
        context.enumerateInstanceVersion() : VK_API_VERSION_1_0;
    std::cout << "loader=" << Version(api) << "\n";
    vk::ApplicationInfo app("Hazel publication", 1, nullptr, 0, std::min(api, VK_API_VERSION_1_3));
    vk::InstanceCreateInfo info({}, &app);
#ifdef __APPLE__
    const char* portability = "VK_KHR_portability_enumeration";
    info.setPEnabledExtensionNames(portability).setFlags(vk::InstanceCreateFlagBits::eEnumeratePortabilityKHR);
    std::cout << "Translation check only. No native Vulkan qualification.\n";
#endif
    vr::Instance instance(context, info);
    bool ran = false, failed = false;
    for (const auto& gpu : instance.enumeratePhysicalDevices()) {
        try { ran |= Inspect(gpu, api); }
        catch (const std::exception& error) { failed = true; std::cout << "FAIL " << error.what() << "\n"; }
    }
    if (!ran && !failed) std::cout << "NO ELIGIBLE DEVICE\n";
    return failed ? 1 : ran ? 0 : 2;
} catch (const std::exception& error) {
    std::cout << "FAIL " << error.what() << "\n";
    return 1;
}
