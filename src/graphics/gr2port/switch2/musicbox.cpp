// SPDX-License-Identifier: GPL-2.0-or-later
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>
#include <vulkan/vulkan.h>

#include "graphics/gr2port/scene.h"
#include "world_frag.h"
#include "world_vert.h"

extern "C" int gr2UsbMain(void);

#ifdef GR2_NATIVE_PRESENT
#include <vulkan/vulkan_vi.h>
#include "graphics/gr2port/scene_ring.h"
#include "graphics/gr2port/switch2/horizon-window.h"
#endif

namespace {

constexpr uint32_t Size = 480;
constexpr uint32_t Pixels = Size * Size;
constexpr char Input[] = "sdmc:/switch/gr2port/app0/gr2port-musicbox.gpu";
#ifdef GR2_NATIVE_PRESENT
constexpr char Output[] = "sdmc:/switch/gr2port/gr2port-musicbox-native.ppm";
constexpr char Report[] = "sdmc:/switch/gr2port/gr2port-switch2-world-native.log";
#else
constexpr char Output[] = "sdmc:/switch/gr2port/gr2port-musicbox.ppm";
constexpr char Report[] = "sdmc:/switch/gr2port/gr2port-switch2-world.log";
#endif
constexpr std::array Formats{VK_FORMAT_R8G8B8A8_SRGB, VK_FORMAT_R16G16_SFLOAT,
                             VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_D32_SFLOAT};

struct Vertex {
    float position[3];
    float uv[2];
    uint32_t normal;
};

struct InputHeader {
    char magic[8];
    uint32_t vertices, indices, width, height;
    float view[16], clip[16];
};

static_assert(sizeof(Vertex) == 24);
static_assert(sizeof(InputHeader) == 152);

struct Buffer {
    VkBuffer handle{};
    VkDeviceMemory memory{};
    void* map{};
};

struct Image {
    VkImage handle{};
    VkDeviceMemory memory{};
    VkImageView view{};
};

void Check(VkResult status, const char* operation) {
    if (status != VK_SUCCESS) {
        throw std::runtime_error(std::string(operation) + " = " + std::to_string(status));
    }
}

#define VK(call) Check((call), #call)

struct Render {
    VkInstance instance{};
    VkPhysicalDevice gpu{};
    VkDevice device{};
    VkQueue queue{};
    uint32_t family{};
    VkPhysicalDeviceMemoryProperties memory_properties{};
    VkCommandPool commands{};
    VkCommandBuffer cmd{};
    VkDescriptorSetLayout descriptor_layout{};
    VkDescriptorPool descriptors{};
    VkDescriptorSet descriptor{};
    VkPipelineLayout layout{};
    VkPipeline pipeline{};
    VkSampler sampler{};
    VkShaderModule vertex{}, fragment{};
    std::array<Image, 5> images{};
    Buffer upload{}, readback{};
#ifdef GR2_NATIVE_PRESENT
    Buffer scene{};
    VkSurfaceKHR surface{};
    VkSwapchainKHR swapchain{};
    VkSemaphore acquired{}, ready{};
#endif

    ~Render() {
        if (device) {
            vkDeviceWaitIdle(device);
            if (commands) vkDestroyCommandPool(device, commands, nullptr);
            if (pipeline) vkDestroyPipeline(device, pipeline, nullptr);
            if (layout) vkDestroyPipelineLayout(device, layout, nullptr);
            if (vertex) vkDestroyShaderModule(device, vertex, nullptr);
            if (fragment) vkDestroyShaderModule(device, fragment, nullptr);
            if (descriptors) vkDestroyDescriptorPool(device, descriptors, nullptr);
            if (descriptor_layout) vkDestroyDescriptorSetLayout(device, descriptor_layout, nullptr);
            if (sampler) vkDestroySampler(device, sampler, nullptr);
#ifdef GR2_NATIVE_PRESENT
            if (acquired) vkDestroySemaphore(device, acquired, nullptr);
            if (ready) vkDestroySemaphore(device, ready, nullptr);
            if (swapchain) vkDestroySwapchainKHR(device, swapchain, nullptr);
#endif
            for (const auto& img : images) {
                if (img.view) vkDestroyImageView(device, img.view, nullptr);
                if (img.handle) vkDestroyImage(device, img.handle, nullptr);
                if (img.memory) vkFreeMemory(device, img.memory, nullptr);
            }
            for (const auto& buf : {upload, readback
#ifdef GR2_NATIVE_PRESENT
                                    , scene
#endif
                                   }) {
                if (buf.map) vkUnmapMemory(device, buf.memory);
                if (buf.handle) vkDestroyBuffer(device, buf.handle, nullptr);
                if (buf.memory) vkFreeMemory(device, buf.memory, nullptr);
            }
            vkDestroyDevice(device, nullptr);
        }
#ifdef GR2_NATIVE_PRESENT
        if (surface) vkDestroySurfaceKHR(instance, surface, nullptr);
#endif
        if (instance) vkDestroyInstance(instance, nullptr);
    }

    void Start(FILE* log) {
        const VkApplicationInfo app{.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO,
                                    .pApplicationName = "GR2port World",
                                    .apiVersion = VK_API_VERSION_1_3};
        VkInstanceCreateInfo instance_info{.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,
                                           .pApplicationInfo = &app};
#ifdef GR2_NATIVE_PRESENT
        const std::array extensions{VK_KHR_SURFACE_EXTENSION_NAME, VK_NN_VI_SURFACE_EXTENSION_NAME};
        instance_info.enabledExtensionCount = extensions.size();
        instance_info.ppEnabledExtensionNames = extensions.data();
#endif
        VK(vkCreateInstance(&instance_info, nullptr, &instance));
#ifdef GR2_NATIVE_PRESENT
        auto* const window = gr2_horizon_window();
        if (!window) throw std::runtime_error("No Horizon window");
        const VkViSurfaceCreateInfoNN vi{.sType = VK_STRUCTURE_TYPE_VI_SURFACE_CREATE_INFO_NN, .window = window};
        VK(vkCreateViSurfaceNN(instance, &vi, nullptr, &surface));
#endif
        uint32_t count = 0;
        VK(vkEnumeratePhysicalDevices(instance, &count, nullptr));
        if (count == 0) throw std::runtime_error("No Vulkan device");
        std::vector<VkPhysicalDevice> devices(count);
        VK(vkEnumeratePhysicalDevices(instance, &count, devices.data()));
        gpu = devices.front();
        VkPhysicalDeviceProperties props{};
        vkGetPhysicalDeviceProperties(gpu, &props);
        fprintf(log, "%s, Vulkan %u.%u\n", props.deviceName, VK_API_VERSION_MAJOR(props.apiVersion),
                VK_API_VERSION_MINOR(props.apiVersion));
        vkGetPhysicalDeviceQueueFamilyProperties(gpu, &count, nullptr);
        std::vector<VkQueueFamilyProperties> families(count);
        vkGetPhysicalDeviceQueueFamilyProperties(gpu, &count, families.data());
        for (; family < count; ++family) {
            if (!(families[family].queueFlags & VK_QUEUE_GRAPHICS_BIT)) continue;
#ifdef GR2_NATIVE_PRESENT
            VkBool32 supported = VK_FALSE;
            VK(vkGetPhysicalDeviceSurfaceSupportKHR(gpu, family, surface, &supported));
            if (!supported) continue;
#endif
            break;
        }
        if (family == count) throw std::runtime_error("No graphics queue");
        constexpr float Priority = 1;
        VkPhysicalDeviceVulkan13Features features13{
            .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES,
            .dynamicRendering = VK_TRUE,
        };
        VkPhysicalDeviceVulkan12Features features12{
            .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES,
            .pNext = &features13,
            .shaderSampledImageArrayNonUniformIndexing = VK_TRUE,
            .runtimeDescriptorArray = VK_TRUE,
            .bufferDeviceAddress = VK_TRUE,
        };
        const VkDeviceQueueCreateInfo queue_info{
            .sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
            .queueFamilyIndex = family, .queueCount = 1, .pQueuePriorities = &Priority,
        };
        VkDeviceCreateInfo device_info{.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,
                                       .pNext = &features12, .queueCreateInfoCount = 1,
                                       .pQueueCreateInfos = &queue_info};
#ifdef GR2_NATIVE_PRESENT
        const char* swapchain_extension = VK_KHR_SWAPCHAIN_EXTENSION_NAME;
        device_info.enabledExtensionCount = 1;
        device_info.ppEnabledExtensionNames = &swapchain_extension;
#endif
        VK(vkCreateDevice(gpu, &device_info, nullptr, &device));
        vkGetDeviceQueue(device, family, 0, &queue);
        vkGetPhysicalDeviceMemoryProperties(gpu, &memory_properties);
        const VkCommandPoolCreateInfo pool_info{.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
                                               .queueFamilyIndex = family};
        VK(vkCreateCommandPool(device, &pool_info, nullptr, &commands));
        const VkCommandBufferAllocateInfo cmd_info{
            .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = commands,
            .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1,
        };
        VK(vkAllocateCommandBuffers(device, &cmd_info, &cmd));
    }

    void Allocate(VkDeviceMemory& memory, const VkMemoryRequirements& req, VkMemoryPropertyFlags required,
                  bool address) const {
        for (uint32_t type = 0; type < memory_properties.memoryTypeCount; ++type) {
            const auto flags = memory_properties.memoryTypes[type].propertyFlags;
            if (!(req.memoryTypeBits & (UINT32_C(1) << type)) || (flags & required) != required) continue;
            const VkMemoryAllocateFlagsInfo address_info{
                .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO,
                .flags = VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT,
            };
            const VkMemoryAllocateInfo info{.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
                                            .pNext = address ? &address_info : nullptr,
                                            .allocationSize = req.size, .memoryTypeIndex = type};
            VK(vkAllocateMemory(device, &info, nullptr, &memory));
            return;
        }
        throw std::runtime_error("No compatible Vulkan memory type");
    }

    void MakeBuffer(Buffer& buf, VkDeviceSize size, VkBufferUsageFlags usage) const {
        const VkBufferCreateInfo info{.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = size,
                                      .usage = usage};
        VK(vkCreateBuffer(device, &info, nullptr, &buf.handle));
        VkMemoryRequirements req{};
        vkGetBufferMemoryRequirements(device, buf.handle, &req);
        Allocate(buf.memory, req, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                 (usage & VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT) != 0);
        VK(vkBindBufferMemory(device, buf.handle, buf.memory, 0));
        VK(vkMapMemory(device, buf.memory, 0, VK_WHOLE_SIZE, 0, &buf.map));
    }

    void MakeImage(Image& img, uint32_t width, uint32_t height, VkFormat format,
                   VkImageUsageFlags usage, VkImageAspectFlags aspect) const {
        const VkImageCreateInfo info{.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
                                     .imageType = VK_IMAGE_TYPE_2D, .format = format,
                                     .extent = {width, height, 1}, .mipLevels = 1, .arrayLayers = 1,
                                     .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL,
                                     .usage = usage};
        VK(vkCreateImage(device, &info, nullptr, &img.handle));
        VkMemoryRequirements req{};
        vkGetImageMemoryRequirements(device, img.handle, &req);
        Allocate(img.memory, req, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, false);
        VK(vkBindImageMemory(device, img.handle, img.memory, 0));
        const VkImageViewCreateInfo view_info{.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
                                              .image = img.handle, .viewType = VK_IMAGE_VIEW_TYPE_2D,
                                              .format = format, .subresourceRange = {aspect, 0, 1, 0, 1}};
        VK(vkCreateImageView(device, &view_info, nullptr, &img.view));
    }

    void MakeDescriptors() {
        const VkSamplerCreateInfo sampler_info{.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
                                               .magFilter = VK_FILTER_LINEAR, .minFilter = VK_FILTER_LINEAR};
        VK(vkCreateSampler(device, &sampler_info, nullptr, &sampler));
        const std::array bindings{
            VkDescriptorSetLayoutBinding{0, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 2,
                                         VK_SHADER_STAGE_FRAGMENT_BIT},
            VkDescriptorSetLayoutBinding{1, VK_DESCRIPTOR_TYPE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT},
            VkDescriptorSetLayoutBinding{2, VK_DESCRIPTOR_TYPE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT},
        };
        const VkDescriptorSetLayoutCreateInfo layout_info{
            .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
            .bindingCount = bindings.size(), .pBindings = bindings.data(),
        };
        VK(vkCreateDescriptorSetLayout(device, &layout_info, nullptr, &descriptor_layout));
        const std::array counts{VkDescriptorPoolSize{VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 2},
                                VkDescriptorPoolSize{VK_DESCRIPTOR_TYPE_SAMPLER, 2}};
        const VkDescriptorPoolCreateInfo pool_info{.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
                                                   .maxSets = 1, .poolSizeCount = counts.size(),
                                                   .pPoolSizes = counts.data()};
        VK(vkCreateDescriptorPool(device, &pool_info, nullptr, &descriptors));
        const VkDescriptorSetAllocateInfo alloc_info{.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
                                                      .descriptorPool = descriptors,
                                                      .descriptorSetCount = 1, .pSetLayouts = &descriptor_layout};
        VK(vkAllocateDescriptorSets(device, &alloc_info, &descriptor));
        const VkDescriptorImageInfo texture{.imageView = images[4].view,
                                            .imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        const std::array textures{texture, texture};
        const VkDescriptorImageInfo sampler_binding{.sampler = sampler};
        const std::array writes{
            VkWriteDescriptorSet{.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = descriptor,
                                 .dstBinding = 0, .descriptorCount = textures.size(),
                                 .descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, .pImageInfo = textures.data()},
            VkWriteDescriptorSet{.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = descriptor,
                                 .dstBinding = 1, .descriptorCount = 1,
                                 .descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER, .pImageInfo = &sampler_binding},
            VkWriteDescriptorSet{.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = descriptor,
                                 .dstBinding = 2, .descriptorCount = 1,
                                 .descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER, .pImageInfo = &sampler_binding},
        };
        vkUpdateDescriptorSets(device, writes.size(), writes.data(), 0, nullptr);
    }

    void MakePipeline() {
        const VkPushConstantRange constants{VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, 24};
        const VkPipelineLayoutCreateInfo layout_info{.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
                                                     .setLayoutCount = 1, .pSetLayouts = &descriptor_layout,
                                                     .pushConstantRangeCount = 1, .pPushConstantRanges = &constants};
        VK(vkCreatePipelineLayout(device, &layout_info, nullptr, &layout));
        const VkShaderModuleCreateInfo vertex_info{.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
                                                    .codeSize = sizeof(WORLD_VERT), .pCode = WORLD_VERT};
        const VkShaderModuleCreateInfo fragment_info{.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
                                                      .codeSize = sizeof(WORLD_FRAG), .pCode = WORLD_FRAG};
        VK(vkCreateShaderModule(device, &vertex_info, nullptr, &vertex));
        VK(vkCreateShaderModule(device, &fragment_info, nullptr, &fragment));
        // world.frag samples one texture from a two-entry table for this fixture.
        constexpr VkSpecializationMapEntry TextureSlotMask{100, 0, sizeof(uint32_t)};
        constexpr uint32_t Mask = 1;
        const VkSpecializationInfo specialization{1, &TextureSlotMask, sizeof(Mask), &Mask};
        const std::array stages{
            VkPipelineShaderStageCreateInfo{.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
                                             .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = vertex, .pName = "main"},
            VkPipelineShaderStageCreateInfo{.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
                                             .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = fragment,
                                             .pName = "main", .pSpecializationInfo = &specialization},
        };
        const VkPipelineVertexInputStateCreateInfo vertices{
            .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
        };
        const VkPipelineInputAssemblyStateCreateInfo assembly{
            .sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
            .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST,
        };
        const VkViewport vp{0, static_cast<float>(Size), static_cast<float>(Size), -static_cast<float>(Size), 0, 1};
        const VkRect2D rect{{0, 0}, {Size, Size}};
        const VkPipelineViewportStateCreateInfo viewport{.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
                                                         .viewportCount = 1, .pViewports = &vp,
                                                         .scissorCount = 1, .pScissors = &rect};
        const VkPipelineRasterizationStateCreateInfo raster{
            .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
            .polygonMode = VK_POLYGON_MODE_FILL, .cullMode = VK_CULL_MODE_NONE,
            .frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE, .lineWidth = 1,
        };
        const VkPipelineMultisampleStateCreateInfo samples{
            .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
            .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT,
        };
        const VkPipelineDepthStencilStateCreateInfo depth{
            .sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO,
            .depthTestEnable = VK_TRUE, .depthWriteEnable = VK_TRUE, .depthCompareOp = VK_COMPARE_OP_GREATER,
        };
        constexpr VkPipelineColorBlendAttachmentState WriteAll{.colorWriteMask = 0xf};
        constexpr std::array blend_attachments{WriteAll, WriteAll, WriteAll};
        const VkPipelineColorBlendStateCreateInfo blend{
            .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
            .attachmentCount = blend_attachments.size(), .pAttachments = blend_attachments.data(),
        };
        const VkPipelineRenderingCreateInfo rendering{.sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO,
                                                       .colorAttachmentCount = 3, .pColorAttachmentFormats = Formats.data(),
                                                       .depthAttachmentFormat = Formats[3]};
        const VkGraphicsPipelineCreateInfo info{
            .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, .pNext = &rendering,
            .stageCount = stages.size(), .pStages = stages.data(), .pVertexInputState = &vertices,
            .pInputAssemblyState = &assembly, .pViewportState = &viewport, .pRasterizationState = &raster,
            .pMultisampleState = &samples, .pDepthStencilState = &depth, .pColorBlendState = &blend,
            .layout = layout,
        };
        VK(vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &info, nullptr, &pipeline));
    }

    void Transition(const Image& image, VkImageAspectFlags aspect, VkImageLayout old_layout,
                    VkImageLayout new_layout, VkPipelineStageFlags src_stage, VkPipelineStageFlags dst_stage,
                    VkAccessFlags src_access, VkAccessFlags dst_access) const {
        const VkImageMemoryBarrier barrier{
            .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .srcAccessMask = src_access, .dstAccessMask = dst_access,
            .oldLayout = old_layout, .newLayout = new_layout, .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .image = image.handle,
            .subresourceRange = {aspect, 0, 1, 0, 1},
        };
        vkCmdPipelineBarrier(cmd, src_stage, dst_stage, 0, 0, nullptr, 0, nullptr, 1, &barrier);
    }

    void Draw(const InputHeader& input, VkDeviceAddress draws, VkDeviceSize indices, VkDeviceSize texture
#ifdef GR2_NATIVE_PRESENT
              , VkDeviceSize indirect
#endif
              ) const {
        const VkCommandBufferBeginInfo begin{.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
                                             .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
        VK(vkBeginCommandBuffer(cmd, &begin));
        Transition(images[4], VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                   VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                   VK_PIPELINE_STAGE_TRANSFER_BIT, 0, VK_ACCESS_TRANSFER_WRITE_BIT);
        const VkBufferImageCopy texture_region{.bufferOffset = texture,
                                               .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
                                               .imageExtent = {input.width, input.height, 1}};
        vkCmdCopyBufferToImage(cmd, upload.handle, images[4].handle, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                               1, &texture_region);
        Transition(images[4], VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                   VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_TRANSFER_BIT,
                   VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT);
        for (size_t i = 0; i < 3; ++i) {
            Transition(images[i], VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                       VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                       VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT);
        }
        Transition(images[3], VK_IMAGE_ASPECT_DEPTH_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                   VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                   VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT, 0, VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT);
        std::array<VkRenderingAttachmentInfo, 3> colors{};
        for (size_t i = 0; i < colors.size(); ++i) {
            colors[i] = {.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO, .imageView = images[i].view,
                         .imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR,
                         .storeOp = i == 0 ? VK_ATTACHMENT_STORE_OP_STORE : VK_ATTACHMENT_STORE_OP_DONT_CARE};
        }
        colors[0].clearValue.color = {{0.018f, 0.029f, 0.047f, 0}};
        const VkRenderingAttachmentInfo depth{.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
                                               .imageView = images[3].view,
                                               .imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
                                               .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR,
                                               .storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE,
                                               .clearValue = {.depthStencil = {0, 0}}};
        const VkRenderingInfo rendering{.sType = VK_STRUCTURE_TYPE_RENDERING_INFO, .renderArea = {{0, 0}, {Size, Size}},
                                         .layerCount = 1, .colorAttachmentCount = colors.size(),
                                         .pColorAttachments = colors.data(), .pDepthAttachment = &depth};
        vkCmdBeginRendering(cmd, &rendering);
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 0, 1, &descriptor, 0, nullptr);
        const std::array<VkDeviceAddress, 3> push{draws, 0, 0};
        vkCmdPushConstants(cmd, layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                           0, sizeof(push), push.data());
        vkCmdBindIndexBuffer(cmd, upload.handle, indices, VK_INDEX_TYPE_UINT16);
#ifdef GR2_NATIVE_PRESENT
        vkCmdDrawIndexedIndirect(cmd, scene.handle, indirect, 1, sizeof(VkDrawIndexedIndirectCommand));
#else
        vkCmdDrawIndexed(cmd, input.indices, 1, 0, 0, 0);
#endif
        vkCmdEndRendering(cmd);
        Transition(images[0], VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                   VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                   VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT);
        const VkBufferImageCopy color_region{.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
                                             .imageExtent = {Size, Size, 1}};
        vkCmdCopyImageToBuffer(cmd, images[0].handle, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                               readback.handle, 1, &color_region);
        const VkMemoryBarrier host{.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
                                   .dstAccessMask = VK_ACCESS_HOST_READ_BIT};
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0,
                             1, &host, 0, nullptr, 0, nullptr);
        VK(vkEndCommandBuffer(cmd));
        const VkSubmitInfo submit{.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cmd};
        VK(vkQueueSubmit(queue, 1, &submit, VK_NULL_HANDLE));
        VK(vkQueueWaitIdle(queue));
    }

#ifdef GR2_NATIVE_PRESENT
    void Present(FILE* log) {
        VkSurfaceCapabilitiesKHR caps{};
        VK(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(gpu, surface, &caps));
        if (!(caps.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_DST_BIT) || !caps.supportedCompositeAlpha)
            throw std::runtime_error("VI swapchain has no transfer destination");
        uint32_t count = 0;
        VK(vkGetPhysicalDeviceSurfaceFormatsKHR(gpu, surface, &count, nullptr));
        if (!count) throw std::runtime_error("VI swapchain has no format");
        std::vector<VkSurfaceFormatKHR> formats(count);
        VK(vkGetPhysicalDeviceSurfaceFormatsKHR(gpu, surface, &count, formats.data()));
        auto format = formats.front();
        for (auto candidate : formats) {
            if (candidate.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR &&
                (candidate.format == VK_FORMAT_B8G8R8A8_SRGB || candidate.format == VK_FORMAT_R8G8B8A8_SRGB)) {
                format = candidate;
                break;
            }
        }
        if (format.format == VK_FORMAT_UNDEFINED) format.format = VK_FORMAT_B8G8R8A8_UNORM;
        auto extent = caps.currentExtent;
        if (extent.width == UINT32_MAX) {
            gr2_horizon_size(&extent.width, &extent.height);
            extent.width = std::clamp(extent.width, caps.minImageExtent.width, caps.maxImageExtent.width);
            extent.height = std::clamp(extent.height, caps.minImageExtent.height, caps.maxImageExtent.height);
        }
        count = std::max(caps.minImageCount, 3u);
        if (caps.maxImageCount) count = std::min(count, caps.maxImageCount);
        const VkSwapchainCreateInfoKHR info{
            .sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR, .surface = surface,
            .minImageCount = count, .imageFormat = format.format, .imageColorSpace = format.colorSpace,
            .imageExtent = extent, .imageArrayLayers = 1, .imageUsage = VK_IMAGE_USAGE_TRANSFER_DST_BIT,
            .preTransform = caps.currentTransform,
            .compositeAlpha = static_cast<VkCompositeAlphaFlagBitsKHR>(caps.supportedCompositeAlpha &
                                                                      (0u - caps.supportedCompositeAlpha)),
            .presentMode = VK_PRESENT_MODE_FIFO_KHR, .clipped = VK_TRUE,
        };
        VK(vkCreateSwapchainKHR(device, &info, nullptr, &swapchain));
        VK(vkGetSwapchainImagesKHR(device, swapchain, &count, nullptr));
        std::vector<VkImage> surface_images(count);
        VK(vkGetSwapchainImagesKHR(device, swapchain, &count, surface_images.data()));
        const VkSemaphoreCreateInfo sem{.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        VK(vkCreateSemaphore(device, &sem, nullptr, &acquired));
        VK(vkCreateSemaphore(device, &sem, nullptr, &ready));
        uint32_t index = 0;
        const VkResult acquire = vkAcquireNextImageKHR(device, swapchain, 1000000000, acquired, VK_NULL_HANDLE, &index);
        if (acquire != VK_SUBOPTIMAL_KHR) VK(acquire);
        VK(vkResetCommandPool(device, commands, 0));
        const VkCommandBufferBeginInfo begin{.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
                                             .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
        VK(vkBeginCommandBuffer(cmd, &begin));
        const Image target{.handle = surface_images.at(index)};
        Transition(target, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                   VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, VK_ACCESS_TRANSFER_WRITE_BIT);
        const VkClearColorValue clear{{0.018f, 0.029f, 0.047f, 1}};
        const VkImageSubresourceRange full{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        vkCmdClearColorImage(cmd, target.handle, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &clear, 1, &full);
        const VkMemoryBarrier clear_to_blit{.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER,
                                            .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
                                            .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT};
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0,
                             1, &clear_to_blit, 0, nullptr, 0, nullptr);
        const int32_t width = extent.width;
        const int32_t height = extent.height;
        const int32_t square = std::min(width, height);
        const int32_t left = (width - square) / 2;
        const int32_t top = (height - square) / 2;
        const VkImageBlit blit{.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
                               .srcOffsets = {{0, 0, 0}, {Size, Size, 1}},
                               .dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
                               .dstOffsets = {{left, top, 0}, {left + square, top + square, 1}}};
        vkCmdBlitImage(cmd, images[0].handle, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, target.handle,
                       VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit, VK_FILTER_LINEAR);
        Transition(target, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                   VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, VK_PIPELINE_STAGE_TRANSFER_BIT,
                   VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, 0);
        VK(vkEndCommandBuffer(cmd));
        constexpr VkPipelineStageFlags wait = VK_PIPELINE_STAGE_TRANSFER_BIT;
        const VkSubmitInfo submit{.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
                                  .waitSemaphoreCount = 1, .pWaitSemaphores = &acquired, .pWaitDstStageMask = &wait,
                                  .commandBufferCount = 1, .pCommandBuffers = &cmd, .signalSemaphoreCount = 1,
                                  .pSignalSemaphores = &ready};
        VK(vkQueueSubmit(queue, 1, &submit, VK_NULL_HANDLE));
        const VkPresentInfoKHR present{.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR, .waitSemaphoreCount = 1,
                                       .pWaitSemaphores = &ready, .swapchainCount = 1, .pSwapchains = &swapchain,
                                       .pImageIndices = &index};
        const VkResult presented = vkQueuePresentKHR(queue, &present);
        if (presented != VK_SUBOPTIMAL_KHR) VK(presented);
        VK(vkQueueWaitIdle(queue));
        fprintf(log, "VI swapchain: %ux%u FIFO, present result %d, format %d\n",
                extent.width, extent.height, presented, format.format);
        gr2_horizon_preview();
    }
#endif
};

void Read(FILE* f, void* dest, size_t size) {
    if (fread(dest, 1, size, f) != size) throw std::runtime_error("Truncated mesh/texture input");
}

void Frame(FILE* log) {
    std::unique_ptr<FILE, decltype(&fclose)> data(fopen(Input, "rb"), fclose);
    if (!data) throw std::runtime_error("Missing app0/gr2port-musicbox.gpu");
    InputHeader input{};
    Read(data.get(), &input, sizeof(input));
    if (memcmp(input.magic, "GR2MW01!", 8) != 0 || !input.vertices || input.vertices > 65536 ||
        !input.indices || input.indices > 600000 || input.indices % 3 ||
        !input.width || !input.height || input.width > 2048 || input.height > 2048) {
        throw std::runtime_error("Invalid mesh/texture header");
    }
    fprintf(log, "Asset: musicbox_md_01; %u vertices; %u triangles; music_box_oc_01_c %ux%u\n",
            input.vertices, input.indices / 3, input.width, input.height);
    Render render;
    render.Start(log);
    using Gr2Port::Scene::Draw;
    constexpr size_t Vertices = sizeof(Draw);
    const size_t vertices_size = input.vertices * sizeof(Vertex);
    const size_t indices = Vertices + vertices_size;
    const size_t indices_size = input.indices * sizeof(uint16_t);
    const size_t texture = (indices + indices_size + 3) & ~size_t{3};
    const size_t texture_size = input.width * input.height * 4;
    render.MakeBuffer(render.upload, texture + texture_size, VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT |
                      VK_BUFFER_USAGE_INDEX_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
    render.MakeBuffer(render.readback, Pixels * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    auto* upload = static_cast<uint8_t*>(render.upload.map);
    Read(data.get(), upload + Vertices, vertices_size);
    Read(data.get(), upload + indices, indices_size);
    Read(data.get(), upload + texture, texture_size);
    if (fgetc(data.get()) != EOF) throw std::runtime_error("Unexpected mesh/texture trailing data");
    const auto* index_data = reinterpret_cast<const uint16_t*>(upload + indices);
    for (size_t i = 0; i < input.indices; ++i) {
        if (index_data[i] >= input.vertices) throw std::runtime_error("Invalid vertex index");
    }
    const VkBufferDeviceAddressInfo address_info{.sType = VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO,
                                                .buffer = render.upload.handle};
    const VkDeviceAddress base = vkGetBufferDeviceAddress(render.device, &address_info);
    if (!base || base % 16) throw std::runtime_error("Invalid scene buffer address");
    Draw draw{};
    memcpy(draw.world_view, input.view, sizeof(input.view));
    memcpy(draw.world_view_projection, input.clip, sizeof(input.clip));
    for (auto& value : draw.color_scale) value = 1;
    draw.texcoord_transform[2] = draw.texcoord_transform[3] = 1;
    draw.vertices = base + Vertices;
    draw.stride = sizeof(Vertex);
    draw.texcoord = (2 << 8) | offsetof(Vertex, uv);
    draw.normal = (1 << 8) | offsetof(Vertex, normal);
    draw.texture = 1;
    memcpy(upload, &draw, sizeof(draw));
    for (size_t i = 0; i < 3; ++i) {
        render.MakeImage(render.images[i], Size, Size, Formats[i], VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
                         VK_IMAGE_USAGE_TRANSFER_SRC_BIT, VK_IMAGE_ASPECT_COLOR_BIT);
    }
    render.MakeImage(render.images[3], Size, Size, Formats[3], VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT,
                     VK_IMAGE_ASPECT_DEPTH_BIT);
    render.MakeImage(render.images[4], input.width, input.height, VK_FORMAT_R8G8B8A8_SRGB,
                     VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, VK_IMAGE_ASPECT_COLOR_BIT);
    render.MakeDescriptors();
    render.MakePipeline();
    fputs("Upstream world.vert + world.frag; three G-buffer targets; reverse depth\n", log);
#ifdef GR2_NATIVE_PRESENT
    using namespace Gr2Port;
    const Scene::Room room{.draws = 1};
    const VkDeviceSize slot_bytes = SceneRing::SlotBytes(room);
    render.MakeBuffer(render.scene, slot_bytes * SceneRing::Slots, VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT |
                      VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT);
    const VkBufferDeviceAddressInfo scene_address{.sType = VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO,
                                                  .buffer = render.scene.handle};
    const auto scene_gpu = vkGetBufferDeviceAddress(render.device, &scene_address);
    if (!scene_gpu || scene_gpu % 16) throw std::runtime_error("Invalid SceneRing buffer address");
    auto* scene_cpu = static_cast<uint8_t*>(render.scene.map);
    for (uint32_t i = 0; i < SceneRing::Slots; ++i) {
        SceneRing::Attach(i, {scene_cpu + slot_bytes * i, scene_gpu + slot_bytes * i, room});
    }
    auto* write_frame = SceneRing::Begin();
    if (!write_frame) throw std::runtime_error("SceneRing had no write slot");
    Scene::Header header{};
    header.frame = 1;
    header.room = room;
    header.draw_commands[static_cast<uint32_t>(Scene::DrawList::Opaque)] = 1;
    memcpy(write_frame, &header, sizeof(header));
    memcpy(write_frame + Scene::DrawsOffset, &draw, sizeof(draw));
    const Scene::Command command{input.indices, 1, 0, 0, 0};
    static_assert(sizeof(command) == sizeof(VkDrawIndexedIndirectCommand));
    const auto command_offset = Scene::CommandsOffset(room);
    memcpy(write_frame + command_offset, &command, sizeof(command));
    SceneRing::SlotCommands(SceneRing::WritingSlot()).draws.assign(1, command);
    SceneRing::Publish(1, false);
    SceneRing::Packet frame{};
    if (!SceneRing::Take(0, frame) || frame.frame != 1 || frame.data != write_frame)
        throw std::runtime_error("SceneRing did not return the published frame");
    fprintf(log, "Upstream SceneRing published and consumed frame %llu, slot %u, %u indices\n",
            static_cast<unsigned long long>(frame.frame), frame.slot, command.index_count);
    render.Draw(input, frame.address + Scene::DrawsOffset, indices, texture,
                slot_bytes * frame.slot + command_offset);
    SceneRing::Release(frame.slot);
#else
    render.Draw(input, base, indices, texture);
#endif
    size_t coverage = 0;
    size_t varied = 0;
    uint32_t checksum = 2166136261u;
    const auto* rgba = static_cast<const uint8_t*>(render.readback.map);
    std::vector<uint8_t> rgb(Pixels * 3);
    std::array<uint8_t, 3> first{};
    for (size_t i = 0; i < Pixels; ++i) {
        memcpy(rgb.data() + 3*i, rgba + 4*i, 3);
        if (rgba[4*i + 3] == 255) {
            if (!coverage) memcpy(first.data(), rgba + 4*i, 3);
            ++coverage;
            if (memcmp(first.data(), rgba + 4*i, 3)) ++varied;
        }
        for (size_t c = 0; c < 3; ++c) checksum = (checksum ^ rgba[4*i + c]) * 16777619u;
    }
    fprintf(log, "GPU albedo: %zu of %u covered pixels, %zu varied sampled pixels, RGB FNV-1a %08x\n",
            coverage, Pixels, varied, checksum);
    if (coverage < Pixels / 10 || coverage > Pixels * 9 / 10 || varied < coverage / 4) {
        throw std::runtime_error("Unexpected raster coverage or colour variation");
    }
    FILE* image = fopen(Output, "wb");
    if (!image) throw std::runtime_error("Cannot save GPU image");
    const bool written = fprintf(image, "P6\n%u %u\n255\n", Size, Size) > 0 &&
                         fwrite(rgb.data(), 1, rgb.size(), image) == rgb.size();
    const bool closed = fclose(image) == 0;
    if (!written || !closed) throw std::runtime_error("Could not write GPU image");
#ifdef GR2_NATIVE_PRESENT
    render.Present(log);
#endif
}

} // namespace

int main() {
    std::remove(Output);
    if (FILE* log = fopen(Report, "w")) {
        setvbuf(log, nullptr, _IOLBF, 0);
        fputs("GR2port / Switch 2 original music box world pass\n", log);
        try {
            Frame(log);
            fputs("Result: PASS\n", log);
        } catch (const std::exception& err) {
            fprintf(log, "Result: FAIL (%s)\n", err.what());
        }
        fclose(log);
    }
    return gr2UsbMain();
}
