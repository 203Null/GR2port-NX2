// SPDX-License-Identifier: GPL-2.0-or-later
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <switch.h>
#include <vulkan/vulkan.h>

#include "merged_draws_comp.h"

#define COUNT(a) (sizeof(a) / sizeof((a)[0]))
#define SENTINEL UINT32_C(0xdeadbeef)
#ifdef GR2_USB_IN_PROCESS
int gr2UsbMain(void);
#endif
#define VK_CHECK(call) do { \
    VkResult status = (call); \
    if (status != VK_SUCCESS) { \
        fprintf(log, "%s = %d\n", #call, status); \
        goto cleanup; \
    } \
} while (0)

// Keep the layouts in step with graphics/gr2port/merged_draws.cpp and its shader.
struct Draw {
    uint32_t first_index, index_count, merged, record;
};
struct Push {
    VkDeviceAddress mesh_indices, draws, merged;
};
struct Data {
    uint32_t indices[128];
    _Alignas(16) struct Draw draws[6];
    uint32_t merged[256];
};
_Static_assert(sizeof(struct Draw) == 16, "Draw stride");
_Static_assert(sizeof(struct Push) == 24, "Push constant size");

static const struct Draw draws[] = {
    {6, 130, 16, 0x1234},     // All lanes and a second loop iteration.
    {13, 5, 3, 0xa3f1},      // Odd source start and count.
    {145, 8, 150, 0xffff},   // Odd source start, even count, maximum record.
    {248, 7, 246, 0x0000},   // Even source start, odd count, near input/output end.
    {255, 1, 243, 0x8271},   // Last available index, no read of the next word.
    {0, 0, 200, 0xff00},     // Empty workgroup must preserve its destination.
};

static uint16_t index_at(uint32_t i) {
    return (uint16_t)(0x71ac + 0x6deb * i);
}

static bool run_device(FILE *log, VkPhysicalDevice gpu, uint32_t family) {
    bool passed = false;
    VkDevice device = VK_NULL_HANDLE;
    VkBuffer buffer = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    VkPipelineLayout layout = VK_NULL_HANDLE;
    VkShaderModule shader = VK_NULL_HANDLE;
    VkPipeline pipeline = VK_NULL_HANDLE;
    VkCommandPool pool = VK_NULL_HANDLE;
    VkFence fence = VK_NULL_HANDLE;
    void *mapping = NULL;
    VkPhysicalDeviceVulkan12Features features = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES,
        .bufferDeviceAddress = VK_TRUE,
    };
    const float priority = 1.0f;
    const VkDeviceQueueCreateInfo queue_info = {
        .sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
        .queueFamilyIndex = family, .queueCount = 1, .pQueuePriorities = &priority,
    };
    const VkDeviceCreateInfo device_info = {
        .sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .pNext = &features,
        .queueCreateInfoCount = 1, .pQueueCreateInfos = &queue_info,
    };
    VK_CHECK(vkCreateDevice(gpu, &device_info, NULL, &device));
    VkQueue queue;
    vkGetDeviceQueue(device, family, 0, &queue);

    const VkBufferCreateInfo buffer_info = {
        .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = sizeof(struct Data),
        .usage = VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
    };
    VK_CHECK(vkCreateBuffer(device, &buffer_info, NULL, &buffer));
    VkMemoryRequirements req;
    vkGetBufferMemoryRequirements(device, buffer, &req);
    VkPhysicalDeviceMemoryProperties mem_props;
    vkGetPhysicalDeviceMemoryProperties(gpu, &mem_props);
    uint32_t type = UINT32_MAX;
    for (uint32_t i = 0; i < mem_props.memoryTypeCount; ++i) {
        if ((req.memoryTypeBits & (UINT32_C(1) << i)) &&
            (mem_props.memoryTypes[i].propertyFlags & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT)) {
            type = i;
            if (mem_props.memoryTypes[i].propertyFlags & VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)
                break;
        }
    }
    if (type == UINT32_MAX) {
        fputs("No host-visible storage buffer memory\n", log);
        goto cleanup;
    }
    const VkMemoryAllocateFlagsInfo flags = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO,
        .flags = VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT,
    };
    const VkMemoryAllocateInfo memory_info = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .pNext = &flags,
        .allocationSize = req.size, .memoryTypeIndex = type,
    };
    VK_CHECK(vkAllocateMemory(device, &memory_info, NULL, &memory));
    VK_CHECK(vkBindBufferMemory(device, buffer, memory, 0));
    VK_CHECK(vkMapMemory(device, memory, 0, VK_WHOLE_SIZE, 0, &mapping));
    const VkBufferDeviceAddressInfo address_info = {
        .sType = VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO, .buffer = buffer,
    };
    const VkDeviceAddress base = vkGetBufferDeviceAddress(device, &address_info);
    if (!base || base % 16) {
        fputs("Missing or unaligned device address\n", log);
        goto cleanup;
    }
    struct Data *data = mapping;
    for (uint32_t i = 0; i < COUNT(data->indices); ++i)
        data->indices[i] = (uint32_t)index_at(2 * i) | ((uint32_t)index_at(2 * i + 1) << 16);
    memcpy(data->draws, draws, sizeof(draws));
    uint32_t expected[COUNT(data->merged)];
    for (size_t i = 0; i < COUNT(expected); ++i)
        data->merged[i] = expected[i] = SENTINEL;
    for (size_t d = 0; d < COUNT(draws); ++d)
        for (uint32_t i = 0; i < draws[d].index_count; ++i)
            expected[draws[d].merged + i] = (draws[d].record << 16) |
                                            index_at(draws[d].first_index + i);
    const VkMappedMemoryRange mapped = {
        .sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE, .memory = memory, .size = VK_WHOLE_SIZE,
    };
    const bool coherent = mem_props.memoryTypes[type].propertyFlags & VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    if (!coherent)
        VK_CHECK(vkFlushMappedMemoryRanges(device, 1, &mapped));

    const VkPushConstantRange range = {.stageFlags = VK_SHADER_STAGE_COMPUTE_BIT, .size = sizeof(struct Push)};
    const VkPipelineLayoutCreateInfo layout_info = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        .pushConstantRangeCount = 1, .pPushConstantRanges = &range,
    };
    VK_CHECK(vkCreatePipelineLayout(device, &layout_info, NULL, &layout));
    const VkShaderModuleCreateInfo shader_info = {
        .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
        .codeSize = sizeof(MERGED_DRAWS_COMP), .pCode = MERGED_DRAWS_COMP,
    };
    VK_CHECK(vkCreateShaderModule(device, &shader_info, NULL, &shader));
    const VkComputePipelineCreateInfo pipeline_info = {
        .sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO, .layout = layout,
        .stage = {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
                  .stage = VK_SHADER_STAGE_COMPUTE_BIT, .module = shader, .pName = "main"},
    };
    VK_CHECK(vkCreateComputePipelines(device, VK_NULL_HANDLE, 1, &pipeline_info, NULL, &pipeline));
    const VkCommandPoolCreateInfo pool_info = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, .queueFamilyIndex = family,
    };
    VK_CHECK(vkCreateCommandPool(device, &pool_info, NULL, &pool));
    VkCommandBuffer command;
    const VkCommandBufferAllocateInfo commands_info = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
        .commandPool = pool, .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1,
    };
    VK_CHECK(vkAllocateCommandBuffers(device, &commands_info, &command));
    const VkCommandBufferBeginInfo begin = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
    };
    VK_CHECK(vkBeginCommandBuffer(command, &begin));
    const struct Push push = {
        base + offsetof(struct Data, indices), base + offsetof(struct Data, draws),
        base + offsetof(struct Data, merged),
    };
    vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline);
    vkCmdPushConstants(command, layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(push), &push);
    vkCmdDispatch(command, COUNT(draws), 1, 1);
    const VkMemoryBarrier readback = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER,
        .srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT, .dstAccessMask = VK_ACCESS_HOST_READ_BIT,
    };
    vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_HOST_BIT,
                         0, 1, &readback, 0, NULL, 0, NULL);
    VK_CHECK(vkEndCommandBuffer(command));
    const VkFenceCreateInfo fence_info = {.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    VK_CHECK(vkCreateFence(device, &fence_info, NULL, &fence));
    const VkSubmitInfo submit = {
        .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &command,
    };
    fprintf(log, "Submitting %u workgroups with BDA on family %u (host coherent=%u)\n",
            (unsigned)COUNT(draws), family, coherent);
    VK_CHECK(vkQueueSubmit(queue, 1, &submit, fence));
    VK_CHECK(vkWaitForFences(device, 1, &fence, VK_TRUE, UINT64_MAX));
    if (!coherent)
        VK_CHECK(vkInvalidateMappedMemoryRanges(device, 1, &mapped));
    unsigned matched_indices = 0;
    unsigned matched_sentinels = 0;
    for (size_t i = 0; i < COUNT(expected); ++i) {
        if (data->merged[i] != expected[i]) {
            fprintf(log, "word %zu: GPU %08x expected %08x\n", i, data->merged[i], expected[i]);
        } else if (expected[i] == SENTINEL) {
            ++matched_sentinels;
        } else {
            ++matched_indices;
        }
    }
    bool input_ok = memcmp(data->draws, draws, sizeof(draws)) == 0;
    for (uint32_t i = 0; i < COUNT(data->indices); ++i)
        input_ok &= data->indices[i] == ((uint32_t)index_at(2 * i) | ((uint32_t)index_at(2 * i + 1) << 16));
    fprintf(log, "GPU readback: %u/151 merged indices, %u/105 sentinel words, inputs %s\n",
            matched_indices, matched_sentinels, input_ok ? "unchanged" : "modified");
    passed = matched_indices == 151 && matched_sentinels == 105 && input_ok;

cleanup:
    if (fence) vkDestroyFence(device, fence, NULL);
    if (pool) vkDestroyCommandPool(device, pool, NULL);
    if (pipeline) vkDestroyPipeline(device, pipeline, NULL);
    if (shader) vkDestroyShaderModule(device, shader, NULL);
    if (layout) vkDestroyPipelineLayout(device, layout, NULL);
    if (mapping) vkUnmapMemory(device, memory);
    if (buffer) vkDestroyBuffer(device, buffer, NULL);
    if (memory) vkFreeMemory(device, memory, NULL);
    if (device) vkDestroyDevice(device, NULL);
    return passed;
}

static bool probe(FILE *log) {
    bool passed = false;
    VkInstance instance = VK_NULL_HANDLE;
    const VkApplicationInfo app = {
        .sType = VK_STRUCTURE_TYPE_APPLICATION_INFO,
        .pApplicationName = "GR2port merged draw dispatch", .apiVersion = VK_API_VERSION_1_3,
    };
    const VkInstanceCreateInfo info = {
        .sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo = &app,
    };
    VK_CHECK(vkCreateInstance(&info, NULL, &instance));
    VkPhysicalDevice gpu;
    uint32_t count = 1;
    VK_CHECK(vkEnumeratePhysicalDevices(instance, &count, &gpu));
    if (!count) {
        fputs("No Vulkan physical device\n", log);
        goto cleanup;
    }
    VkPhysicalDeviceProperties props;
    vkGetPhysicalDeviceProperties(gpu, &props);
    fprintf(log, "GPU: %s (%u.%u.%u)\n", props.deviceName, VK_API_VERSION_MAJOR(props.apiVersion),
            VK_API_VERSION_MINOR(props.apiVersion), VK_API_VERSION_PATCH(props.apiVersion));
    VkQueueFamilyProperties families[16];
    count = COUNT(families);
    vkGetPhysicalDeviceQueueFamilyProperties(gpu, &count, families);
    for (uint32_t i = 0; i < count; ++i) {
        if (families[i].queueCount && (families[i].queueFlags & VK_QUEUE_COMPUTE_BIT)) {
            passed = run_device(log, gpu, i);
            goto cleanup;
        }
    }
    fputs("No compute queue\n", log);
cleanup:
    if (instance) vkDestroyInstance(instance, NULL);
    return passed;
}

int main(int argc, char **argv) {
    const char *path = "sdmc:/gr2port-switch2-dispatch.log";
    FILE *log = fopen(path, "w");
    if (log) setvbuf(log, NULL, _IOLBF, 0);
    FILE *report = log ? log : stderr;
    fputs("GR2port / Switch 2 GPU dispatch\n", report);
#ifdef GR2_MATURE_MTP
    fputs("USB transport: GRR runtime OunceMTP (in process)\n", report);
#endif
    const bool passed = probe(report);
    fprintf(report, "Result: %s\n", passed ? "PASS" : "FAIL");
    const bool saved = log && fclose(log) == 0;
#ifdef GR2_USB_IN_PROCESS
    (void)argc;
    (void)argv;
    if (!saved) fputs("Could not save GPU dispatch report\n", stderr);
    return gr2UsbMain();
#else
    const bool usb_return = argc > 1 && strcmp(argv[1], "--gr2-usb-return") == 0 &&
                            envHasNextLoad();
    consoleInit(NULL);
    printf("GR2port / Switch 2 GPU dispatch\n\n%s\n%s\n\n%s\n",
           passed ? "PASS: 151 indices and 105 sentinel words" : "FAIL",
           saved ? path : "Could not write SD log",
           usb_return ? "Returning to GR2port USB." : "Press + to exit.");
    padConfigureInput(1, HidNpadStyleSet_NpadStandard);
    PadState pad;
    padInitializeDefault(&pad);
    const uint64_t display_since = armGetSystemTick();
    while (appletMainLoop()) {
        consoleUpdate(NULL);
        if (usb_return && armTicksToNs(armGetSystemTick() - display_since) >= UINT64_C(2000000000))
            break;
        padUpdate(&pad);
        if (padGetButtonsDown(&pad) & HidNpadButton_Plus) break;
    }
    consoleExit(NULL);
    if (usb_return)
        envSetNextLoad("sdmc:/switch/GR2port-Switch2-USB.nro", "");
    return passed ? 0 : 1;
#endif
}
