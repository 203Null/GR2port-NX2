// SPDX-FileCopyrightText: Copyright 2026 GR2port
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <array>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <vector>

#ifdef __APPLE__
#include <SDL3/SDL_init.h>
#endif
#ifdef __ANDROID__
#include <SDL3/SDL_properties.h>
#include <SDL3/SDL_video.h>
#include <adrenotools/driver.h>
#include <dirent.h>
#include <dlfcn.h>
#include <drm/drm.h>
#include <fcntl.h>
#include <sys/ioctl.h>
#include <unistd.h>
#endif
#ifndef __SWITCH2__
#include <SDL3/SDL_vulkan.h>
#endif

#include "common/logging/log.h"
#include "graphics/gr2port/catcher.h"
#include "graphics/gr2port/catcher_counts.h"
#include "graphics/gr2port/catcher_marks.h"
#include "graphics/gr2port/device.h"
#include "graphics/gr2port/graphics_menu.h"
#include "graphics/gr2port/intel_barriers.h"
#include "graphics/gr2port/intel_indirect.h"
#include "graphics/gr2port/pipeline.h"
#include "graphics/gr2port/settings.h"
#include "graphics/gr2port/upscaler.h"

#ifdef __SWITCH2__
#include <vulkan/vulkan_vi.h>

// OunceVK provides this symbol directly. Vulkan-Hpp still uses the per-device dispatch table.
extern "C" VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vkGetInstanceProcAddr(VkInstance, const char*);
#ifdef GR2_HORIZON_NATIVE
#include "graphics/gr2port/switch2/horizon-window.h"
#else
// switch/types.h and common/types.h both define u128. Only the window pointer is needed here.
struct NWindow;
extern "C" NWindow* nwindowGetDefault();
#endif
#endif

namespace Gr2Port {

namespace {

constexpr u32 ApiVersion = VK_API_VERSION_1_3;
constexpr const char* ValidationLayer = "VK_LAYER_KHRONOS_validation";

template <typename Features>
struct Need {
    const char* name;
    vk::Bool32 Features::* member;
};

using Features10 = vk::PhysicalDeviceFeatures;
using Features11 = vk::PhysicalDeviceVulkan11Features;
using Features12 = vk::PhysicalDeviceVulkan12Features;
using Features13 = vk::PhysicalDeviceVulkan13Features;

// The features the renderer cannot run without, each used by a SPIR-V capability of its shaders
// or by its commands. The device enables these, and a GPU without one of them is not picked.
constexpr std::array Needs10{
    Need<Features10>{"multiDrawIndirect", &Features10::multiDrawIndirect},
    Need<Features10>{"drawIndirectFirstInstance", &Features10::drawIndirectFirstInstance},
    // MergedDraws' indices hold their draw's record in the upper 16 bits.
    Need<Features10>{"fullDrawIndexUint32", &Features10::fullDrawIndexUint32},
    Need<Features10>{"samplerAnisotropy", &Features10::samplerAnisotropy},
    Need<Features10>{"textureCompressionBC", &Features10::textureCompressionBC},
};
constexpr std::array Needs11{
    Need<Features11>{"shaderDrawParameters", &Features11::shaderDrawParameters},
};
constexpr std::array Needs12{
    Need<Features12>{"shaderSampledImageArrayNonUniformIndexing",
                     &Features12::shaderSampledImageArrayNonUniformIndexing},
    Need<Features12>{"descriptorBindingSampledImageUpdateAfterBind",
                     &Features12::descriptorBindingSampledImageUpdateAfterBind},
    Need<Features12>{"descriptorBindingUpdateUnusedWhilePending",
                     &Features12::descriptorBindingUpdateUnusedWhilePending},
    Need<Features12>{"descriptorBindingPartiallyBound",
                     &Features12::descriptorBindingPartiallyBound},
    Need<Features12>{"runtimeDescriptorArray", &Features12::runtimeDescriptorArray},
    Need<Features12>{"bufferDeviceAddress", &Features12::bufferDeviceAddress},
    Need<Features12>{"uniformBufferStandardLayout", &Features12::uniformBufferStandardLayout},
};
constexpr std::array Needs13{
    Need<Features13>{"synchronization2", &Features13::synchronization2},
    Need<Features13>{"dynamicRendering", &Features13::dynamicRendering},
};
// Push descriptors bind the buffers of the texture detile shaders.
constexpr std::array NeededExtensions{VK_KHR_SWAPCHAIN_EXTENSION_NAME,
                                      VK_KHR_PUSH_DESCRIPTOR_EXTENSION_NAME};

template <typename Features, std::size_t Count>
void Enable(Features& features, const std::array<Need<Features>, Count>& needs) {
    for (const Need<Features>& need : needs) {
        features.*need.member = VK_TRUE;
    }
}

void Append(std::string& list, std::string_view name) {
    if (!list.empty()) {
        list += ", ";
    }
    list += name;
}

template <typename Features, std::size_t Count>
void AppendMissing(std::string& list, const Features& supported,
                   const std::array<Need<Features>, Count>& needs) {
    for (const Need<Features>& need : needs) {
        if (supported.*need.member == VK_FALSE) {
            Append(list, need.name);
        }
    }
}

// The needed features and extensions the GPU lacks, or empty when it has them all.
std::string Missing(const Device& d, vk::PhysicalDevice gpu) {
    const auto chain =
        gpu.getFeatures2<vk::PhysicalDeviceFeatures2, Features11, Features12, Features13>(
            d.dispatch);
    std::string missing;
    AppendMissing(missing, chain.get<vk::PhysicalDeviceFeatures2>().features, Needs10);
    AppendMissing(missing, chain.get<Features11>(), Needs11);
    AppendMissing(missing, chain.get<Features12>(), Needs12);
    AppendMissing(missing, chain.get<Features13>(), Needs13);
    const auto [result, available] = gpu.enumerateDeviceExtensionProperties(nullptr, d.dispatch);
    for (const char* extension : NeededExtensions) {
        const bool found =
            std::ranges::any_of(available, [extension](const vk::ExtensionProperties& property) {
                return std::string_view{property.extensionName.data()} == extension;
            });
        if (!found) {
            Append(missing, extension);
        }
    }
    return missing;
}

// Mesa's layer gives drivers without AMD Anti-Lag 2 the extension, and does nothing until the
// renderer turns Anti-Lag 2 on. The loader leaves it out unless asked for it.
constexpr const char* AntiLagLayer = "VK_LAYER_MESA_anti_lag";

bool HasLayer(const Device& d, const char* name) {
    const auto [result, layers] = vk::enumerateInstanceLayerProperties(d.dispatch);
    if (result != vk::Result::eSuccess) {
        return false;
    }
    return std::ranges::any_of(layers, [name](const vk::LayerProperties& layer) {
        return std::strcmp(layer.layerName, name) == 0;
    });
}

// The validation layer checks the renderer's own instance only in runs that set
// GR2PORT_VALIDATION, and only when the loader finds it.
bool HasValidation(const Device& d) {
    return std::getenv("GR2PORT_VALIDATION") != nullptr && HasLayer(d, ValidationLayer);
}

#ifdef __ANDROID__
// Whether one of the device's DRM render nodes is the kernel driver's of this name, which is how
// a Mesa driver for DRM knows its GPU.
bool HasDrmDriver(const char* name) {
    DIR* const nodes = opendir("/dev/dri");
    if (nodes == nullptr) {
        return false;
    }
    bool found = false;
    while (const dirent* const node = readdir(nodes)) {
        if (std::strncmp(node->d_name, "renderD", 7) != 0) {
            continue;
        }
        const int fd = open((std::string{"/dev/dri/"} + node->d_name).c_str(), O_RDWR | O_CLOEXEC);
        if (fd < 0) {
            continue;
        }
        // The kernel fills at most name_len characters and ends none.
        char driver[64]{};
        drm_version version{};
        version.name = driver;
        version.name_len = sizeof(driver) - 1;
        found = ioctl(fd, DRM_IOCTL_VERSION, &version) == 0 && std::strcmp(driver, name) == 0;
        close(fd);
        if (found) {
            break;
        }
    }
    closedir(nodes);
    return found;
}

// Mesa's driver for the device's GPU, which its kernel driver tells: PanVK on a Mali (kbase) and
// RADV for Samsung Xclipse on an Xclipse (Samsung's amdgpu), whose own drivers have not all of
// the BC textures, and Turnip on any other, an Adreno's (KGSL).
enum class MesaDriver { Turnip, PanVK, Radv };

MesaDriver DriverOfGpu() {
    static const MesaDriver driver = [] {
        if (access("/dev/mali0", F_OK) == 0) {
            return MesaDriver::PanVK;
        }
        return HasDrmDriver("amdgpu") ? MesaDriver::Radv : MesaDriver::Turnip;
    }();
    return driver;
}

// Android's Vulkan loader for the renderer: a copy of the system's that libadrenotools makes load
// Mesa's driver for the GPU, from the app's native libraries, in place of the system driver, else
// the system's own.
PFN_vkGetInstanceProcAddr OpenAndroidLoader() {
    // In MesaDriver's order.
    static constexpr std::array Libraries{"libvulkan_freedreno.so", "libvulkan_panfrost.so",
                                          "libvulkan_radeon.so"};
    static constexpr std::array Names{"Turnip", "PanVK", "RADV"};
    const auto mesa = static_cast<size_t>(DriverOfGpu());
    const char* const driver = Libraries[mesa];
    const char* const name = Names[mesa];
    // PanVK keeps a decoded copy of each BC texture, by default in a lossy compression; exact
    // copies show the textures as they are.
    setenv("PANVK_BC_AFRC", "0", 0);
    // RADV for Samsung Xclipse stores a BC7 texture, which the GPU does not read, as BC3 by
    // default and as ASTC with this: 39 dB to the texture in place of 32 by its project's
    // measure, in the same memory, for twice the time to load one.
    setenv("RADV_XCLIPSE_BC7_ASTC", "1", 0);
    // Turnip times each render pass tiled and direct and keeps the faster, also for passes of a
    // few indirect draws such as GR2port's. Its default leaves those direct and judges the others
    // by bandwidth: on the Adreno 740 the world's surfaces drew direct and the far shadow cascade
    // tiled, about 11 ms of a 68 ms frame lost to the slower way.
    setenv("TU_AUTOTUNE_ALGO", "profiled", 0);
    setenv("TU_AUTOTUNE_FLAGS", "tune_small", 0);
    // Concurrent binning bins the next tiled pass while the GPU draws this one: on the Adreno 740
    // the world's surfaces took 2.8 ms less and the shadow maps 1.1 ms more.
    setenv("tu_allow_concurrent_binning", "true", 0);
    void* loader = nullptr;
    if (const char* const native = std::getenv("GR2PORT_NATIVE_DIR")) {
        const std::string folder = std::string{native} + "/";
        loader = adrenotools_open_libvulkan(RTLD_NOW, ADRENOTOOLS_DRIVER_CUSTOM, nullptr, native,
                                            folder.c_str(), driver, nullptr, nullptr);
    }
    if (loader != nullptr) {
        LOG_INFO(Render_Vulkan, "GR2port: {} draws", name);
    } else {
        LOG_WARNING(Render_Vulkan, "GR2port: {} did not load; the system driver draws", name);
        loader = dlopen("libvulkan.so", RTLD_NOW | RTLD_LOCAL);
    }
    return loader != nullptr
               ? reinterpret_cast<PFN_vkGetInstanceProcAddr>(dlsym(loader, "vkGetInstanceProcAddr"))
               : nullptr;
}

// The loader, opened once: the launcher's look at the driver (TurnipLoads) comes before the
// renderer's instance.
PFN_vkGetInstanceProcAddr AndroidLoader() {
    static const PFN_vkGetInstanceProcAddr loader = OpenAndroidLoader();
    return loader;
}
#endif

bool CreateInstance(Device& d) {
#ifdef __ANDROID__
    const auto get_proc = AndroidLoader();
    if (Settings::Get().graphics.max_gpu_clock) {
        setenv("TU_KGSL_PWR", "max", 0);
    }
#elif defined(__SWITCH2__)
    const auto get_proc = &vkGetInstanceProcAddr;
#else
    const auto get_proc =
        reinterpret_cast<PFN_vkGetInstanceProcAddr>(SDL_Vulkan_GetVkGetInstanceProcAddr());
#endif
    if (get_proc == nullptr) {
        LOG_ERROR(Render_Vulkan, "GR2port: no Vulkan loader");
        return false;
    }
    d.dispatch.init(get_proc);
#ifdef __ANDROID__
    // The window is no Vulkan window of SDL's, whose loader would bring in the system driver too.
    static constexpr std::array AndroidSurfaceExtensions{VK_KHR_SURFACE_EXTENSION_NAME,
                                                         VK_KHR_ANDROID_SURFACE_EXTENSION_NAME};
    const Uint32 count = static_cast<Uint32>(AndroidSurfaceExtensions.size());
    const char* const* surface_extensions = AndroidSurfaceExtensions.data();
#elif defined(__SWITCH2__)
    static constexpr std::array ViSurfaceExtensions{VK_KHR_SURFACE_EXTENSION_NAME,
                                                    VK_NN_VI_SURFACE_EXTENSION_NAME};
    const auto count = ViSurfaceExtensions.size();
    const char* const* surface_extensions = ViSurfaceExtensions.data();
#else
    Uint32 count = 0;
    const char* const* surface_extensions = SDL_Vulkan_GetInstanceExtensions(&count);
    if (surface_extensions == nullptr) {
        LOG_ERROR(Render_Vulkan, "GR2port: no surface extensions: {}", SDL_GetError());
        return false;
    }
#endif
    std::vector<const char*> extensions{surface_extensions, surface_extensions + count};
    // Surfaces offer HDR colour spaces with it.
    const auto [listed, instance_extensions] =
        vk::enumerateInstanceExtensionProperties(nullptr, d.dispatch);
    if (std::ranges::any_of(instance_extensions, [](const vk::ExtensionProperties& extension) {
            return std::string_view{extension.extensionName.data()} ==
                   VK_EXT_SWAPCHAIN_COLOR_SPACE_EXTENSION_NAME;
        })) {
        extensions.push_back(VK_EXT_SWAPCHAIN_COLOR_SPACE_EXTENSION_NAME);
    }
    Upscaler::ExtendInstance(extensions, ApiVersion, d.dispatch);
    if (Catcher::On) {
        Catcher::ExtendInstance(extensions, d.dispatch);
    }
    const vk::ApplicationInfo application{
        .pApplicationName = "GR2port",
        .apiVersion = ApiVersion,
    };
    const bool validation = HasValidation(d);
    std::vector<const char*> layers;
    if (validation) {
        layers.push_back(ValidationLayer);
    }
    const bool anti_lag_layer = HasLayer(d, AntiLagLayer);
    if (anti_lag_layer) {
        layers.push_back(AntiLagLayer);
    }
    const vk::InstanceCreateInfo info{
        .pApplicationInfo = &application,
        .enabledLayerCount = static_cast<u32>(layers.size()),
        .ppEnabledLayerNames = layers.data(),
        .enabledExtensionCount = static_cast<u32>(extensions.size()),
        .ppEnabledExtensionNames = extensions.data(),
    };
    const auto [result, instance] = vk::createInstance(info, nullptr, d.dispatch);
    if (result != vk::Result::eSuccess) {
        LOG_ERROR(Render_Vulkan, "GR2port: no Vulkan instance: {}", vk::to_string(result));
        return false;
    }
    d.instance = instance;
    d.dispatch.init(instance);
    if (validation) {
        LOG_INFO(Render_Vulkan, "GR2port: the validation layer checks the renderer");
    }
    if (anti_lag_layer) {
        LOG_INFO(Render_Vulkan, "GR2port: Mesa's Anti-Lag 2 layer is loaded");
    }
    if (Catcher::On) {
        Catcher::LogInstance(d);
    }
    return true;
}

std::optional<u32> PresentFamily(const Device& d, vk::PhysicalDevice gpu) {
    const auto families = gpu.getQueueFamilyProperties(d.dispatch);
    for (u32 i = 0; i < families.size(); i++) {
        constexpr auto required = vk::QueueFlagBits::eGraphics | vk::QueueFlagBits::eCompute;
        if ((families[i].queueFlags & required) != required) {
            continue;
        }
        const auto [result, present] = gpu.getSurfaceSupportKHR(i, d.surface, d.dispatch);
        if (result == vk::Result::eSuccess && present) {
            return i;
        }
    }
    return std::nullopt;
}

bool PickGpu(Device& d) {
    const auto [result, gpus] = d.instance.enumeratePhysicalDevices(d.dispatch);
    if (result != vk::Result::eSuccess) {
        return false;
    }
    bool found = false;
    for (const vk::PhysicalDevice gpu : gpus) {
        const auto properties = gpu.getProperties(d.dispatch);
        const std::string_view name{properties.deviceName.data()};
        if (properties.apiVersion < ApiVersion) {
            LOG_INFO(Render_Vulkan, "GR2port: {} has Vulkan {}.{}; the renderer needs 1.3", name,
                     VK_API_VERSION_MAJOR(properties.apiVersion),
                     VK_API_VERSION_MINOR(properties.apiVersion));
            continue;
        }
        const std::optional<u32> family = PresentFamily(d, gpu);
        if (!family) {
            LOG_INFO(Render_Vulkan, "GR2port: {} cannot present to the window", name);
            continue;
        }
        if (const std::string missing = Missing(d, gpu); !missing.empty()) {
            LOG_INFO(Render_Vulkan, "GR2port: {} lacks {}", name, missing);
            continue;
        }
        const bool discrete = properties.deviceType == vk::PhysicalDeviceType::eDiscreteGpu;
        if (!found || discrete) {
            d.gpu = gpu;
            d.queue_family = *family;
            found = true;
        }
        if (discrete) {
            break;
        }
    }
    return found;
}

} // namespace

#ifdef __ANDROID__
bool TurnipLoads() {
    static const bool loads = [] {
        // Only an Adreno's driver is Turnip, and another GPU's loader stays shut until the
        // renderer starts.
        const auto get_proc = DriverOfGpu() == MesaDriver::Turnip ? AndroidLoader() : nullptr;
        if (get_proc == nullptr) {
            return false;
        }
        vk::detail::DispatchLoaderDynamic dispatch;
        dispatch.init(get_proc);
        const vk::ApplicationInfo application{
            .pApplicationName = "GR2port",
            .apiVersion = ApiVersion,
        };
        const auto [result, instance] =
            vk::createInstance({.pApplicationInfo = &application}, nullptr, dispatch);
        if (result != vk::Result::eSuccess) {
            return false;
        }
        dispatch.init(instance);
        const auto [listed, gpus] = instance.enumeratePhysicalDevices(dispatch);
        const bool turnip =
            listed == vk::Result::eSuccess &&
            std::ranges::any_of(gpus, [&](const vk::PhysicalDevice gpu) {
                return gpu.getProperties2<vk::PhysicalDeviceProperties2,
                                          vk::PhysicalDeviceDriverProperties>(dispatch)
                           .get<vk::PhysicalDeviceDriverProperties>()
                           .driverID == vk::DriverId::eMesaTurnip;
            });
        instance.destroy(nullptr, dispatch);
        return turnip;
    }();
    return loads;
}
#endif

void ImageBarrier(const Device& device, vk::CommandBuffer cmd, vk::Image image,
                  vk::ImageLayout from, vk::ImageLayout to, vk::PipelineStageFlags2 src_stage,
                  vk::AccessFlags2 src_access, vk::PipelineStageFlags2 dst_stage,
                  vk::AccessFlags2 dst_access, vk::ImageAspectFlags aspect) {
    const vk::ImageMemoryBarrier2 barrier{
        .srcStageMask = src_stage,
        .srcAccessMask = src_access,
        .dstStageMask = dst_stage,
        .dstAccessMask = dst_access,
        .oldLayout = from,
        .newLayout = to,
        .image = image,
        .subresourceRange = {aspect, 0, 1, 0, 1},
    };
    cmd.pipelineBarrier2({.imageMemoryBarrierCount = 1, .pImageMemoryBarriers = &barrier},
                         device.dispatch);
}

#ifdef __APPLE__
namespace {

// A window's surface to make, and whether it was made.
struct SurfaceRequest {
    SDL_Window* window;
    VkInstance instance;
    VkSurfaceKHR surface;
    bool made;
};

void SDLCALL CreateSurfaceOnMainThread(void* data) {
    auto* request = static_cast<SurfaceRequest*>(data);
    request->made =
        SDL_Vulkan_CreateSurface(request->window, request->instance, nullptr, &request->surface);
}

} // namespace
#endif

#ifdef __ANDROID__
namespace {

ANativeWindow* NativeWindow(SDL_Window* window) {
    return static_cast<ANativeWindow*>(SDL_GetPointerProperty(
        SDL_GetWindowProperties(window), SDL_PROP_WINDOW_ANDROID_WINDOW_POINTER, nullptr));
}

// The surface of SDL's native window, made through the renderer's own loader.
bool MakeAndroidSurface(SDL_Window* window, Device& d, VkSurfaceKHR& surface) {
    const VkAndroidSurfaceCreateInfoKHR surface_info{
        .sType = VK_STRUCTURE_TYPE_ANDROID_SURFACE_CREATE_INFO_KHR,
        .window = NativeWindow(window),
    };
    const auto create_surface = reinterpret_cast<PFN_vkCreateAndroidSurfaceKHR>(
        d.dispatch.vkGetInstanceProcAddr(d.instance, "vkCreateAndroidSurfaceKHR"));
    if (surface_info.window == nullptr || create_surface == nullptr ||
        create_surface(d.instance, &surface_info, nullptr, &surface) != VK_SUCCESS) {
        return false;
    }
    d.surface_window = surface_info.window;
    return true;
}

} // namespace

bool SurfaceReplaced(SDL_Window* window, const Device& d) {
    const ANativeWindow* const now = NativeWindow(window);
    return now != nullptr && now != d.surface_window;
}

bool RemakeSurface(SDL_Window* window, Device& d) {
    VkSurfaceKHR surface = VK_NULL_HANDLE;
    if (!MakeAndroidSurface(window, d, surface)) {
        LOG_ERROR(Render_Vulkan, "GR2port: no surface for the window the app came back to");
        return false;
    }
    d.instance.destroySurfaceKHR(d.surface, nullptr, d.dispatch);
    d.surface = surface;
    LOG_INFO(Render_Vulkan, "GR2port: a new surface for the window the app came back to");
    return true;
}
#endif

namespace {

// The objects of a kind made through the device's dispatch and not destroyed. Buffers, images and
// memory are Memory's.
std::mutex g_objects_mutex;

template <typename Handle>
struct Objects {
    using Destroy = void(VKAPI_PTR*)(VkDevice, Handle, const VkAllocationCallbacks*);
    static inline Destroy destroy = nullptr;
    static inline std::unordered_set<Handle> live;

    static void VKAPI_CALL Gone(VkDevice device, Handle handle,
                                const VkAllocationCallbacks* allocator) {
        {
            std::scoped_lock lock{g_objects_mutex};
            live.erase(handle);
        }
        destroy(device, handle, allocator);
    }

    static void DestroyLeft(VkDevice device) {
        for (const Handle handle : live) {
            destroy(device, handle, nullptr);
        }
        live.clear();
    }
};

template <typename Handle, typename Info>
VkResult(VKAPI_PTR* g_create)(VkDevice, const Info*, const VkAllocationCallbacks*,
                              Handle*) = nullptr;

template <typename Handle, typename Info>
VkResult VKAPI_CALL Made(VkDevice device, const Info* info, const VkAllocationCallbacks* allocator,
                         Handle* handle) {
    const VkResult result = g_create<Handle, Info>(device, info, allocator, handle);
    if (result == VK_SUCCESS) {
        std::scoped_lock lock{g_objects_mutex};
        Objects<Handle>::live.insert(*handle);
    }
    return result;
}

template <typename Info>
VkResult(VKAPI_PTR* g_create_pipelines)(VkDevice, VkPipelineCache, u32, const Info*,
                                        const VkAllocationCallbacks*, VkPipeline*) = nullptr;

// A failed call leaves null the pipelines it did not make.
template <typename Info>
VkResult VKAPI_CALL MadePipelines(VkDevice device, VkPipelineCache cache, u32 count,
                                  const Info* infos, const VkAllocationCallbacks* allocator,
                                  VkPipeline* pipelines) {
    const VkResult result =
        g_create_pipelines<Info>(device, cache, count, infos, allocator, pipelines);
    std::scoped_lock lock{g_objects_mutex};
    for (u32 i = 0; i < count; i++) {
        if (pipelines[i] != VK_NULL_HANDLE) {
            Objects<VkPipeline>::live.insert(pipelines[i]);
        }
    }
    return result;
}

template <typename Handle, typename Info>
void Hook(VkResult(VKAPI_PTR*& create)(VkDevice, const Info*, const VkAllocationCallbacks*,
                                       Handle*),
          void(VKAPI_PTR*& destroy)(VkDevice, Handle, const VkAllocationCallbacks*)) {
    g_create<Handle, Info> = std::exchange(create, Made<Handle, Info>);
    Objects<Handle>::destroy = std::exchange(destroy, Objects<Handle>::Gone);
}

// Notes the objects the device's calls make and destroy, of the kinds the renderer makes outside
// Memory.
void HookObjects(Device& d) {
    auto& dl = d.dispatch;
    g_create_pipelines<VkGraphicsPipelineCreateInfo> =
        std::exchange(dl.vkCreateGraphicsPipelines, MadePipelines<VkGraphicsPipelineCreateInfo>);
    g_create_pipelines<VkComputePipelineCreateInfo> =
        std::exchange(dl.vkCreateComputePipelines, MadePipelines<VkComputePipelineCreateInfo>);
    Objects<VkPipeline>::destroy = std::exchange(dl.vkDestroyPipeline, Objects<VkPipeline>::Gone);
    Hook(dl.vkCreatePipelineLayout, dl.vkDestroyPipelineLayout);
    Hook(dl.vkCreateDescriptorSetLayout, dl.vkDestroyDescriptorSetLayout);
    Hook(dl.vkCreateDescriptorPool, dl.vkDestroyDescriptorPool);
    Hook(dl.vkCreateSampler, dl.vkDestroySampler);
    Hook(dl.vkCreateImageView, dl.vkDestroyImageView);
    Hook(dl.vkCreateCommandPool, dl.vkDestroyCommandPool);
    Hook(dl.vkCreateFence, dl.vkDestroyFence);
    Hook(dl.vkCreateSemaphore, dl.vkDestroySemaphore);
    Hook(dl.vkCreateQueryPool, dl.vkDestroyQueryPool);
    Hook(dl.vkCreatePipelineCache, dl.vkDestroyPipelineCache);
}

// Makes the device on the GPU picked, with its queues, the hooks into its calls and the
// pipeline cache.
bool MakeDevice(Device& d) {
    vk::PhysicalDeviceVulkan13Features features13;
    vk::PhysicalDeviceVulkan12Features features12{.pNext = &features13};
    vk::PhysicalDeviceVulkan11Features features11{.pNext = &features12};
    vk::PhysicalDeviceFeatures2 features{.pNext = &features11};
    Enable(features.features, Needs10);
    Enable(features11, Needs11);
    Enable(features12, Needs12);
    Enable(features13, Needs13);
    const vk::PhysicalDeviceFeatures supported = d.gpu.getFeatures(d.dispatch);
    d.geometry_shaders = supported.geometryShader != VK_FALSE;
    d.tessellation_shaders = supported.tessellationShader != VK_FALSE;
    d.storage_extended_formats = supported.shaderStorageImageExtendedFormats != VK_FALSE;
    d.vertex_stores = supported.vertexPipelineStoresAndAtomics != VK_FALSE;
    features.features.geometryShader = d.geometry_shaders;
    features.features.tessellationShader = d.tessellation_shaders;
    features.features.shaderStorageImageExtendedFormats = d.storage_extended_formats;
    features.features.vertexPipelineStoresAndAtomics = d.vertex_stores;
    // The detile shaders of 8-bit and 16-bit pixels use storage buffer access of those sizes
    // where the GPU has it (textures.cpp): an Adreno 6xx has no 8-bit access, and the older of
    // them have no 16-bit access.
    const auto sizes =
        d.gpu.getFeatures2<vk::PhysicalDeviceFeatures2, Features11, Features12>(d.dispatch);
    d.storage_8bit = sizes.get<Features12>().storageBuffer8BitAccess != VK_FALSE;
    d.storage_16bit = sizes.get<Features11>().storageBuffer16BitAccess != VK_FALSE;
    features12.storageBuffer8BitAccess = d.storage_8bit;
    features11.storageBuffer16BitAccess = d.storage_16bit;
    // The renderer's shaders need no 64-bit integers (shaders/address.glsl); the upscalers check
    // for them, so the device still enables them where the GPU has them.
    features.features.shaderInt64 = supported.shaderInt64;
    const std::array<float, 3> priorities{1.0f, 1.0f, 1.0f};
    const auto queue_families = d.gpu.getQueueFamilyProperties(d.dispatch);
    // The catcher asks a stuck GPU for a small job through a second queue, when there is one.
    const bool probe = Catcher::On && queue_families[d.queue_family].queueCount >= 2;
    // A present waits for the work submitted to its queue before it. Frame generation's presents
    // without VSync wait while the next frame draws, so they take a queue of their own: another
    // of the family where it has one, else one of a family that presents.
    std::optional<u32> present_family;
    if (Settings::Get().graphics.frame_generation) {
        if (queue_families[d.queue_family].queueCount > (probe ? 2u : 1u)) {
            present_family = d.queue_family;
        }
        for (u32 i = 0; !present_family && i < queue_families.size(); i++) {
            const auto [result, present] = d.gpu.getSurfaceSupportKHR(i, d.surface, d.dispatch);
            if (i != d.queue_family && result == vk::Result::eSuccess && present) {
                present_family = i;
            }
        }
    }
    const bool present_in_family = present_family == d.queue_family;
    const std::array queue_infos{
        vk::DeviceQueueCreateInfo{
            .queueFamilyIndex = d.queue_family,
            .queueCount = 1u + (probe ? 1u : 0u) + (present_in_family ? 1u : 0u),
            .pQueuePriorities = priorities.data(),
        },
        vk::DeviceQueueCreateInfo{
            .queueFamilyIndex = present_family.value_or(0),
            .queueCount = 1,
            .pQueuePriorities = priorities.data(),
        },
    };
    std::vector<const char*> extensions{NeededExtensions.begin(), NeededExtensions.end()};
    const auto [extensions_result, available] =
        d.gpu.enumerateDeviceExtensionProperties(nullptr, d.dispatch);
    vk::PhysicalDeviceFaultFeaturesEXT fault_features;
    vk::PhysicalDeviceDiagnosticsConfigFeaturesNV diagnostics_features;
    vk::PhysicalDeviceExtendedDynamicState3FeaturesEXT blend_features{
        .extendedDynamicState3ColorBlendEnable = true,
        .extendedDynamicState3ColorBlendEquation = true,
    };
    vk::PhysicalDevicePresentIdFeaturesKHR present_id_features{.presentId = true};
    vk::PhysicalDeviceAntiLagFeaturesAMD anti_lag_features{.antiLag = true};
    vk::PhysicalDeviceShaderClockFeaturesKHR clock_features{.shaderDeviceClock = true};
    bool low_latency2 = false;
    bool present_id = false;
    for (const vk::ExtensionProperties& extension : available) {
        const std::string_view name{extension.extensionName.data()};
        if (name == VK_EXT_MEMORY_BUDGET_EXTENSION_NAME) {
            d.memory_budget = true;
            extensions.push_back(VK_EXT_MEMORY_BUDGET_EXTENSION_NAME);
        } else if (name == VK_EXT_HDR_METADATA_EXTENSION_NAME) {
            d.hdr_metadata = true;
            extensions.push_back(VK_EXT_HDR_METADATA_EXTENSION_NAME);
        } else if (name == VK_NV_DEVICE_DIAGNOSTIC_CHECKPOINTS_EXTENSION_NAME) {
            d.checkpoints = true;
            extensions.push_back(VK_NV_DEVICE_DIAGNOSTIC_CHECKPOINTS_EXTENSION_NAME);
        } else if (name == VK_EXT_DEVICE_FAULT_EXTENSION_NAME) {
            vk::PhysicalDeviceFeatures2 query{.pNext = &fault_features};
            d.gpu.getFeatures2(&query, d.dispatch);
            d.device_fault = fault_features.deviceFault != VK_FALSE;
            if (d.device_fault) {
                extensions.push_back(VK_EXT_DEVICE_FAULT_EXTENSION_NAME);
            }
        } else if (Catcher::On && name == VK_NV_DEVICE_DIAGNOSTICS_CONFIG_EXTENSION_NAME) {
            vk::PhysicalDeviceFeatures2 query{.pNext = &diagnostics_features};
            d.gpu.getFeatures2(&query, d.dispatch);
            d.driver_diagnostics = diagnostics_features.diagnosticsConfig != VK_FALSE;
            if (d.driver_diagnostics) {
                extensions.push_back(VK_NV_DEVICE_DIAGNOSTICS_CONFIG_EXTENSION_NAME);
            }
        } else if (Catcher::On && name == VK_AMD_BUFFER_MARKER_EXTENSION_NAME) {
            d.buffer_marker = true;
            extensions.push_back(VK_AMD_BUFFER_MARKER_EXTENSION_NAME);
        } else if (name == VK_EXT_EXTENDED_DYNAMIC_STATE_3_EXTENSION_NAME) {
            vk::PhysicalDeviceExtendedDynamicState3FeaturesEXT supported_blend;
            vk::PhysicalDeviceFeatures2 query{.pNext = &supported_blend};
            d.gpu.getFeatures2(&query, d.dispatch);
            d.dynamic_blend = supported_blend.extendedDynamicState3ColorBlendEnable != VK_FALSE &&
                              supported_blend.extendedDynamicState3ColorBlendEquation != VK_FALSE;
            if (d.dynamic_blend) {
                extensions.push_back(VK_EXT_EXTENDED_DYNAMIC_STATE_3_EXTENSION_NAME);
            }
        } else if (name == VK_NV_LOW_LATENCY_2_EXTENSION_NAME) {
            low_latency2 = true;
        } else if (name == VK_KHR_PRESENT_ID_EXTENSION_NAME) {
            present_id = true;
        } else if (name == VK_KHR_SHADER_CLOCK_EXTENSION_NAME) {
            vk::PhysicalDeviceShaderClockFeaturesKHR supported;
            vk::PhysicalDeviceFeatures2 query{.pNext = &supported};
            d.gpu.getFeatures2(&query, d.dispatch);
            d.device_clock = supported.shaderDeviceClock != VK_FALSE;
            if (d.device_clock) {
                extensions.push_back(VK_KHR_SHADER_CLOCK_EXTENSION_NAME);
            }
        } else if (name == VK_AMD_ANTI_LAG_EXTENSION_NAME) {
            vk::PhysicalDeviceAntiLagFeaturesAMD supported;
            vk::PhysicalDeviceFeatures2 query{.pNext = &supported};
            d.gpu.getFeatures2(&query, d.dispatch);
            d.anti_lag = supported.antiLag != VK_FALSE;
            if (d.anti_lag) {
                extensions.push_back(VK_AMD_ANTI_LAG_EXTENSION_NAME);
            }
        }
    }
    if (low_latency2 && present_id) {
        vk::PhysicalDevicePresentIdFeaturesKHR supported_id;
        vk::PhysicalDeviceVulkan12Features supported12{.pNext = &supported_id};
        vk::PhysicalDeviceFeatures2 query{.pNext = &supported12};
        d.gpu.getFeatures2(&query, d.dispatch);
        d.low_latency2 =
            supported_id.presentId != VK_FALSE && supported12.timelineSemaphore != VK_FALSE;
    }
    if (d.low_latency2) {
        extensions.push_back(VK_NV_LOW_LATENCY_2_EXTENSION_NAME);
        extensions.push_back(VK_KHR_PRESENT_ID_EXTENSION_NAME);
        features12.timelineSemaphore = true;
        present_id_features.pNext = features.pNext;
        features.pNext = &present_id_features;
    }
    if (d.anti_lag) {
        anti_lag_features.pNext = features.pNext;
        features.pNext = &anti_lag_features;
    }
    if (d.device_clock) {
        clock_features.pNext = features.pNext;
        features.pNext = &clock_features;
    }
    if (d.dynamic_blend) {
        blend_features.pNext = features.pNext;
        features.pNext = &blend_features;
    }
    if (d.device_fault) {
        d.fault_binary = Catcher::On && fault_features.deviceFaultVendorBinary != VK_FALSE;
        fault_features.deviceFaultVendorBinary = d.fault_binary;
        fault_features.pNext = features.pNext;
        features.pNext = &fault_features;
    }
    if (d.driver_diagnostics) {
        diagnostics_features.pNext = features.pNext;
        features.pNext = &diagnostics_features;
    }
    vk::DeviceCreateInfo info{
        .pNext = &features,
        .queueCreateInfoCount = present_family && !present_in_family ? 2u : 1u,
        .pQueueCreateInfos = queue_infos.data(),
        .enabledExtensionCount = static_cast<u32>(extensions.size()),
        .ppEnabledExtensionNames = extensions.data(),
    };
    Upscaler::ExtendDevice(d.instance, d.gpu, d.dispatch, info, features, features11, features12,
                           features13);
    const u64 setup = DeviceSetup(info);
    // The driver keeps what its record of a fault needs: the shaders' debug information, the
    // resources' tracking and checkpoints of its own.
    vk::DeviceDiagnosticsConfigCreateInfoNV diagnostics{
        .flags = vk::DeviceDiagnosticsConfigFlagBitsNV::eEnableShaderDebugInfo |
                 vk::DeviceDiagnosticsConfigFlagBitsNV::eEnableResourceTracking |
                 vk::DeviceDiagnosticsConfigFlagBitsNV::eEnableAutomaticCheckpoints,
    };
    if (d.driver_diagnostics) {
        diagnostics.pNext = info.pNext;
        info.pNext = &diagnostics;
    }
    const auto [result, device] = d.gpu.createDevice(info, nullptr, d.dispatch);
    if (result != vk::Result::eSuccess) {
        LOG_ERROR(Render_Vulkan, "GR2port: no device: {}", vk::to_string(result));
        return false;
    }
    d.device = device;
    d.dispatch.init(device);
    const auto driver =
        d.gpu
            .getProperties2<vk::PhysicalDeviceProperties2, vk::PhysicalDeviceDriverProperties>(
                d.dispatch)
            .get<vk::PhysicalDeviceDriverProperties>();
    d.driver_id = driver.driverID;
    HookObjects(d);
    IntelIndirect::Install(d);
    IntelBarriers::Install(d);
    if (Catcher::On) {
        Catcher::Marks::Install(d);
        Catcher::Counts::Install(d);
    }
    Upscaler::OnDeviceCreated(d);
    d.queue = device.getQueue(d.queue_family, 0, d.dispatch);
    if (probe) {
        d.probe_queue = device.getQueue(d.queue_family, 1, d.dispatch);
    }
    if (present_family) {
        d.present_family = *present_family;
        d.present_queue = device.getQueue(*present_family,
                                          present_in_family ? (probe ? 2u : 1u) : 0u, d.dispatch);
        LOG_INFO(Render_Vulkan, "GR2port: frame generation presents through queue family {}",
                 d.present_family);
    }

    const auto properties = d.gpu.getProperties(d.dispatch);
    const auto families = d.gpu.getQueueFamilyProperties(d.dispatch);
    if (families[d.queue_family].timestampValidBits != 0) {
        d.timestamp_period = properties.limits.timestampPeriod;
    }
    LOG_INFO(Render_Vulkan,
             "GR2port: renderer device {} (queue family {}), checkpoints {}, fault information {}, "
             "dynamic blend {}, Reflex {}, Anti-Lag 2 {}, device clock {}, driver {} {}",
             properties.deviceName.data(), d.queue_family, d.checkpoints, d.device_fault,
             d.dynamic_blend, d.low_latency2, d.anti_lag, d.device_clock, driver.driverName.data(),
             driver.driverInfo.data());
    GraphicsMenu::SetGpuVendor(properties.vendorID);
#ifdef __ANDROID__
    GraphicsMenu::SetTurnip(d.driver_id == vk::DriverId::eMesaTurnip);
#endif
    if (Catcher::On) {
        Catcher::LogDevice(d);
    }
    LoadPipelineCache(d, setup);
    return true;
}

} // namespace

bool CreateDevice(SDL_Window* window, Device& d) {
    if (!CreateInstance(d)) {
        return false;
    }
    VkSurfaceKHR surface = VK_NULL_HANDLE;
#ifdef __APPLE__
    // SDL makes the surface's view and its Metal layer, which macOS shows only when the main
    // thread makes them: a layer from a thread without a run loop never reaches the screen, and
    // the window stays black while the frames are presented.
    SurfaceRequest request{window, d.instance, VK_NULL_HANDLE, false};
    const bool made =
        SDL_RunOnMainThread(&CreateSurfaceOnMainThread, &request, true) && request.made;
    surface = request.surface;
#elif defined(__ANDROID__)
    const bool made = MakeAndroidSurface(window, d, surface);
#elif defined(__SWITCH2__)
    (void)window;
    const VkViSurfaceCreateInfoNN surface_info{
        .sType = VK_STRUCTURE_TYPE_VI_SURFACE_CREATE_INFO_NN,
#ifdef GR2_HORIZON_NATIVE
        .window = gr2_horizon_window(),
#else
        .window = nwindowGetDefault(),
#endif
    };
    const auto create_surface = reinterpret_cast<PFN_vkCreateViSurfaceNN>(
        d.dispatch.vkGetInstanceProcAddr(d.instance, "vkCreateViSurfaceNN"));
    const bool made = surface_info.window != nullptr && create_surface != nullptr &&
                      create_surface(d.instance, &surface_info, nullptr, &surface) == VK_SUCCESS;
#else
    const bool made = SDL_Vulkan_CreateSurface(window, d.instance, nullptr, &surface);
#endif
    if (!made) {
#ifdef __SWITCH2__
        LOG_ERROR(Render_Vulkan, "GR2port: no VI surface");
#else
        LOG_ERROR(Render_Vulkan, "GR2port: no surface: {}", SDL_GetError());
#endif
        return false;
    }
    d.surface = surface;
    if (!PickGpu(d)) {
        LOG_ERROR(Render_Vulkan, "GR2port: no GPU has what the renderer needs");
        return false;
    }
    return MakeDevice(d);
}

bool RemakeDevice(Device& d) {
    {
        std::scoped_lock lock{g_objects_mutex};
        Objects<VkPipeline>::DestroyLeft(d.device);
        Objects<VkPipelineLayout>::DestroyLeft(d.device);
        Objects<VkDescriptorSetLayout>::DestroyLeft(d.device);
        Objects<VkDescriptorPool>::DestroyLeft(d.device);
        Objects<VkSampler>::DestroyLeft(d.device);
        Objects<VkImageView>::DestroyLeft(d.device);
        Objects<VkCommandPool>::DestroyLeft(d.device);
        Objects<VkFence>::DestroyLeft(d.device);
        Objects<VkSemaphore>::DestroyLeft(d.device);
        Objects<VkQueryPool>::DestroyLeft(d.device);
        Objects<VkPipelineCache>::DestroyLeft(d.device);
    }
    d.device.destroy(nullptr, d.dispatch);
    d.device = nullptr;
    d.probe_queue = nullptr;
    d.present_queue = nullptr;
    d.pipeline_cache = nullptr;
    return MakeDevice(d);
}

} // namespace Gr2Port
