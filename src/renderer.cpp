#include "renderer.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <fstream>
#include <iostream>
#include <limits>
#include <optional>
#include <set>
#include <stdexcept>
#include <utility>

#include <vulkan/vulkan.h>

#include <SDL3/SDL.h>
#include <SDL3/SDL_vulkan.h>

#ifndef CUBE_SHADER_DIR
#define CUBE_SHADER_DIR "build/shaders"
#endif

namespace cube {
namespace {

// ---------------------------------------------------------------------------
// Small helpers
// ---------------------------------------------------------------------------

[[noreturn]] void fail(const std::string& message) { throw std::runtime_error(message); }

void checkResult(VkResult result, const char* what) {
    if (result != VK_SUCCESS) {
        fail(std::string(what) + " failed with VkResult " + std::to_string(static_cast<int>(result)));
    }
}

void checkBool(bool ok, const char* what) {
    if (!ok) {
        fail(std::string(what) + " failed: " + SDL_GetError());
    }
}

std::string deviceTypeName(std::uint32_t type) {
    switch (type) {
        case VK_PHYSICAL_DEVICE_TYPE_OTHER: return "other";
        case VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU: return "integrated";
        case VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU: return "discrete";
        case VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU: return "virtual";
        case VK_PHYSICAL_DEVICE_TYPE_CPU: return "cpu";
        default: return "unknown";
    }
}

std::string formatDeviceList(const std::vector<DeviceInfo>& devices) {
    std::string text = "Available devices:\n";
    for (const DeviceInfo& device : devices) {
        char vendor[16];
        std::snprintf(vendor, sizeof(vendor), "0x%04x", device.vendorId);
        text += "  [" + std::to_string(device.index) + "] vendor=" + vendor +
                " type=" + std::to_string(device.deviceType) + " (" +
                deviceTypeName(device.deviceType) + ") name=\"" + device.name + "\"\n";
    }
    if (devices.empty()) {
        text += "  (none enumerated)\n";
    }
    return text;
}

void printDeviceList(const std::vector<DeviceInfo>& devices) {
    std::cerr << formatDeviceList(devices);
}

std::string toLowerAscii(std::string text) {
    for (char& c : text) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return text;
}

bool isIntegerSelector(const std::string& selector) {
    if (selector.empty()) {
        return false;
    }
    std::size_t i = 0;
    if (selector[0] == '-') {
        if (selector.size() == 1) {
            return false;
        }
        i = 1;
    }
    for (; i < selector.size(); ++i) {
        if (!std::isdigit(static_cast<unsigned char>(selector[i]))) {
            return false;
        }
    }
    return true;
}

PFN_vkCreateDebugUtilsMessengerEXT createDebugMessengerFn = nullptr;
PFN_vkDestroyDebugUtilsMessengerEXT destroyDebugMessengerFn = nullptr;

VkBool32 VKAPI_PTR debugCallback(VkDebugUtilsMessageSeverityFlagBitsEXT /*severity*/,
                                 VkDebugUtilsMessageTypeFlagsEXT /*type*/,
                                 const VkDebugUtilsMessengerCallbackDataEXT* callbackData,
                                 void* /*userData*/) {
    std::cerr << "[vulkan validation] " << (callbackData ? callbackData->pMessage : "(null)") << '\n';
    return VK_FALSE;
}

// SDL bookkeeping flags live in Impl so the Impl destructor can unwind a
// partially constructed Renderer. These two helpers only do the work.
void initSdl() {
    if (!SDL_InitSubSystem(SDL_INIT_VIDEO)) {
        fail(std::string("SDL_InitSubSystem(SDL_INIT_VIDEO) failed: ") + SDL_GetError());
    }
    if (!SDL_Vulkan_LoadLibrary(nullptr)) {
        fail(std::string("SDL_Vulkan_LoadLibrary failed: ") + SDL_GetError());
    }
}

void shutdownSdl() {
    SDL_Vulkan_UnloadLibrary();
    SDL_QuitSubSystem(SDL_INIT_VIDEO);
}

struct EnumeratedDevice {
    VkPhysicalDevice handle = VK_NULL_HANDLE;
    DeviceInfo info{};
    VkPhysicalDeviceProperties properties{};
    std::vector<VkQueueFamilyProperties> queueFamilies;
};

std::vector<EnumeratedDevice> enumerateDevices(VkInstance instance) {
    std::uint32_t count = 0;
    checkResult(vkEnumeratePhysicalDevices(instance, &count, nullptr),
                "vkEnumeratePhysicalDevices");
    std::vector<EnumeratedDevice> devices;
    if (count == 0) {
        return devices;
    }
    std::vector<VkPhysicalDevice> handles(count);
    checkResult(vkEnumeratePhysicalDevices(instance, &count, handles.data()),
                "vkEnumeratePhysicalDevices");
    devices.reserve(count);
    for (std::size_t i = 0; i < count; ++i) {
        EnumeratedDevice device;
        device.handle = handles[i];
        vkGetPhysicalDeviceProperties(device.handle, &device.properties);
        device.info.index = i;
        device.info.vendorId = device.properties.vendorID;
        device.info.deviceType = device.properties.deviceType;
        device.info.name = device.properties.deviceName;
        std::uint32_t familyCount = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(device.handle, &familyCount, nullptr);
        if (familyCount > 0) {
            device.queueFamilies.resize(familyCount);
            vkGetPhysicalDeviceQueueFamilyProperties(device.handle, &familyCount,
                                                     device.queueFamilies.data());
        }
        devices.push_back(std::move(device));
    }
    return devices;
}

std::vector<DeviceInfo> deviceInfos(const std::vector<EnumeratedDevice>& devices) {
    std::vector<DeviceInfo> infos;
    infos.reserve(devices.size());
    for (const auto& device : devices) {
        infos.push_back(device.info);
    }
    return infos;
}

std::optional<std::uint32_t> findGraphicsFamily(const EnumeratedDevice& device) {
    for (std::uint32_t i = 0; i < device.queueFamilies.size(); ++i) {
        if (device.queueFamilies[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) {
            return i;
        }
    }
    return std::nullopt;
}

std::optional<std::uint32_t> findPresentFamily(VkInstance instance, VkSurfaceKHR surface,
                                               const EnumeratedDevice& device) {
    if (surface == VK_NULL_HANDLE) {
        return std::nullopt;
    }
    auto getSupport = reinterpret_cast<PFN_vkGetPhysicalDeviceSurfaceSupportKHR>(
        vkGetInstanceProcAddr(instance, "vkGetPhysicalDeviceSurfaceSupportKHR"));
    if (getSupport == nullptr) {
        // Fall back to SDL's helper, which uses the same extension.
        for (std::uint32_t i = 0; i < device.queueFamilies.size(); ++i) {
            if (SDL_Vulkan_GetPresentationSupport(instance, device.handle, i)) {
                return i;
            }
        }
        return std::nullopt;
    }
    for (std::uint32_t i = 0; i < device.queueFamilies.size(); ++i) {
        VkBool32 supported = VK_FALSE;
        checkResult(getSupport(device.handle, i, surface, &supported),
                    "vkGetPhysicalDeviceSurfaceSupportKHR");
        if (supported) {
            return i;
        }
    }
    return std::nullopt;
}

bool hasGraphicsQueue(const EnumeratedDevice& device) {
    return findGraphicsFamily(device).has_value();
}

bool hasPresentQueue(VkInstance instance, VkSurfaceKHR surface, const EnumeratedDevice& device) {
    return findPresentFamily(instance, surface, device).has_value();
}

std::size_t selectDevice(const std::vector<EnumeratedDevice>& devices,
                         const std::string& selector, bool needPresent, VkSurfaceKHR surface,
                         VkInstance instance) {
    const std::vector<DeviceInfo> infos = deviceInfos(devices);
    auto failWithList = [&](const std::string& reason) -> std::size_t {
        // The list travels in the exception; main() prints it once.
        fail(reason + "\n" + formatDeviceList(infos));
    };

    auto usable = [&](const EnumeratedDevice& device) {
        return hasGraphicsQueue(device) &&
               (!needPresent || hasPresentQueue(instance, surface, device));
    };

    if (selector.empty()) {
        for (std::size_t i = 0; i < devices.size(); ++i) {
            if (devices[i].properties.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU &&
                devices[i].properties.vendorID == 0x10DE && usable(devices[i])) {
                return i;
            }
        }
        for (std::size_t i = 0; i < devices.size(); ++i) {
            if (usable(devices[i])) {
                return i;
            }
        }
        return failWithList("No usable GPU device found (need a graphics queue" +
                            std::string(needPresent ? " and a present queue" : "") + ")");
    }

    if (isIntegerSelector(selector)) {
        long long index = 0;
        try {
            std::size_t consumed = 0;
            index = std::stoll(selector, &consumed);
            if (consumed != selector.size()) {
                return failWithList("Invalid --device index \"" + selector + "\"");
            }
        } catch (const std::exception&) {
            return failWithList("Invalid --device index \"" + selector + "\"");
        }
        if (index < 0 || static_cast<unsigned long long>(index) >= devices.size()) {
            return failWithList("No device with index " + selector);
        }
        if (!usable(devices[static_cast<std::size_t>(index)])) {
            return failWithList("Device " + selector + " (\"" + devices[static_cast<std::size_t>(index)].info.name +
                                "\") has no usable graphics" +
                                std::string(needPresent ? "/present" : "") + " queue");
        }
        return static_cast<std::size_t>(index);
    }

    // Case-insensitive substring of the device name; first match wins.
    const std::string needle = toLowerAscii(selector);
    std::vector<std::size_t> matches;
    for (std::size_t i = 0; i < devices.size(); ++i) {
        if (toLowerAscii(devices[i].info.name).find(needle) != std::string::npos) {
            matches.push_back(i);
        }
    }
    if (matches.empty()) {
        return failWithList("No device matching \"" + selector + "\"");
    }
    if (matches.size() > 1) {
        std::cerr << "Warning: --device \"" << selector << "\" matches " << matches.size()
                  << " devices; using first match [" << matches.front() << "] \""
                  << devices[matches.front()].info.name << "\"\n";
    }
    if (!usable(devices[matches.front()])) {
        return failWithList("Device [" + std::to_string(matches.front()) + "] \"" +
                            devices[matches.front()].info.name +
                            "\" has no usable graphics" +
                            std::string(needPresent ? "/present" : "") + " queue");
    }
    return matches.front();
}

// Creates a Vulkan 1.3 instance. On validation, enables the Khronos
// validation layer and VK_EXT_debug_utils and creates a debug messenger.
VkInstance createInstance(bool validation, bool preview, VkDebugUtilsMessengerEXT& messengerOut) {
    messengerOut = VK_NULL_HANDLE;
    createDebugMessengerFn = nullptr;
    destroyDebugMessengerFn = nullptr;

    std::vector<const char*> extensions;
    std::uint32_t sdlExtensionCount = 0;
    const char* const* sdlExtensions =
        SDL_Vulkan_GetInstanceExtensions(&sdlExtensionCount);
    if (sdlExtensions == nullptr) {
        fail(std::string("SDL_Vulkan_GetInstanceExtensions failed: ") + SDL_GetError());
    }
    for (std::uint32_t i = 0; i < sdlExtensionCount; ++i) {
        extensions.push_back(sdlExtensions[i]);
    }
    auto addExtension = [&extensions](const char* name) {
        if (std::find(extensions.begin(), extensions.end(), name) == extensions.end()) {
            extensions.push_back(name);
        }
    };
    if (preview) {
        addExtension(VK_KHR_SURFACE_EXTENSION_NAME);
        // VK_KHR_swapchain is a device extension, enabled on the logical
        // device in the Renderer constructor -- not here.
    }
    if (validation) {
        addExtension(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
    }

    std::vector<const char*> layers;
    if (validation) {
        std::uint32_t layerCount = 0;
        checkResult(vkEnumerateInstanceLayerProperties(&layerCount, nullptr),
                    "vkEnumerateInstanceLayerProperties");
        std::vector<VkLayerProperties> available(layerCount);
        checkResult(vkEnumerateInstanceLayerProperties(&layerCount, available.data()),
                    "vkEnumerateInstanceLayerProperties");
        bool found = false;
        for (const auto& layer : available) {
            if (std::strcmp(layer.layerName, "VK_LAYER_KHRONOS_validation") == 0) {
                found = true;
            }
        }
        if (!found) {
            fail(std::string("Validation requested but ") + "VK_LAYER_KHRONOS_validation" +
                 " is not available");
        }
        layers.push_back("VK_LAYER_KHRONOS_validation");
    }

    VkApplicationInfo appInfo{};
    appInfo.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
    appInfo.pApplicationName = "cube_video";
    appInfo.applicationVersion = VK_MAKE_VERSION(1, 0, 0);
    appInfo.pEngineName = "cube_video";
    appInfo.engineVersion = VK_MAKE_VERSION(1, 0, 0);
    appInfo.apiVersion = VK_API_VERSION_1_3;

    VkDebugUtilsMessengerCreateInfoEXT debugCreateInfo{};
    if (validation) {
        debugCreateInfo.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT;
        debugCreateInfo.messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT |
                                          VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT |
                                          VK_DEBUG_UTILS_MESSAGE_SEVERITY_INFO_BIT_EXT |
                                          VK_DEBUG_UTILS_MESSAGE_SEVERITY_VERBOSE_BIT_EXT;
        debugCreateInfo.messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT |
                                      VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT |
                                      VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT;
        debugCreateInfo.pfnUserCallback = &debugCallback;
    }

    VkInstanceCreateInfo createInfo{};
    createInfo.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
    createInfo.pApplicationInfo = &appInfo;
    createInfo.enabledLayerCount = static_cast<std::uint32_t>(layers.size());
    createInfo.ppEnabledLayerNames = layers.empty() ? nullptr : layers.data();
    createInfo.enabledExtensionCount = static_cast<std::uint32_t>(extensions.size());
    createInfo.ppEnabledExtensionNames = extensions.data();
    createInfo.pNext = validation ? &debugCreateInfo : nullptr;

    VkInstance instance = VK_NULL_HANDLE;
    checkResult(vkCreateInstance(&createInfo, nullptr, &instance), "vkCreateInstance");

    if (validation) {
        createDebugMessengerFn = reinterpret_cast<PFN_vkCreateDebugUtilsMessengerEXT>(
            vkGetInstanceProcAddr(instance, "vkCreateDebugUtilsMessengerEXT"));
        destroyDebugMessengerFn = reinterpret_cast<PFN_vkDestroyDebugUtilsMessengerEXT>(
            vkGetInstanceProcAddr(instance, "vkDestroyDebugUtilsMessengerEXT"));
        if (createDebugMessengerFn == nullptr) {
            vkDestroyInstance(instance, nullptr);
            fail("VK_EXT_debug_utils is not available");
        }
        VkDebugUtilsMessengerCreateInfoEXT messengerInfo = debugCreateInfo;
        if (createDebugMessengerFn(instance, &messengerInfo, nullptr, &messengerOut) !=
            VK_SUCCESS) {
            vkDestroyInstance(instance, nullptr);
            fail("vkCreateDebugUtilsMessengerEXT failed");
        }
    }
    return instance;
}

std::vector<std::uint8_t> readShaderFile(const std::string& path) {
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file) {
        fail("Failed to open shader file: " + path);
    }
    const std::streamsize size = file.tellg();
    if (size <= 0) {
        fail("Shader file is empty: " + path);
    }
    file.seekg(0);
    std::vector<std::uint8_t> data(static_cast<std::size_t>(size));
    if (!file.read(reinterpret_cast<char*>(data.data()), size)) {
        fail("Failed to read shader file: " + path);
    }
    return data;
}

std::uint32_t findMemoryType(VkPhysicalDevice physicalDevice, std::uint32_t typeBits,
                             VkMemoryPropertyFlags properties) {
    VkPhysicalDeviceMemoryProperties memoryProperties;
    vkGetPhysicalDeviceMemoryProperties(physicalDevice, &memoryProperties);
    for (std::uint32_t i = 0; i < memoryProperties.memoryTypeCount; ++i) {
        if ((typeBits & (1u << i)) != 0 &&
            (memoryProperties.memoryTypes[i].propertyFlags & properties) == properties) {
            return i;
        }
    }
    fail("No memory type found with the required properties");
}

VkBuffer createBuffer(VkDevice device, VkPhysicalDevice physicalDevice, VkDeviceSize size,
                      VkBufferUsageFlags usage, VkMemoryPropertyFlags properties,
                      VkBuffer& bufferOut, VkDeviceMemory& memoryOut) {
    VkBufferCreateInfo createInfo{};
    createInfo.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    createInfo.size = size;
    createInfo.usage = usage;
    createInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    checkResult(vkCreateBuffer(device, &createInfo, nullptr, &bufferOut), "vkCreateBuffer");

    VkMemoryRequirements requirements;
    vkGetBufferMemoryRequirements(device, bufferOut, &requirements);
    VkMemoryAllocateInfo allocateInfo{};
    allocateInfo.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    allocateInfo.allocationSize = requirements.size;
    allocateInfo.memoryTypeIndex = findMemoryType(physicalDevice, requirements.memoryTypeBits,
                                                  properties);
    checkResult(vkAllocateMemory(device, &allocateInfo, nullptr, &memoryOut),
                "vkAllocateMemory");
    checkResult(vkBindBufferMemory(device, bufferOut, memoryOut, 0), "vkBindBufferMemory");
    return bufferOut;
}

VkImage createImage(VkDevice device, VkPhysicalDevice physicalDevice, VkExtent3D extent,
                    VkFormat format, VkImageUsageFlags usage, VkImage& imageOut,
                    VkDeviceMemory& memoryOut) {
    VkImageCreateInfo createInfo{};
    createInfo.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    createInfo.imageType = VK_IMAGE_TYPE_2D;
    createInfo.format = format;
    createInfo.extent = extent;
    createInfo.mipLevels = 1;
    createInfo.arrayLayers = 1;
    createInfo.samples = VK_SAMPLE_COUNT_1_BIT;
    createInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
    createInfo.usage = usage;
    createInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    createInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    checkResult(vkCreateImage(device, &createInfo, nullptr, &imageOut), "vkCreateImage");

    VkMemoryRequirements requirements;
    vkGetImageMemoryRequirements(device, imageOut, &requirements);
    VkMemoryAllocateInfo allocateInfo{};
    allocateInfo.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    allocateInfo.allocationSize = requirements.size;
    allocateInfo.memoryTypeIndex = findMemoryType(physicalDevice, requirements.memoryTypeBits,
                                                  VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    checkResult(vkAllocateMemory(device, &allocateInfo, nullptr, &memoryOut),
                "vkAllocateMemory");
    checkResult(vkBindImageMemory(device, imageOut, memoryOut, 0), "vkBindImageMemory");
    return imageOut;
}

VkFormat findDepthFormat(VkPhysicalDevice physicalDevice) {
    const std::vector<VkFormat> candidates{VK_FORMAT_D32_SFLOAT, VK_FORMAT_D24_UNORM_S8_UINT,
                                           VK_FORMAT_D16_UNORM};
    for (VkFormat format : candidates) {
        VkFormatProperties properties;
        vkGetPhysicalDeviceFormatProperties(physicalDevice, format, &properties);
        if ((properties.optimalTilingFeatures &
             VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT) != 0) {
            return format;
        }
    }
    fail("No supported depth format found");
}

VkImageView createImageView(VkDevice device, VkImage image, VkFormat format,
                            VkImageAspectFlags aspect) {
    VkImageViewCreateInfo createInfo{};
    createInfo.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    createInfo.image = image;
    createInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
    createInfo.format = format;
    createInfo.subresourceRange.aspectMask = aspect;
    createInfo.subresourceRange.baseMipLevel = 0;
    createInfo.subresourceRange.levelCount = 1;
    createInfo.subresourceRange.baseArrayLayer = 0;
    createInfo.subresourceRange.layerCount = 1;
    VkImageView view = VK_NULL_HANDLE;
    checkResult(vkCreateImageView(device, &createInfo, nullptr, &view), "vkCreateImageView");
    return view;
}

void beginOneTimeCommand(VkDevice device, VkCommandPool pool, VkCommandBuffer& command) {
    VkCommandBufferAllocateInfo allocateInfo{};
    allocateInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    allocateInfo.commandPool = pool;
    allocateInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    allocateInfo.commandBufferCount = 1;
    checkResult(vkAllocateCommandBuffers(device, &allocateInfo, &command),
                "vkAllocateCommandBuffers");
    VkCommandBufferBeginInfo beginInfo{};
    beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    checkResult(vkBeginCommandBuffer(command, &beginInfo), "vkBeginCommandBuffer");
}

// Uploads host data to a new device-local buffer via a staging buffer.
void uploadToDeviceLocal(VkDevice device, VkPhysicalDevice physicalDevice, VkQueue queue,
                         VkCommandPool pool, const void* data, VkDeviceSize size,
                         VkBufferUsageFlags usage, VkBuffer& bufferOut,
                         VkDeviceMemory& memoryOut) {
    VkBuffer staging = VK_NULL_HANDLE;
    VkDeviceMemory stagingMemory = VK_NULL_HANDLE;
    createBuffer(device, physicalDevice, size, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                 VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                 staging, stagingMemory);
    void* mapped = nullptr;
    checkResult(vkMapMemory(device, stagingMemory, 0, size, 0, &mapped), "vkMapMemory");
    std::memcpy(mapped, data, static_cast<std::size_t>(size));
    vkUnmapMemory(device, stagingMemory);

    createBuffer(device, physicalDevice, size, VK_BUFFER_USAGE_TRANSFER_DST_BIT | usage,
                 VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, bufferOut, memoryOut);

    VkCommandBuffer command = VK_NULL_HANDLE;
    beginOneTimeCommand(device, pool, command);
    VkBufferCopy copy{};
    copy.size = size;
    vkCmdCopyBuffer(command, staging, bufferOut, 1, &copy);
    checkResult(vkEndCommandBuffer(command), "vkEndCommandBuffer");

    // Submit with a temporary fence and wait; free the command buffer
    // explicitly (no pool-wide free: the pool is shared with renderFrame).
    VkFenceCreateInfo fenceInfo{};
    fenceInfo.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
    VkFence fence = VK_NULL_HANDLE;
    checkResult(vkCreateFence(device, &fenceInfo, nullptr, &fence), "vkCreateFence");
    VkSubmitInfo submit{};
    submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &command;
    checkResult(vkQueueSubmit(queue, 1, &submit, fence), "vkQueueSubmit");
    checkResult(vkWaitForFences(device, 1, &fence, VK_TRUE, UINT64_MAX), "vkWaitForFences");
    vkDestroyFence(device, fence, nullptr);
    vkFreeCommandBuffers(device, pool, 1, &command);

    vkDestroyBuffer(device, staging, nullptr);
    vkFreeMemory(device, stagingMemory, nullptr);
}

}  // namespace

// ---------------------------------------------------------------------------
// Impl
// ---------------------------------------------------------------------------

struct Renderer::Impl {
    RendererOptions options;
    int width = 0;
    int height = 0;
    Mesh mesh;
    bool sdlVideoInit = false;
    bool vulkanLoaded = false;

    VkInstance instance = VK_NULL_HANDLE;
    VkDebugUtilsMessengerEXT debugMessenger = VK_NULL_HANDLE;
    VkPhysicalDevice physicalDevice = VK_NULL_HANDLE;
    VkDevice device = VK_NULL_HANDLE;
    VkQueue graphicsQueue = VK_NULL_HANDLE;
    std::uint32_t graphicsFamily = 0;
    VkQueue presentQueue = VK_NULL_HANDLE;
    std::uint32_t presentFamily = 0;
    bool hasPresentQueue = false;

    SDL_Window* window = nullptr;
    VkSurfaceKHR surface = VK_NULL_HANDLE;

    VkCommandPool commandPool = VK_NULL_HANDLE;
    VkCommandBuffer commandBuffer = VK_NULL_HANDLE;
    VkFence readbackFence = VK_NULL_HANDLE;

    VkImage colorImage = VK_NULL_HANDLE;
    VkDeviceMemory colorMemory = VK_NULL_HANDLE;
    VkImageView colorView = VK_NULL_HANDLE;
    VkFormat depthFormat = VK_FORMAT_D32_SFLOAT;
    VkImage depthImage = VK_NULL_HANDLE;
    VkDeviceMemory depthMemory = VK_NULL_HANDLE;
    VkImageView depthView = VK_NULL_HANDLE;
    VkRenderPass renderPass = VK_NULL_HANDLE;
    VkFramebuffer framebuffer = VK_NULL_HANDLE;

    VkPipelineLayout pipelineLayout = VK_NULL_HANDLE;
    VkPipeline pipeline = VK_NULL_HANDLE;
    VkShaderModule vertexShader = VK_NULL_HANDLE;
    VkShaderModule fragmentShader = VK_NULL_HANDLE;

    VkBuffer vertexBuffer = VK_NULL_HANDLE;
    VkDeviceMemory vertexMemory = VK_NULL_HANDLE;
    std::size_t uploadedVertexCount = 0;
    VkBuffer indexBuffer = VK_NULL_HANDLE;
    VkDeviceMemory indexMemory = VK_NULL_HANDLE;
    std::size_t uploadedIndexCount = 0;

    VkBuffer readbackBuffer = VK_NULL_HANDLE;
    VkDeviceMemory readbackMemory = VK_NULL_HANDLE;
    VkDeviceSize readbackSize = 0;

    // Preview / swapchain only.
    VkSwapchainKHR swapchain = VK_NULL_HANDLE;
    VkSurfaceFormatKHR swapchainFormat{};
    VkExtent2D swapchainExtent{};
    std::vector<VkImage> swapchainImages;
    std::vector<VkImageView> swapchainViews;
    VkSemaphore imageAvailableSemaphore = VK_NULL_HANDLE;
    VkSemaphore renderFinishedSemaphore = VK_NULL_HANDLE;

    void ensureMeshUploaded();
    void buildPipeline();
    void destroySwapchainParts();
    void createSwapchain();
    void recreateSwapchain();
    void presentPreview();

    ~Impl() {
        if (device != VK_NULL_HANDLE) {
            vkDeviceWaitIdle(device);
        }
        if (device != VK_NULL_HANDLE) {
            for (VkImageView view : swapchainViews) {
                vkDestroyImageView(device, view, nullptr);
            }
            swapchainViews.clear();
            if (swapchain != VK_NULL_HANDLE) {
                vkDestroySwapchainKHR(device, swapchain, nullptr);
                swapchain = VK_NULL_HANDLE;
            }
            if (imageAvailableSemaphore != VK_NULL_HANDLE) {
                vkDestroySemaphore(device, imageAvailableSemaphore, nullptr);
            }
            if (renderFinishedSemaphore != VK_NULL_HANDLE) {
                vkDestroySemaphore(device, renderFinishedSemaphore, nullptr);
            }
            if (framebuffer != VK_NULL_HANDLE) {
                vkDestroyFramebuffer(device, framebuffer, nullptr);
            }
            if (pipeline != VK_NULL_HANDLE) {
                vkDestroyPipeline(device, pipeline, nullptr);
            }
            if (pipelineLayout != VK_NULL_HANDLE) {
                vkDestroyPipelineLayout(device, pipelineLayout, nullptr);
            }
            if (vertexShader != VK_NULL_HANDLE) {
                vkDestroyShaderModule(device, vertexShader, nullptr);
            }
            if (fragmentShader != VK_NULL_HANDLE) {
                vkDestroyShaderModule(device, fragmentShader, nullptr);
            }
            if (renderPass != VK_NULL_HANDLE) {
                vkDestroyRenderPass(device, renderPass, nullptr);
            }
            if (colorView != VK_NULL_HANDLE) {
                vkDestroyImageView(device, colorView, nullptr);
            }
            if (depthView != VK_NULL_HANDLE) {
                vkDestroyImageView(device, depthView, nullptr);
            }
            if (colorImage != VK_NULL_HANDLE) {
                vkDestroyImage(device, colorImage, nullptr);
            }
            if (colorMemory != VK_NULL_HANDLE) {
                vkFreeMemory(device, colorMemory, nullptr);
            }
            if (depthImage != VK_NULL_HANDLE) {
                vkDestroyImage(device, depthImage, nullptr);
            }
            if (depthMemory != VK_NULL_HANDLE) {
                vkFreeMemory(device, depthMemory, nullptr);
            }
            if (vertexBuffer != VK_NULL_HANDLE) {
                vkDestroyBuffer(device, vertexBuffer, nullptr);
            }
            if (vertexMemory != VK_NULL_HANDLE) {
                vkFreeMemory(device, vertexMemory, nullptr);
            }
            if (indexBuffer != VK_NULL_HANDLE) {
                vkDestroyBuffer(device, indexBuffer, nullptr);
            }
            if (indexMemory != VK_NULL_HANDLE) {
                vkFreeMemory(device, indexMemory, nullptr);
            }
            if (readbackBuffer != VK_NULL_HANDLE) {
                vkDestroyBuffer(device, readbackBuffer, nullptr);
            }
            if (readbackMemory != VK_NULL_HANDLE) {
                vkFreeMemory(device, readbackMemory, nullptr);
            }
            if (readbackFence != VK_NULL_HANDLE) {
                vkDestroyFence(device, readbackFence, nullptr);
            }
            if (commandBuffer != VK_NULL_HANDLE && commandPool != VK_NULL_HANDLE) {
                vkFreeCommandBuffers(device, commandPool, 1, &commandBuffer);
            }
            if (commandPool != VK_NULL_HANDLE) {
                vkDestroyCommandPool(device, commandPool, nullptr);
            }
            vkDestroyDevice(device, nullptr);
            device = VK_NULL_HANDLE;
        }
        if (surface != VK_NULL_HANDLE && instance != VK_NULL_HANDLE) {
            SDL_Vulkan_DestroySurface(instance, surface, nullptr);
            surface = VK_NULL_HANDLE;
        }
        if (instance != VK_NULL_HANDLE) {
            if (debugMessenger != VK_NULL_HANDLE && destroyDebugMessengerFn != nullptr) {
                destroyDebugMessengerFn(instance, debugMessenger, nullptr);
                debugMessenger = VK_NULL_HANDLE;
            }
            vkDestroyInstance(instance, nullptr);
            instance = VK_NULL_HANDLE;
        }
        if (window != nullptr) {
            SDL_DestroyWindow(window);
            window = nullptr;
        }
        if (vulkanLoaded) {
            SDL_Vulkan_UnloadLibrary();
            vulkanLoaded = false;
        }
        if (sdlVideoInit) {
            SDL_QuitSubSystem(SDL_INIT_VIDEO);
            sdlVideoInit = false;
        }
    }
};

// ---------------------------------------------------------------------------
// Renderer construction
// ---------------------------------------------------------------------------

namespace {

struct PushConstants {
    Mat4 model;
    Mat4 view;
    Mat4 proj;
};

}  // namespace

void Renderer::Impl::ensureMeshUploaded() {
    if (vertexBuffer != VK_NULL_HANDLE &&
        uploadedVertexCount == mesh.vertices.size() &&
        uploadedIndexCount == mesh.indices.size() &&
        ((mesh.indices.empty() && indexBuffer == VK_NULL_HANDLE) ||
         (!mesh.indices.empty() && indexBuffer != VK_NULL_HANDLE))) {
        return;  // Uploaded once; re-upload only when the vertex count changes.
    }
    if (vertexBuffer != VK_NULL_HANDLE) {
        vkDestroyBuffer(device, vertexBuffer, nullptr);
        vkFreeMemory(device, vertexMemory, nullptr);
        vertexBuffer = VK_NULL_HANDLE;
        vertexMemory = VK_NULL_HANDLE;
    }
    if (indexBuffer != VK_NULL_HANDLE) {
        vkDestroyBuffer(device, indexBuffer, nullptr);
        vkFreeMemory(device, indexMemory, nullptr);
        indexBuffer = VK_NULL_HANDLE;
        indexMemory = VK_NULL_HANDLE;
    }
    if (!mesh.vertices.empty()) {
        uploadToDeviceLocal(device, physicalDevice, graphicsQueue,
                            commandPool, mesh.vertices.data(),
                            static_cast<VkDeviceSize>(mesh.vertices.size() * sizeof(Vertex)),
                            VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, vertexBuffer,
                            vertexMemory);
        uploadedVertexCount = mesh.vertices.size();
    } else {
        uploadedVertexCount = 0;
    }
    if (!mesh.indices.empty()) {
        uploadToDeviceLocal(device, physicalDevice, graphicsQueue,
                            commandPool, mesh.indices.data(),
                            static_cast<VkDeviceSize>(mesh.indices.size() * sizeof(std::uint32_t)),
                            VK_BUFFER_USAGE_INDEX_BUFFER_BIT, indexBuffer,
                            indexMemory);
        uploadedIndexCount = mesh.indices.size();
    } else {
        uploadedIndexCount = 0;
    }
}

VkShaderModule createShaderModule(VkDevice device, const std::string& path) {
    std::vector<std::uint8_t> code = readShaderFile(path);
    VkShaderModuleCreateInfo createInfo{};
    createInfo.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
    createInfo.codeSize = code.size();
    createInfo.pCode = reinterpret_cast<const std::uint32_t*>(code.data());
    VkShaderModule module = VK_NULL_HANDLE;
    checkResult(vkCreateShaderModule(device, &createInfo, nullptr, &module),
                "vkCreateShaderModule");
    return module;
}

void Renderer::Impl::buildPipeline() {
    vertexShader = createShaderModule(device,
                                           std::string(CUBE_SHADER_DIR) + "/cube.vert.spv");
    fragmentShader = createShaderModule(device,
                                             std::string(CUBE_SHADER_DIR) + "/cube.frag.spv");

    VkPushConstantRange pushRange{};
    pushRange.stageFlags = VK_SHADER_STAGE_VERTEX_BIT;
    pushRange.offset = 0;
    pushRange.size = sizeof(PushConstants);

    VkPipelineLayoutCreateInfo layoutInfo{};
    layoutInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    layoutInfo.pushConstantRangeCount = 1;
    layoutInfo.pPushConstantRanges = &pushRange;
    checkResult(vkCreatePipelineLayout(device, &layoutInfo, nullptr,
                                       &pipelineLayout),
                "vkCreatePipelineLayout");

    VkVertexInputBindingDescription binding{};
    binding.binding = 0;
    binding.stride = sizeof(Vertex);
    binding.inputRate = VK_VERTEX_INPUT_RATE_VERTEX;
    std::array<VkVertexInputAttributeDescription, 3> attributes{};
    attributes[0].binding = 0;
    attributes[0].location = 0;
    attributes[0].format = VK_FORMAT_R32G32B32_SFLOAT;
    attributes[0].offset = 0;
    attributes[1].binding = 0;
    attributes[1].location = 1;
    attributes[1].format = VK_FORMAT_R32G32B32_SFLOAT;
    attributes[1].offset = sizeof(std::array<float, 3>);
    attributes[2].binding = 0;
    attributes[2].location = 2;
    attributes[2].format = VK_FORMAT_R32G32B32_SFLOAT;
    attributes[2].offset = 2 * sizeof(std::array<float, 3>);

    VkPipelineVertexInputStateCreateInfo vertexInput{};
    vertexInput.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
    vertexInput.vertexBindingDescriptionCount = 1;
    vertexInput.pVertexBindingDescriptions = &binding;
    vertexInput.vertexAttributeDescriptionCount = attributes.size();
    vertexInput.pVertexAttributeDescriptions = attributes.data();

    VkPipelineInputAssemblyStateCreateInfo inputAssembly{};
    inputAssembly.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
    inputAssembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    inputAssembly.primitiveRestartEnable = VK_FALSE;

    VkPipelineViewportStateCreateInfo viewport{};
    viewport.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
    viewport.viewportCount = 1;
    viewport.scissorCount = 1;
    // Viewport/scissor values come from dynamic state, set per frame.

    VkPipelineRasterizationStateCreateInfo rasterization{};
    rasterization.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
    rasterization.depthClampEnable = VK_FALSE;
    rasterization.rasterizerDiscardEnable = VK_FALSE;
    rasterization.polygonMode = VK_POLYGON_MODE_FILL;
    rasterization.cullMode = VK_CULL_MODE_BACK_BIT;
    rasterization.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    rasterization.depthBiasEnable = VK_FALSE;
    rasterization.lineWidth = 1.0f;

    VkPipelineMultisampleStateCreateInfo multisample{};
    multisample.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
    multisample.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

    VkPipelineDepthStencilStateCreateInfo depthStencil{};
    depthStencil.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
    depthStencil.depthTestEnable = VK_TRUE;
    depthStencil.depthWriteEnable = VK_TRUE;
    depthStencil.depthCompareOp = VK_COMPARE_OP_LESS;
    depthStencil.depthBoundsTestEnable = VK_FALSE;
    depthStencil.stencilTestEnable = VK_FALSE;

    VkPipelineShaderStageCreateInfo stages[2]{};
    stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    stages[0].module = vertexShader;
    stages[0].pName = "main";
    stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    stages[1].module = fragmentShader;
    stages[1].pName = "main";

    VkDynamicState dynamicStates[2] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dynamicState{};
    dynamicState.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
    dynamicState.dynamicStateCount = 2;
    dynamicState.pDynamicStates = dynamicStates;

    VkPipelineColorBlendAttachmentState colorBlendAttachment{};
    colorBlendAttachment.colorWriteMask =
        VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT |
        VK_COLOR_COMPONENT_A_BIT;
    VkPipelineColorBlendStateCreateInfo colorBlend{};
    colorBlend.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
    colorBlend.attachmentCount = 1;
    colorBlend.pAttachments = &colorBlendAttachment;

    VkGraphicsPipelineCreateInfo pipelineInfo{};
    pipelineInfo.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
    pipelineInfo.stageCount = 2;
    pipelineInfo.pStages = stages;
    pipelineInfo.pVertexInputState = &vertexInput;
    pipelineInfo.pInputAssemblyState = &inputAssembly;
    pipelineInfo.pViewportState = &viewport;
    pipelineInfo.pRasterizationState = &rasterization;
    pipelineInfo.pMultisampleState = &multisample;
    pipelineInfo.pDepthStencilState = &depthStencil;
    pipelineInfo.pColorBlendState = &colorBlend;
    pipelineInfo.pDynamicState = &dynamicState;
    pipelineInfo.layout = pipelineLayout;
    pipelineInfo.renderPass = renderPass;
    pipelineInfo.subpass = 0;
    checkResult(vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &pipelineInfo,
                                          nullptr, &pipeline),
                "vkCreateGraphicsPipelines");
}

void Renderer::Impl::destroySwapchainParts() {
    for (VkImageView view : swapchainViews) {
        vkDestroyImageView(device, view, nullptr);
    }
    swapchainViews.clear();
    swapchainImages.clear();
    if (swapchain != VK_NULL_HANDLE) {
        vkDestroySwapchainKHR(device, swapchain, nullptr);
        swapchain = VK_NULL_HANDLE;
    }
}

void Renderer::Impl::createSwapchain() {
    destroySwapchainParts();
    if (surface == VK_NULL_HANDLE) {
        fail("Cannot create swapchain without a surface");
    }
    VkSurfaceCapabilitiesKHR capabilities{};
    checkResult(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(physicalDevice, surface,
                                                          &capabilities),
                "vkGetPhysicalDeviceSurfaceCapabilitiesKHR");
    std::uint32_t formatCount = 0;
    checkResult(vkGetPhysicalDeviceSurfaceFormatsKHR(physicalDevice, surface,
                                                     &formatCount, nullptr),
                "vkGetPhysicalDeviceSurfaceFormatsKHR");
    if (formatCount == 0) {
        fail("Surface has no supported formats");
    }
    std::vector<VkSurfaceFormatKHR> formats(formatCount);
    checkResult(vkGetPhysicalDeviceSurfaceFormatsKHR(physicalDevice, surface,
                                                     &formatCount, formats.data()),
                "vkGetPhysicalDeviceSurfaceFormatsKHR");
    std::uint32_t modeCount = 0;
    checkResult(vkGetPhysicalDeviceSurfacePresentModesKHR(physicalDevice, surface,
                                                          &modeCount, nullptr),
                "vkGetPhysicalDeviceSurfacePresentModesKHR");
    if (modeCount == 0) {
        fail("Surface has no supported present modes");
    }
    std::vector<VkPresentModeKHR> presentModes(modeCount);
    checkResult(vkGetPhysicalDeviceSurfacePresentModesKHR(physicalDevice, surface,
                                                          &modeCount, presentModes.data()),
                "vkGetPhysicalDeviceSurfacePresentModesKHR");

    swapchainFormat = formats.front();
    for (const auto& format : formats) {
        if (format.format == VK_FORMAT_B8G8R8A8_SRGB &&
            format.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) {
            swapchainFormat = format;
            break;
        }
    }
    if (swapchainFormat.format == formats.front().format &&
        swapchainFormat.colorSpace == formats.front().colorSpace) {
        // Preferred format not present; fall through with the first format.
    } else if (swapchainFormat.format == VK_FORMAT_B8G8R8A8_SRGB) {
        // Found the preferred format.
    } else {
        for (const auto& format : formats) {
            if (format.format == VK_FORMAT_R8G8B8A8_SRGB &&
                format.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) {
                swapchainFormat = format;
                break;
            }
        }
    }

    VkPresentModeKHR presentMode = VK_PRESENT_MODE_FIFO_KHR;
    for (VkPresentModeKHR mode : presentModes) {
        if (mode == VK_PRESENT_MODE_FIFO_KHR) {
            presentMode = mode;
            break;
        }
    }

    if (capabilities.currentExtent.width != std::numeric_limits<std::uint32_t>::max()) {
        swapchainExtent = capabilities.currentExtent;
    } else {
        swapchainExtent.width = std::clamp(
            static_cast<std::uint32_t>(width), capabilities.minImageExtent.width,
            capabilities.maxImageExtent.width);
        swapchainExtent.height = std::clamp(
            static_cast<std::uint32_t>(height), capabilities.minImageExtent.height,
            capabilities.maxImageExtent.height);
    }

    std::uint32_t imageCount = capabilities.minImageCount + 1;
    if (capabilities.maxImageCount > 0 && imageCount > capabilities.maxImageCount) {
        imageCount = capabilities.maxImageCount;
    }

    std::vector<std::uint32_t> queueFamilies;
    queueFamilies.push_back(graphicsFamily);
    if (hasPresentQueue && presentFamily != graphicsFamily) {
        queueFamilies.push_back(presentFamily);
    }

    VkSwapchainCreateInfoKHR createInfo{};
    createInfo.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
    createInfo.surface = surface;
    createInfo.minImageCount = imageCount;
    createInfo.imageFormat = swapchainFormat.format;
    createInfo.imageColorSpace = swapchainFormat.colorSpace;
    createInfo.imageExtent = swapchainExtent;
    createInfo.imageArrayLayers = 1;
    createInfo.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
                            VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    if (queueFamilies.size() > 1) {
        createInfo.imageSharingMode = VK_SHARING_MODE_CONCURRENT;
        createInfo.queueFamilyIndexCount = static_cast<std::uint32_t>(queueFamilies.size());
        createInfo.pQueueFamilyIndices = queueFamilies.data();
    } else {
        createInfo.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
    }
    createInfo.preTransform = capabilities.currentTransform;
    createInfo.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    createInfo.presentMode = presentMode;
    createInfo.clipped = VK_TRUE;
    createInfo.oldSwapchain = VK_NULL_HANDLE;
    checkResult(vkCreateSwapchainKHR(device, &createInfo, nullptr, &swapchain),
                "vkCreateSwapchainKHR");

    std::uint32_t actualCount = imageCount;
    checkResult(vkGetSwapchainImagesKHR(device, swapchain, &actualCount, nullptr),
                "vkGetSwapchainImagesKHR");
    swapchainImages.resize(actualCount);
    checkResult(vkGetSwapchainImagesKHR(device, swapchain, &actualCount,
                                        swapchainImages.data()),
                "vkGetSwapchainImagesKHR");
    swapchainViews.reserve(swapchainImages.size());
    for (VkImage image : swapchainImages) {
        swapchainViews.push_back(createImageView(device, image,
                                                      swapchainFormat.format,
                                                      VK_IMAGE_ASPECT_COLOR_BIT));
    }
}

void Renderer::Impl::recreateSwapchain() {
    checkResult(vkDeviceWaitIdle(device), "vkDeviceWaitIdle");
    createSwapchain();
}

void Renderer::Impl::presentPreview() {
    for (int attempt = 0; attempt < 2; ++attempt) {
        std::uint32_t imageIndex = 0;
        VkResult acquireResult = vkAcquireNextImageKHR(
            device, swapchain, UINT64_MAX, imageAvailableSemaphore,
            VK_NULL_HANDLE, &imageIndex);
        if (acquireResult == VK_ERROR_OUT_OF_DATE_KHR) {
            recreateSwapchain();
            continue;
        }
        if (acquireResult != VK_SUCCESS && acquireResult != VK_SUBOPTIMAL_KHR) {
            checkResult(acquireResult, "vkAcquireNextImageKHR");
        }

        checkResult(vkResetCommandBuffer(commandBuffer, 0), "vkResetCommandBuffer");
        VkCommandBufferBeginInfo beginInfo{};
        beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
        beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        checkResult(vkBeginCommandBuffer(commandBuffer, &beginInfo),
                    "vkBeginCommandBuffer");

        // Colour image is already in TRANSFER_SRC_OPTIMAL after readback.
        VkImageMemoryBarrier swapchainBarrier{};
        swapchainBarrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        swapchainBarrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        swapchainBarrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        swapchainBarrier.srcAccessMask = 0;
        swapchainBarrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        swapchainBarrier.image = swapchainImages[imageIndex];
        swapchainBarrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        swapchainBarrier.subresourceRange.baseMipLevel = 0;
        swapchainBarrier.subresourceRange.levelCount = 1;
        swapchainBarrier.subresourceRange.baseArrayLayer = 0;
        swapchainBarrier.subresourceRange.layerCount = 1;
        vkCmdPipelineBarrier(commandBuffer, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                             VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1,
                             &swapchainBarrier);

        VkImageBlit blit{};
        blit.srcSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        blit.srcSubresource.mipLevel = 0;
        blit.srcSubresource.baseArrayLayer = 0;
        blit.srcSubresource.layerCount = 1;
        blit.srcOffsets[1] = {static_cast<std::int32_t>(width),
                              static_cast<std::int32_t>(height), 1};
        blit.dstSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        blit.dstSubresource.mipLevel = 0;
        blit.dstSubresource.baseArrayLayer = 0;
        blit.dstSubresource.layerCount = 1;
        blit.dstOffsets[1] = {static_cast<std::int32_t>(swapchainExtent.width),
                              static_cast<std::int32_t>(swapchainExtent.height), 1};
        vkCmdBlitImage(commandBuffer, colorImage, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                       swapchainImages[imageIndex], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                       1, &blit, VK_FILTER_LINEAR);

        VkImageMemoryBarrier presentBarrier{};
        presentBarrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        presentBarrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        presentBarrier.newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
        presentBarrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        presentBarrier.dstAccessMask = 0;
        presentBarrier.image = swapchainImages[imageIndex];
        presentBarrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        presentBarrier.subresourceRange.baseMipLevel = 0;
        presentBarrier.subresourceRange.levelCount = 1;
        presentBarrier.subresourceRange.baseArrayLayer = 0;
        presentBarrier.subresourceRange.layerCount = 1;
        vkCmdPipelineBarrier(commandBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT,
                             VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, nullptr, 0, nullptr,
                             1, &presentBarrier);
        checkResult(vkEndCommandBuffer(commandBuffer), "vkEndCommandBuffer");

        VkSubmitInfo submit{};
        submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
        submit.waitSemaphoreCount = 1;
        submit.pWaitSemaphores = &imageAvailableSemaphore;
        VkPipelineStageFlags waitStage = VK_PIPELINE_STAGE_TRANSFER_BIT;
        submit.pWaitDstStageMask = &waitStage;
        submit.commandBufferCount = 1;
        submit.pCommandBuffers = &commandBuffer;
        submit.signalSemaphoreCount = 1;
        submit.pSignalSemaphores = &renderFinishedSemaphore;
        VkQueue queue = hasPresentQueue ? presentQueue : graphicsQueue;
        checkResult(vkQueueSubmit(queue, 1, &submit, VK_NULL_HANDLE), "vkQueueSubmit");

        VkPresentInfoKHR presentInfo{};
        presentInfo.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
        presentInfo.waitSemaphoreCount = 1;
        presentInfo.pWaitSemaphores = &renderFinishedSemaphore;
        presentInfo.swapchainCount = 1;
        presentInfo.pSwapchains = &swapchain;
        presentInfo.pImageIndices = &imageIndex;
        VkResult presentResult = vkQueuePresentKHR(queue, &presentInfo);
        // Preview only: keep the blit synchronous so the next frame can
        // safely reset the shared command buffer.
        checkResult(vkQueueWaitIdle(graphicsQueue), "vkQueueWaitIdle");

        if (presentResult == VK_ERROR_OUT_OF_DATE_KHR || presentResult == VK_SUBOPTIMAL_KHR) {
            recreateSwapchain();
            if (presentResult == VK_ERROR_OUT_OF_DATE_KHR && attempt == 0) {
                continue;
            }
        }
        checkResult(presentResult, "vkQueuePresentKHR");
        return;
    }
}

Renderer::Renderer(const RendererOptions& options, const Mesh& mesh)
    : impl_(std::make_unique<Impl>()) {
    if (options.width <= 0 || options.height <= 0) {
        fail("RendererOptions width and height must be positive");
    }
    impl_->options = options;
    impl_->width = options.width;
    impl_->height = options.height;
    impl_->mesh = mesh;

    initSdl();
    impl_->sdlVideoInit = true;
    impl_->vulkanLoaded = true;

    const bool preview = options.preview;
    if (preview) {
        impl_->window = SDL_CreateWindow("Rubik's Cube", options.width, options.height,
                                         SDL_WINDOW_VULKAN);
        checkBool(impl_->window != nullptr, "SDL_CreateWindow");
    }

    impl_->instance = createInstance(options.validation, preview, impl_->debugMessenger);

    if (preview) {
        checkBool(SDL_Vulkan_CreateSurface(impl_->window, impl_->instance, nullptr,
                                           &impl_->surface),
                  "SDL_Vulkan_CreateSurface");
    }

    const std::vector<EnumeratedDevice> devices = enumerateDevices(impl_->instance);
    const std::size_t selected =
        selectDevice(devices, options.device, preview, impl_->surface, impl_->instance);
    const EnumeratedDevice& chosen = devices[selected];
    impl_->physicalDevice = chosen.handle;
    auto graphicsFamily = findGraphicsFamily(chosen);
    if (!graphicsFamily.has_value()) {
        printDeviceList(deviceInfos(devices));
        fail("Selected device \"" + chosen.info.name + "\" has no graphics queue family");
    }
    impl_->graphicsFamily = *graphicsFamily;
    if (preview) {
        auto presentFamily = findPresentFamily(impl_->instance, impl_->surface, chosen);
        if (!presentFamily.has_value()) {
            printDeviceList(deviceInfos(devices));
            fail("Selected device \"" + chosen.info.name +
                 "\" has no present queue family for --preview");
        }
        impl_->presentFamily = *presentFamily;
        impl_->hasPresentQueue = true;
    }

    // Device extensions: only the swapchain in preview mode.
    std::vector<const char*> deviceExtensions;
    if (preview) {
        std::uint32_t extensionCount = 0;
        checkResult(vkEnumerateDeviceExtensionProperties(impl_->physicalDevice, nullptr,
                                                         &extensionCount, nullptr),
                    "vkEnumerateDeviceExtensionProperties");
        std::vector<VkExtensionProperties> available(extensionCount);
        checkResult(vkEnumerateDeviceExtensionProperties(impl_->physicalDevice, nullptr,
                                                         &extensionCount, available.data()),
                    "vkEnumerateDeviceExtensionProperties");
        bool supported = false;
        for (const auto& extension : available) {
            if (std::strcmp(extension.extensionName, VK_KHR_SWAPCHAIN_EXTENSION_NAME) == 0) {
                supported = true;
            }
        }
        if (!supported) {
            fail(std::string("Device does not support ") + VK_KHR_SWAPCHAIN_EXTENSION_NAME);
        }
        deviceExtensions.push_back(VK_KHR_SWAPCHAIN_EXTENSION_NAME);
    }

    std::vector<VkDeviceQueueCreateInfo> queueCreateInfos;
    std::set<std::uint32_t> queueFamilies{impl_->graphicsFamily};
    if (impl_->hasPresentQueue) {
        queueFamilies.insert(impl_->presentFamily);
    }
    const float queuePriority = 1.0f;
    for (std::uint32_t family : queueFamilies) {
        VkDeviceQueueCreateInfo queueInfo{};
        queueInfo.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
        queueInfo.queueFamilyIndex = family;
        queueInfo.queueCount = 1;
        queueInfo.pQueuePriorities = &queuePriority;
        queueCreateInfos.push_back(queueInfo);
    }

    VkDeviceCreateInfo deviceInfo{};
    deviceInfo.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
    deviceInfo.queueCreateInfoCount = static_cast<std::uint32_t>(queueCreateInfos.size());
    deviceInfo.pQueueCreateInfos = queueCreateInfos.data();
    deviceInfo.enabledExtensionCount = static_cast<std::uint32_t>(deviceExtensions.size());
    deviceInfo.ppEnabledExtensionNames =
        deviceExtensions.empty() ? nullptr : deviceExtensions.data();
    checkResult(vkCreateDevice(impl_->physicalDevice, &deviceInfo, nullptr, &impl_->device),
                "vkCreateDevice");
    vkGetDeviceQueue(impl_->device, impl_->graphicsFamily, 0, &impl_->graphicsQueue);
    if (impl_->hasPresentQueue) {
        vkGetDeviceQueue(impl_->device, impl_->presentFamily, 0, &impl_->presentQueue);
    }

    VkCommandPoolCreateInfo poolInfo{};
    poolInfo.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
    poolInfo.queueFamilyIndex = impl_->graphicsFamily;
    poolInfo.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    checkResult(vkCreateCommandPool(impl_->device, &poolInfo, nullptr, &impl_->commandPool),
                "vkCreateCommandPool");

    VkCommandBufferAllocateInfo commandAllocate{};
    commandAllocate.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    commandAllocate.commandPool = impl_->commandPool;
    commandAllocate.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    commandAllocate.commandBufferCount = 1;
    checkResult(vkAllocateCommandBuffers(impl_->device, &commandAllocate, &impl_->commandBuffer),
                "vkAllocateCommandBuffers");

    VkFenceCreateInfo fenceInfo{};
    fenceInfo.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
    checkResult(vkCreateFence(impl_->device, &fenceInfo, nullptr, &impl_->readbackFence),
                "vkCreateFence");

    // Off-screen colour + depth images.
    const VkExtent3D extent{static_cast<std::uint32_t>(options.width),
                            static_cast<std::uint32_t>(options.height), 1};
    createImage(impl_->device, impl_->physicalDevice, extent, VK_FORMAT_R8G8B8A8_UNORM,
                VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
                impl_->colorImage, impl_->colorMemory);
    impl_->colorView = createImageView(impl_->device, impl_->colorImage,
                                       VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_ASPECT_COLOR_BIT);

    impl_->depthFormat = findDepthFormat(impl_->physicalDevice);
    createImage(impl_->device, impl_->physicalDevice, extent, impl_->depthFormat,
                VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT, impl_->depthImage,
                impl_->depthMemory);
    impl_->depthView = createImageView(impl_->device, impl_->depthImage, impl_->depthFormat,
                                       VK_IMAGE_ASPECT_DEPTH_BIT);

    // Render pass.
    VkAttachmentDescription colorAttachment{};
    colorAttachment.format = VK_FORMAT_R8G8B8A8_UNORM;
    colorAttachment.samples = VK_SAMPLE_COUNT_1_BIT;
    colorAttachment.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    colorAttachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    colorAttachment.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    colorAttachment.finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;

    VkAttachmentDescription depthAttachment{};
    depthAttachment.format = impl_->depthFormat;
    depthAttachment.samples = VK_SAMPLE_COUNT_1_BIT;
    depthAttachment.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    depthAttachment.storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    depthAttachment.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    depthAttachment.finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;

    std::array<VkAttachmentReference, 1> colorRef{};
    colorRef[0].attachment = 0;
    colorRef[0].layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    VkAttachmentReference depthRef{};
    depthRef.attachment = 1;
    depthRef.layout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;

    VkSubpassDescription subpass{};
    subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    subpass.colorAttachmentCount = 1;
    subpass.pColorAttachments = colorRef.data();
    subpass.pDepthStencilAttachment = &depthRef;

    VkSubpassDependency dependency{};
    dependency.srcSubpass = VK_SUBPASS_EXTERNAL;
    dependency.dstSubpass = 0;
    dependency.srcStageMask = VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
                              VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    dependency.dstStageMask = VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
                              VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    dependency.srcAccessMask = 0;
    dependency.dstAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT |
                               VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;

    std::array<VkAttachmentDescription, 2> attachments{colorAttachment, depthAttachment};
    VkRenderPassCreateInfo renderPassInfo{};
    renderPassInfo.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
    renderPassInfo.attachmentCount = attachments.size();
    renderPassInfo.pAttachments = attachments.data();
    renderPassInfo.subpassCount = 1;
    renderPassInfo.pSubpasses = &subpass;
    renderPassInfo.dependencyCount = 1;
    renderPassInfo.pDependencies = &dependency;
    checkResult(vkCreateRenderPass(impl_->device, &renderPassInfo, nullptr, &impl_->renderPass),
                "vkCreateRenderPass");

    std::array<VkImageView, 2> views{impl_->colorView, impl_->depthView};
    VkFramebufferCreateInfo framebufferInfo{};
    framebufferInfo.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
    framebufferInfo.renderPass = impl_->renderPass;
    framebufferInfo.attachmentCount = views.size();
    framebufferInfo.pAttachments = views.data();
    framebufferInfo.width = static_cast<std::uint32_t>(options.width);
    framebufferInfo.height = static_cast<std::uint32_t>(options.height);
    framebufferInfo.layers = 1;
    checkResult(vkCreateFramebuffer(impl_->device, &framebufferInfo, nullptr,
                                    &impl_->framebuffer),
                "vkCreateFramebuffer");

    impl_->buildPipeline();

    // Host-visible readback buffer (tightly packed RGBA8).
    impl_->readbackSize = static_cast<VkDeviceSize>(options.width) *
                          static_cast<VkDeviceSize>(options.height) * 4u;
    createBuffer(impl_->device, impl_->physicalDevice, impl_->readbackSize,
                 VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                 VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                 impl_->readbackBuffer, impl_->readbackMemory);

    impl_->ensureMeshUploaded();

    if (preview) {
        VkSemaphoreCreateInfo semaphoreInfo{};
        semaphoreInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
        checkResult(vkCreateSemaphore(impl_->device, &semaphoreInfo, nullptr,
                                      &impl_->imageAvailableSemaphore),
                    "vkCreateSemaphore");
        checkResult(vkCreateSemaphore(impl_->device, &semaphoreInfo, nullptr,
                                      &impl_->renderFinishedSemaphore),
                    "vkCreateSemaphore");
        impl_->createSwapchain();
    }
}

Renderer::~Renderer() = default;

std::vector<std::uint8_t> Renderer::renderFrame(const Mat4& model, const Mat4& view,
                                                const Mat4& proj) {
    if (!impl_) {
        fail("Renderer has no Impl");
    }
    Impl& impl = *impl_;
    impl.ensureMeshUploaded();

    checkResult(vkResetFences(impl.device, 1, &impl.readbackFence), "vkResetFences");
    checkResult(vkResetCommandBuffer(impl.commandBuffer, 0), "vkResetCommandBuffer");

    VkCommandBufferBeginInfo beginInfo{};
    beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    checkResult(vkBeginCommandBuffer(impl.commandBuffer, &beginInfo), "vkBeginCommandBuffer");

    std::array<VkClearValue, 2> clearValues{};
    clearValues[0].color = {{0.0f, 0.0f, 0.0f, 1.0f}};
    clearValues[1].depthStencil = {1.0f, 0};
    VkRenderPassBeginInfo renderPassInfo{};
    renderPassInfo.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
    renderPassInfo.renderPass = impl.renderPass;
    renderPassInfo.framebuffer = impl.framebuffer;
    renderPassInfo.renderArea.extent.width = static_cast<std::uint32_t>(impl.width);
    renderPassInfo.renderArea.extent.height = static_cast<std::uint32_t>(impl.height);
    renderPassInfo.clearValueCount = clearValues.size();
    renderPassInfo.pClearValues = clearValues.data();
    vkCmdBeginRenderPass(impl.commandBuffer, &renderPassInfo, VK_SUBPASS_CONTENTS_INLINE);

    VkViewport viewport{};
    viewport.x = 0.0f;
    viewport.y = 0.0f;
    viewport.width = static_cast<float>(impl.width);
    viewport.height = static_cast<float>(impl.height);
    viewport.minDepth = 0.0f;
    viewport.maxDepth = 1.0f;
    VkRect2D scissor{};
    scissor.extent.width = static_cast<std::uint32_t>(impl.width);
    scissor.extent.height = static_cast<std::uint32_t>(impl.height);
    vkCmdSetViewport(impl.commandBuffer, 0, 1, &viewport);
    vkCmdSetScissor(impl.commandBuffer, 0, 1, &scissor);

    vkCmdBindPipeline(impl.commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, impl.pipeline);
    if (impl.vertexBuffer != VK_NULL_HANDLE) {
        VkDeviceSize offset = 0;
        vkCmdBindVertexBuffers(impl.commandBuffer, 0, 1, &impl.vertexBuffer, &offset);
    }
    if (impl.indexBuffer != VK_NULL_HANDLE) {
        vkCmdBindIndexBuffer(impl.commandBuffer, impl.indexBuffer, 0, VK_INDEX_TYPE_UINT32);
    }
    PushConstants push{};
    push.model = model;
    push.view = view;
    push.proj = proj;
    vkCmdPushConstants(impl.commandBuffer, impl.pipelineLayout, VK_SHADER_STAGE_VERTEX_BIT,
                       0, sizeof(PushConstants), &push);
    if (!impl.mesh.indices.empty()) {
        vkCmdDrawIndexed(impl.commandBuffer, static_cast<std::uint32_t>(impl.mesh.indices.size()),
                         1, 0, 0, 0);
    } else {
        vkCmdDraw(impl.commandBuffer, static_cast<std::uint32_t>(impl.mesh.vertices.size()), 1,
                  0, 0);
    }
    vkCmdEndRenderPass(impl.commandBuffer);

    // Colour attachment -> transfer source, then copy to the readback buffer.
    VkImageMemoryBarrier barrier{};
    barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    barrier.oldLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    barrier.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    barrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    barrier.image = impl.colorImage;
    barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    barrier.subresourceRange.baseMipLevel = 0;
    barrier.subresourceRange.levelCount = 1;
    barrier.subresourceRange.baseArrayLayer = 0;
    barrier.subresourceRange.layerCount = 1;
    vkCmdPipelineBarrier(impl.commandBuffer, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                         VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &barrier);

    VkBufferImageCopy region{};
    region.bufferOffset = 0;
    region.bufferRowLength = 0;  // tightly packed rows
    region.bufferImageHeight = 0;
    region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    region.imageSubresource.mipLevel = 0;
    region.imageSubresource.baseArrayLayer = 0;
    region.imageSubresource.layerCount = 1;
    region.imageExtent.width = static_cast<std::uint32_t>(impl.width);
    region.imageExtent.height = static_cast<std::uint32_t>(impl.height);
    region.imageExtent.depth = 1;
    vkCmdCopyImageToBuffer(impl.commandBuffer, impl.colorImage,
                           VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, impl.readbackBuffer, 1,
                           &region);
    checkResult(vkEndCommandBuffer(impl.commandBuffer), "vkEndCommandBuffer");

    VkSubmitInfo submit{};
    submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &impl.commandBuffer;
    checkResult(vkQueueSubmit(impl.graphicsQueue, 1, &submit, impl.readbackFence),
                "vkQueueSubmit");
    checkResult(vkWaitForFences(impl.device, 1, &impl.readbackFence, VK_TRUE, UINT64_MAX),
                "vkWaitForFences");

    std::vector<std::uint8_t> pixels(static_cast<std::size_t>(impl.readbackSize));
    void* mapped = nullptr;
    checkResult(vkMapMemory(impl.device, impl.readbackMemory, 0, impl.readbackSize, 0, &mapped),
                "vkMapMemory");
    std::memcpy(pixels.data(), mapped, pixels.size());
    vkUnmapMemory(impl.device, impl.readbackMemory);

    if (impl.options.preview && impl.swapchain != VK_NULL_HANDLE) {
        impl.presentPreview();
    }
    return pixels;
}

std::vector<DeviceInfo> Renderer::listDevices(bool validation) {
    // Standalone enumeration: bring up SDL + a temporary instance, then tear
    // it all down. Deliberately surface-free.
    bool sdlVideoInit = false;
    bool vulkanLoaded = false;
    try {
        if (!SDL_InitSubSystem(SDL_INIT_VIDEO)) {
            fail(std::string("SDL_InitSubSystem(SDL_INIT_VIDEO) failed: ") + SDL_GetError());
        }
        sdlVideoInit = true;
        if (!SDL_Vulkan_LoadLibrary(nullptr)) {
            fail(std::string("SDL_Vulkan_LoadLibrary failed: ") + SDL_GetError());
        }
        vulkanLoaded = true;

        VkDebugUtilsMessengerEXT messenger = VK_NULL_HANDLE;
        VkInstance instance = createInstance(validation, /*preview=*/false, messenger);
        std::vector<DeviceInfo> result;
        try {
            result = deviceInfos(enumerateDevices(instance));
        } catch (...) {
            if (messenger != VK_NULL_HANDLE && destroyDebugMessengerFn != nullptr) {
                destroyDebugMessengerFn(instance, messenger, nullptr);
            }
            vkDestroyInstance(instance, nullptr);
            throw;
        }
        if (messenger != VK_NULL_HANDLE && destroyDebugMessengerFn != nullptr) {
            destroyDebugMessengerFn(instance, messenger, nullptr);
        }
        vkDestroyInstance(instance, nullptr);
        return result;
    } catch (...) {
        if (vulkanLoaded) {
            SDL_Vulkan_UnloadLibrary();
        }
        if (sdlVideoInit) {
            SDL_QuitSubSystem(SDL_INIT_VIDEO);
        }
        throw;
    }
}

}  // namespace cube
