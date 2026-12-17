// Copyright (C) 2017-2026 Chris Liebert

#include "graphics/vulkan_renderer.h"
#include "graphics/gl_code.h"
#include "common/log.h"
#include "graphics/scene_graph.h"
#include "graphics/camera.h"
#include "graphics/shadow_map.h"
#include "vulkan_shaders_spv.h"

#include <iostream>
#include <vector>
#include <cstring>
#include <cstdint>
#include <set>
#include <algorithm>
#include <limits>
#include <cmath>
#include <memory>
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>

#if defined(DESKTOP_APP) && !defined(__ANDROID__)
#define GLFW_INCLUDE_VULKAN
#include <GLFW/glfw3.h>
#endif

namespace {

// Per-draw push constant block (model transform)
struct PushConstantBlock {
    glm::mat4 model;
};

// Per-frame uniform buffer object (std140). Must match FrameUBO in vulkan_shaders/*.vert|frag.
struct FrameUBO {
    glm::mat4 proj;
    glm::mat4 view;
    glm::vec4 lightPos;
    glm::mat4 lightSpace;     // world -> Vulkan light clip space for the shadow map
    glm::vec4 lightDirWorld;  // normalized direction towards the sun
    glm::vec4 shadowParams;   // x: 1 when the shadow map was rendered this frame
};

// Embedded SPIR-V (kVertexShaderSpv, kFragmentShaderSpv, kShadowDepthVertexShaderSpv,
// kSkyboxVertexShaderSpv, kSkyboxFragmentShaderSpv) comes from vulkan_shaders_spv.h, generated
// from native/src/graphics/vulkan_shaders/ by tools/compile_vulkan_shaders.sh.

// Same face order as GL3SceneGraphRenderer::loadSkyboxCubemap (GL_TEXTURE_CUBE_MAP_POSITIVE_X + i).
const char* kSkyboxFaceNames[6] = { "px", "nx", "py", "ny", "pz", "nz" };
const char* kSkyboxFaceExtensions[3] = { ".jpg", ".png", ".jpeg" };

const glm::vec3 kLightWorld(22.0f, 44.0f, 28.0f);

// Shadow map settings, identical to GL3SceneGraphRenderer (gl3_renderer.cc) so both backends
// produce the same shadows.
constexpr uint32_t kShadowMapSize = 2048;
constexpr float kShadowRadius = 40.0f;
constexpr float kShadowZPadding = 60.0f;

// OpenGL clip space (z in [-1,1], y up) -> Vulkan clip space (z in [0,1], y down).
glm::mat4 glToVkClip() {
    return glm::mat4(
        glm::vec4(1.0f,  0.0f, 0.0f, 0.0f),
        glm::vec4(0.0f, -1.0f, 0.0f, 0.0f),
        glm::vec4(0.0f,  0.0f, 0.5f, 0.0f),
        glm::vec4(0.0f,  0.0f, 0.5f, 1.0f));
}

// Orthographic light box fitted around a point ahead of the camera and snapped to whole
// shadow-map texels (same as GL3SceneGraphRenderer::renderShadowPass / sdlgl3-wavefront
// fitDirectionalShadowMatrix). Returns the OpenGL-convention light-space matrix.
glm::mat4 fitDirectionalShadowMatrix(const glm::mat4& view) {
    const glm::mat4 inv_view = glm::inverse(view);
    const glm::vec3 cam_pos(inv_view[3]);
    const glm::vec3 cam_fwd = -glm::normalize(glm::vec3(inv_view[2]));
    const glm::vec3 light_dir = glm::normalize(kLightWorld);
    const glm::vec3 light_up = std::abs(light_dir.y) > 0.99f ? glm::vec3(0.0f, 0.0f, 1.0f) : glm::vec3(0.0f, 1.0f, 0.0f);
    glm::vec3 center = cam_pos + cam_fwd * (kShadowRadius * 0.6f);
    const glm::mat4 light_rot = glm::lookAt(glm::vec3(0.0f), -light_dir, light_up);
    glm::vec3 center_ls = glm::vec3(light_rot * glm::vec4(center, 1.0f));
    const float texel = (2.0f * kShadowRadius) / static_cast<float>(kShadowMapSize);
    center_ls.x = std::floor(center_ls.x / texel) * texel;
    center_ls.y = std::floor(center_ls.y / texel) * texel;
    center = glm::vec3(glm::inverse(light_rot) * glm::vec4(center_ls, 1.0f));
    const float light_distance = kShadowRadius + kShadowZPadding;
    return ShadowMap::computeLightSpaceMatrix(center + light_dir * light_distance, center, light_up,
            kShadowRadius, 0.1f, 2.0f * light_distance);
}

} // namespace

VulkanRenderer::VulkanRenderer()
    : instance(VK_NULL_HANDLE)
    , physicalDevice(VK_NULL_HANDLE)
    , device(VK_NULL_HANDLE)
    , graphicsQueue(VK_NULL_HANDLE)
    , presentQueue(VK_NULL_HANDLE)
    , surface(VK_NULL_HANDLE)
    , swapChain(VK_NULL_HANDLE)
    , renderPass(VK_NULL_HANDLE)
    , pipelineLayout(VK_NULL_HANDLE)
    , graphicsPipeline(VK_NULL_HANDLE)
    , commandPool(VK_NULL_HANDLE)
    , imageAvailableSemaphore(VK_NULL_HANDLE)
    , renderFinishedSemaphore(VK_NULL_HANDLE)
    , inFlightFence(VK_NULL_HANDLE)
    , window(nullptr)
    , isHeadless(true)
    , initialized(false)
    , framebufferResized(false)
    , vsync_enabled(false)
    , graphicsQueueFamilyIndex(0)
    , presentQueueFamilyIndex(0)
    , swapChainExtent{1200, 800}
#if defined(DROIDGFXSIM_HAS_VULKAN)
    , swapChainImageFormat(VK_FORMAT_B8G8R8A8_UNORM)
    , depthFormat(VK_FORMAT_D32_SFLOAT)
#else
    , swapChainImageFormat(0)
    , depthFormat(0)
#endif
    , depthImage(VK_NULL_HANDLE)
    , depthImageMemory(VK_NULL_HANDLE)
    , depthImageView(VK_NULL_HANDLE)
    , offscreenImage(VK_NULL_HANDLE)
    , offscreenImageMemory(VK_NULL_HANDLE)
    , offscreenImageView(VK_NULL_HANDLE)
    , descriptorSetLayout(VK_NULL_HANDLE)
    , descriptorPool(VK_NULL_HANDLE)
    , uniformBuffer(VK_NULL_HANDLE)
    , uniformBufferMemory(VK_NULL_HANDLE)
    , uniformBufferMapped(nullptr)
    , defaultTexture{}
    , shadowSetLayout(VK_NULL_HANDLE)
    , shadowDescriptorPool(VK_NULL_HANDLE)
    , shadowDescriptorSet(VK_NULL_HANDLE)
    , shadowRenderPass(VK_NULL_HANDLE)
    , shadowPipeline(VK_NULL_HANDLE)
    , shadowImage(VK_NULL_HANDLE)
    , shadowImageMemory(VK_NULL_HANDLE)
    , shadowImageView(VK_NULL_HANDLE)
    , shadowSampler(VK_NULL_HANDLE)
    , shadowFramebuffer(VK_NULL_HANDLE)
    , shadowMapReady(false)
    , overlay_(nullptr)
    , hasFrustum(false)
    , renderStats{}
{
}

VulkanRenderer::~VulkanRenderer() {
    cleanup();
}

bool VulkanRenderer::isSupported() {
#if defined(DROIDGFXSIM_HAS_VULKAN)
    uint32_t extensionCount = 0;
    VkResult res = vkEnumerateInstanceExtensionProperties(nullptr, &extensionCount, nullptr);
    if (res != VK_SUCCESS) {
        LOGI("Vulkan probe: vkEnumerateInstanceExtensionProperties returned %d", res);
        return false;
    }

    VkApplicationInfo appInfo{};
    appInfo.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
    appInfo.pApplicationName = "VulkanSupportProbe";
    appInfo.applicationVersion = VK_MAKE_VERSION(1, 0, 0);
    appInfo.pEngineName = "droidgfxsim";
    appInfo.engineVersion = VK_MAKE_VERSION(1, 0, 0);
    appInfo.apiVersion = VK_API_VERSION_1_0;

    VkInstanceCreateInfo createInfo{};
    createInfo.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
    createInfo.pApplicationInfo = &appInfo;

    VkInstance testInstance = VK_NULL_HANDLE;
    res = vkCreateInstance(&createInfo, nullptr, &testInstance);
    if (res != VK_SUCCESS) {
        LOGI("Vulkan probe: instance creation returned %d", res);
        return false;
    }

    uint32_t deviceCount = 0;
    vkEnumeratePhysicalDevices(testInstance, &deviceCount, nullptr);
    vkDestroyInstance(testInstance, nullptr);

    if (deviceCount == 0) {
        LOGI("Vulkan probe: 0 physical devices found.");
        return false;
    }

    LOGI("Vulkan is supported (%u physical devices found)", deviceCount);
    return true;
#else
    LOGI("Vulkan is disabled or headers are missing at compile time.");
    return false;
#endif
}

uint32_t VulkanRenderer::findMemoryType(uint32_t typeFilter, uint32_t properties) {
#if defined(DROIDGFXSIM_HAS_VULKAN)
    VkPhysicalDeviceMemoryProperties memProperties;
    vkGetPhysicalDeviceMemoryProperties(physicalDevice, &memProperties);

    for (uint32_t i = 0; i < memProperties.memoryTypeCount; i++) {
        if ((typeFilter & (1 << i)) && (memProperties.memoryTypes[i].propertyFlags & properties) == properties) {
            return i;
        }
    }
    LOGE("Failed to find suitable memory type for Vulkan buffer/image (filter: 0x%x, props: 0x%x)", typeFilter, properties);
#else
    (void)typeFilter;
    (void)properties;
#endif
    return 0;
}

VkFormat VulkanRenderer::findDepthFormat() {
#if defined(DROIDGFXSIM_HAS_VULKAN)
    const VkFormat candidates[] = {
        VK_FORMAT_D32_SFLOAT,
        VK_FORMAT_D32_SFLOAT_S8_UINT,
        VK_FORMAT_D24_UNORM_S8_UINT
    };
    for (VkFormat candidate : candidates) {
        VkFormatProperties props{};
        vkGetPhysicalDeviceFormatProperties(physicalDevice, candidate, &props);
        if ((props.optimalTilingFeatures & VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT) ==
            VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT) {
            return candidate;
        }
    }
    return VK_FORMAT_D32_SFLOAT;
#else
    return 0;
#endif
}

void VulkanRenderer::createBuffer(uint64_t size, uint32_t usage, uint32_t properties, VkBuffer& buffer, VkDeviceMemory& bufferMemory) {
#if defined(DROIDGFXSIM_HAS_VULKAN)
    VkBufferCreateInfo bufferInfo{};
    bufferInfo.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    bufferInfo.size = size;
    bufferInfo.usage = usage;
    bufferInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;

    VkResult res = vkCreateBuffer(device, &bufferInfo, nullptr, &buffer);
    if (res != VK_SUCCESS) {
        LOGE("Failed to create Vulkan buffer of size %llu (VkResult %d)", static_cast<unsigned long long>(size), res);
        buffer = VK_NULL_HANDLE;
        return;
    }

    VkMemoryRequirements memRequirements;
    vkGetBufferMemoryRequirements(device, buffer, &memRequirements);

    VkMemoryAllocateInfo allocInfo{};
    allocInfo.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    allocInfo.allocationSize = memRequirements.size;
    allocInfo.memoryTypeIndex = findMemoryType(memRequirements.memoryTypeBits, properties);

    res = vkAllocateMemory(device, &allocInfo, nullptr, &bufferMemory);
    if (res != VK_SUCCESS) {
        LOGE("Failed to allocate buffer memory (VkResult %d)", res);
        vkDestroyBuffer(device, buffer, nullptr);
        buffer = VK_NULL_HANDLE;
        bufferMemory = VK_NULL_HANDLE;
        return;
    }

    vkBindBufferMemory(device, buffer, bufferMemory, 0);
#else
    (void)size; (void)usage; (void)properties; (void)buffer; (void)bufferMemory;
#endif
}

void VulkanRenderer::uploadBufferData(VkDeviceMemory memory, const void* data, uint64_t size) {
#if defined(DROIDGFXSIM_HAS_VULKAN)
    if (!memory || !data || size == 0) return;
    void* mapped = nullptr;
    VkResult res = vkMapMemory(device, memory, 0, size, 0, &mapped);
    if (res == VK_SUCCESS && mapped) {
        std::memcpy(mapped, data, static_cast<size_t>(size));
        vkUnmapMemory(device, memory);
    } else {
        LOGE("Failed to map memory for buffer upload (VkResult %d)", res);
    }
#else
    (void)memory; (void)data; (void)size;
#endif
}

void VulkanRenderer::createImage(uint32_t width, uint32_t height, uint32_t format, uint32_t tiling, uint32_t usage, uint32_t properties, VkImage& image, VkDeviceMemory& imageMemory) {
#if defined(DROIDGFXSIM_HAS_VULKAN)
    VkImageCreateInfo imageInfo{};
    imageInfo.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    imageInfo.imageType = VK_IMAGE_TYPE_2D;
    imageInfo.extent.width = width;
    imageInfo.extent.height = height;
    imageInfo.extent.depth = 1;
    imageInfo.mipLevels = 1;
    imageInfo.arrayLayers = 1;
    imageInfo.format = static_cast<VkFormat>(format);
    imageInfo.tiling = static_cast<VkImageTiling>(tiling);
    imageInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    imageInfo.usage = static_cast<VkImageUsageFlags>(usage);
    imageInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    imageInfo.samples = VK_SAMPLE_COUNT_1_BIT;

    VkResult res = vkCreateImage(device, &imageInfo, nullptr, &image);
    if (res != VK_SUCCESS) {
        LOGE("Failed to create Vulkan image (%ux%u, VkResult %d)", width, height, res);
        image = VK_NULL_HANDLE;
        return;
    }

    VkMemoryRequirements memRequirements;
    vkGetImageMemoryRequirements(device, image, &memRequirements);

    VkMemoryAllocateInfo allocInfo{};
    allocInfo.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    allocInfo.allocationSize = memRequirements.size;
    allocInfo.memoryTypeIndex = findMemoryType(memRequirements.memoryTypeBits, properties);

    res = vkAllocateMemory(device, &allocInfo, nullptr, &imageMemory);
    if (res != VK_SUCCESS) {
        LOGE("Failed to allocate Vulkan image memory (VkResult %d)", res);
        vkDestroyImage(device, image, nullptr);
        image = VK_NULL_HANDLE;
        imageMemory = VK_NULL_HANDLE;
        return;
    }

    vkBindImageMemory(device, image, imageMemory, 0);
#else
    (void)width; (void)height; (void)format; (void)tiling; (void)usage; (void)properties; (void)image; (void)imageMemory;
#endif
}

VkImageView VulkanRenderer::createImageView(VkImage image, uint32_t format, uint32_t aspectFlags) {
#if defined(DROIDGFXSIM_HAS_VULKAN)
    VkImageViewCreateInfo viewInfo{};
    viewInfo.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    viewInfo.image = image;
    viewInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
    viewInfo.format = static_cast<VkFormat>(format);
    viewInfo.subresourceRange.aspectMask = static_cast<VkImageAspectFlags>(aspectFlags);
    viewInfo.subresourceRange.baseMipLevel = 0;
    viewInfo.subresourceRange.levelCount = 1;
    viewInfo.subresourceRange.baseArrayLayer = 0;
    viewInfo.subresourceRange.layerCount = 1;

    VkImageView imageView = VK_NULL_HANDLE;
    VkResult res = vkCreateImageView(device, &viewInfo, nullptr, &imageView);
    if (res != VK_SUCCESS) {
        LOGE("Failed to create Vulkan image view (VkResult %d)", res);
        return VK_NULL_HANDLE;
    }
    return imageView;
#else
    (void)image; (void)format; (void)aspectFlags;
    return VK_NULL_HANDLE;
#endif
}

VkCommandBuffer VulkanRenderer::beginSingleTimeCommands() {
#if defined(DROIDGFXSIM_HAS_VULKAN)
    VkCommandBufferAllocateInfo allocInfo{};
    allocInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    allocInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    allocInfo.commandPool = commandPool;
    allocInfo.commandBufferCount = 1;

    VkCommandBuffer commandBuffer = VK_NULL_HANDLE;
    vkAllocateCommandBuffers(device, &allocInfo, &commandBuffer);

    VkCommandBufferBeginInfo beginInfo{};
    beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(commandBuffer, &beginInfo);
    return commandBuffer;
#else
    return VK_NULL_HANDLE;
#endif
}

void VulkanRenderer::endSingleTimeCommands(VkCommandBuffer commandBuffer) {
#if defined(DROIDGFXSIM_HAS_VULKAN)
    if (commandBuffer == VK_NULL_HANDLE) return;
    vkEndCommandBuffer(commandBuffer);

    VkSubmitInfo submitInfo{};
    submitInfo.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    submitInfo.commandBufferCount = 1;
    submitInfo.pCommandBuffers = &commandBuffer;

    vkQueueSubmit(graphicsQueue, 1, &submitInfo, VK_NULL_HANDLE);
    vkQueueWaitIdle(graphicsQueue);
    vkFreeCommandBuffers(device, commandPool, 1, &commandBuffer);
#else
    (void)commandBuffer;
#endif
}

void VulkanRenderer::transitionImageLayout(VkImage image, uint32_t format, uint32_t oldLayout, uint32_t newLayout) {
#if defined(DROIDGFXSIM_HAS_VULKAN)
    (void)format;
    VkCommandBuffer cmd = beginSingleTimeCommands();
    if (cmd == VK_NULL_HANDLE) return;

    VkImageMemoryBarrier barrier{};
    barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    barrier.oldLayout = static_cast<VkImageLayout>(oldLayout);
    barrier.newLayout = static_cast<VkImageLayout>(newLayout);
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = image;
    barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    barrier.subresourceRange.baseMipLevel = 0;
    barrier.subresourceRange.levelCount = 1;
    barrier.subresourceRange.baseArrayLayer = 0;
    barrier.subresourceRange.layerCount = 1;

    VkPipelineStageFlags sourceStage = VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;
    VkPipelineStageFlags destinationStage = VK_PIPELINE_STAGE_TRANSFER_BIT;

    if (oldLayout == VK_IMAGE_LAYOUT_UNDEFINED && newLayout == VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL) {
        barrier.srcAccessMask = 0;
        barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        sourceStage = VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;
        destinationStage = VK_PIPELINE_STAGE_TRANSFER_BIT;
    } else if (oldLayout == VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL && newLayout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL) {
        barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        sourceStage = VK_PIPELINE_STAGE_TRANSFER_BIT;
        destinationStage = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
    }

    vkCmdPipelineBarrier(cmd, sourceStage, destinationStage, 0, 0, nullptr, 0, nullptr, 1, &barrier);
    endSingleTimeCommands(cmd);
#else
    (void)image; (void)format; (void)oldLayout; (void)newLayout;
#endif
}

void VulkanRenderer::copyBufferToImage(VkBuffer buffer, VkImage image, uint32_t width, uint32_t height) {
#if defined(DROIDGFXSIM_HAS_VULKAN)
    VkCommandBuffer cmd = beginSingleTimeCommands();
    if (cmd == VK_NULL_HANDLE) return;

    VkBufferImageCopy region{};
    region.bufferOffset = 0;
    region.bufferRowLength = 0;
    region.bufferImageHeight = 0;
    region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    region.imageSubresource.mipLevel = 0;
    region.imageSubresource.baseArrayLayer = 0;
    region.imageSubresource.layerCount = 1;
    region.imageOffset = {0, 0, 0};
    region.imageExtent = {width, height, 1};

    vkCmdCopyBufferToImage(cmd, buffer, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
    endSingleTimeCommands(cmd);
#else
    (void)buffer; (void)image; (void)width; (void)height;
#endif
}

bool VulkanRenderer::createTextureFromRGBA(const unsigned char* rgbaPixels, uint32_t width, uint32_t height, TextureResource& outTex) {
#if defined(DROIDGFXSIM_HAS_VULKAN)
    if (!rgbaPixels || width == 0 || height == 0 || device == VK_NULL_HANDLE ||
        descriptorPool == VK_NULL_HANDLE || descriptorSetLayout == VK_NULL_HANDLE) {
        return false;
    }

    const VkDeviceSize imageSize = static_cast<VkDeviceSize>(width) * static_cast<VkDeviceSize>(height) * 4u;
    VkBuffer stagingBuffer = VK_NULL_HANDLE;
    VkDeviceMemory stagingMemory = VK_NULL_HANDLE;
    createBuffer(imageSize,
                 VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                 VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                 stagingBuffer,
                 stagingMemory);
    if (stagingBuffer == VK_NULL_HANDLE || stagingMemory == VK_NULL_HANDLE) {
        return false;
    }
    uploadBufferData(stagingMemory, rgbaPixels, imageSize);

    createImage(width,
                height,
                VK_FORMAT_R8G8B8A8_UNORM,
                VK_IMAGE_TILING_OPTIMAL,
                VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
                outTex.image,
                outTex.memory);

    if (outTex.image == VK_NULL_HANDLE) {
        vkDestroyBuffer(device, stagingBuffer, nullptr);
        vkFreeMemory(device, stagingMemory, nullptr);
        return false;
    }

    transitionImageLayout(outTex.image, VK_FORMAT_R8G8B8A8_UNORM,
                          VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    copyBufferToImage(stagingBuffer, outTex.image, width, height);
    transitionImageLayout(outTex.image, VK_FORMAT_R8G8B8A8_UNORM,
                          VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);

    vkDestroyBuffer(device, stagingBuffer, nullptr);
    vkFreeMemory(device, stagingMemory, nullptr);

    outTex.view = createImageView(outTex.image, VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_ASPECT_COLOR_BIT);
    if (outTex.view == VK_NULL_HANDLE) {
        destroyTextureResource(outTex);
        return false;
    }

    VkSamplerCreateInfo samplerInfo{};
    samplerInfo.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
    samplerInfo.magFilter = VK_FILTER_LINEAR;
    samplerInfo.minFilter = VK_FILTER_LINEAR;
    samplerInfo.addressModeU = VK_SAMPLER_ADDRESS_MODE_REPEAT;
    samplerInfo.addressModeV = VK_SAMPLER_ADDRESS_MODE_REPEAT;
    samplerInfo.addressModeW = VK_SAMPLER_ADDRESS_MODE_REPEAT;
    samplerInfo.anisotropyEnable = VK_FALSE;
    samplerInfo.maxAnisotropy = 1.0f;
    samplerInfo.borderColor = VK_BORDER_COLOR_INT_OPAQUE_BLACK;
    samplerInfo.unnormalizedCoordinates = VK_FALSE;
    samplerInfo.compareEnable = VK_FALSE;
    samplerInfo.compareOp = VK_COMPARE_OP_ALWAYS;
    samplerInfo.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;

    if (vkCreateSampler(device, &samplerInfo, nullptr, &outTex.sampler) != VK_SUCCESS) {
        LOGE("Failed to create Vulkan texture sampler");
        destroyTextureResource(outTex);
        return false;
    }

    VkDescriptorSetAllocateInfo allocInfo{};
    allocInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
    allocInfo.descriptorPool = descriptorPool;
    allocInfo.descriptorSetCount = 1;
    allocInfo.pSetLayouts = &descriptorSetLayout;

    if (vkAllocateDescriptorSets(device, &allocInfo, &outTex.descriptorSet) != VK_SUCCESS) {
        LOGE("Failed to allocate Vulkan descriptor set for texture");
        destroyTextureResource(outTex);
        return false;
    }

    VkDescriptorBufferInfo bufferInfo{};
    bufferInfo.buffer = uniformBuffer;
    bufferInfo.offset = 0;
    bufferInfo.range = sizeof(FrameUBO);

    VkDescriptorImageInfo imageInfo{};
    imageInfo.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    imageInfo.imageView = outTex.view;
    imageInfo.sampler = outTex.sampler;

    VkWriteDescriptorSet descriptorWrites[2]{};
    descriptorWrites[0].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    descriptorWrites[0].dstSet = outTex.descriptorSet;
    descriptorWrites[0].dstBinding = 0;
    descriptorWrites[0].dstArrayElement = 0;
    descriptorWrites[0].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    descriptorWrites[0].descriptorCount = 1;
    descriptorWrites[0].pBufferInfo = &bufferInfo;

    descriptorWrites[1].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    descriptorWrites[1].dstSet = outTex.descriptorSet;
    descriptorWrites[1].dstBinding = 1;
    descriptorWrites[1].dstArrayElement = 0;
    descriptorWrites[1].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    descriptorWrites[1].descriptorCount = 1;
    descriptorWrites[1].pImageInfo = &imageInfo;

    vkUpdateDescriptorSets(device, 2, descriptorWrites, 0, nullptr);
    return true;
#else
    (void)rgbaPixels; (void)width; (void)height; (void)outTex;
    return false;
#endif
}

void VulkanRenderer::destroyTextureResource(TextureResource& tex) {
#if defined(DROIDGFXSIM_HAS_VULKAN)
    if (device != VK_NULL_HANDLE) {
        if (tex.sampler != VK_NULL_HANDLE) {
            vkDestroySampler(device, tex.sampler, nullptr);
        }
        if (tex.view != VK_NULL_HANDLE) {
            vkDestroyImageView(device, tex.view, nullptr);
        }
        if (tex.image != VK_NULL_HANDLE) {
            vkDestroyImage(device, tex.image, nullptr);
        }
        if (tex.memory != VK_NULL_HANDLE) {
            vkFreeMemory(device, tex.memory, nullptr);
        }
    }
    tex = TextureResource{};
#else
    (void)tex;
#endif
}

void VulkanRenderer::loadTextures(std::map<std::string, Image*>& images) {
#if defined(DROIDGFXSIM_HAS_VULKAN)
    if (device != VK_NULL_HANDLE) {
        vkDeviceWaitIdle(device);
    }

    for (auto it = images.begin(); it != images.end(); ++it) {
        Image* img = it->second;
        if (initialized && device != VK_NULL_HANDLE &&
            textures.find(it->first) == textures.end() &&
            img != nullptr && img->data != nullptr && img->w > 0 && img->h > 0 && img->comp >= 1) {
            const size_t pixelCount = static_cast<size_t>(img->w) * static_cast<size_t>(img->h);
            std::vector<unsigned char> rgba(pixelCount * 4u, 255);
            if (img->comp == 1) {
                for (size_t i = 0; i < pixelCount; ++i) {
                    const unsigned char v = img->data[i];
                    rgba[i * 4 + 0] = v;
                    rgba[i * 4 + 1] = v;
                    rgba[i * 4 + 2] = v;
                    rgba[i * 4 + 3] = 255;
                }
            } else if (img->comp == 2) {
                for (size_t i = 0; i < pixelCount; ++i) {
                    const unsigned char v = img->data[i * 2 + 0];
                    rgba[i * 4 + 0] = v;
                    rgba[i * 4 + 1] = v;
                    rgba[i * 4 + 2] = v;
                    rgba[i * 4 + 3] = img->data[i * 2 + 1];
                }
            } else if (img->comp == 3) {
                for (size_t i = 0; i < pixelCount; ++i) {
                    rgba[i * 4 + 0] = img->data[i * 3 + 0];
                    rgba[i * 4 + 1] = img->data[i * 3 + 1];
                    rgba[i * 4 + 2] = img->data[i * 3 + 2];
                    rgba[i * 4 + 3] = 255;
                }
            } else {
                std::memcpy(rgba.data(), img->data, pixelCount * 4u);
            }

            TextureResource texRes{};
            if (createTextureFromRGBA(rgba.data(), static_cast<uint32_t>(img->w), static_cast<uint32_t>(img->h), texRes)) {
                textures.insert(std::make_pair(it->first, texRes));
            }
        }
        delete img;
        it->second = nullptr;
    }
    images.clear();
#else
    for (auto it = images.begin(); it != images.end(); ++it) {
        delete it->second;
        it->second = nullptr;
    }
    images.clear();
#endif
}

void VulkanRenderer::setOverlay(ImGuiOverlay* overlay) {
    overlay_ = overlay;
}

ImGuiVulkanInitInfo VulkanRenderer::getImGuiInitInfo() const {
    ImGuiVulkanInitInfo info{};
#if defined(DROIDGFXSIM_HAS_VULKAN)
    info.instance = static_cast<void*>(instance);
    info.physical_device = static_cast<void*>(physicalDevice);
    info.device = static_cast<void*>(device);
    info.queue_family = graphicsQueueFamilyIndex;
    info.queue = static_cast<void*>(graphicsQueue);
    info.render_pass = static_cast<void*>(renderPass);
    uint32_t count = static_cast<uint32_t>(swapChainImages.size());
    info.min_image_count = std::max(2u, count);
    info.image_count = std::max(2u, count);
#endif
    return info;
}

void VulkanRenderer::onResize(int width, int height) {
    if (width <= 0 || height <= 0) {
        return;
    }
    framebufferResized = true;
}

void VulkanRenderer::setSkyboxDirectory(const std::string& dir) {
    skyboxDir = dir;
}

void VulkanRenderer::setSkyboxAssetManager(AssetManager* mgr) {
    skyboxAssetManager = mgr;
}

void VulkanRenderer::setVSync(bool enabled) {
    if (vsync_enabled != enabled) {
        vsync_enabled = enabled;
        if (!isHeadless && initialized) {
            framebufferResized = true;
        }
    }
}

void VulkanRenderer::clearMeshCache() {
#if defined(DROIDGFXSIM_HAS_VULKAN)
    if (device != VK_NULL_HANDLE) {
        vkDeviceWaitIdle(device);
        for (auto& pair : meshBuffers) {
            if (pair.second.vertexBuffer != VK_NULL_HANDLE) {
                vkDestroyBuffer(device, pair.second.vertexBuffer, nullptr);
            }
            if (pair.second.vertexBufferMemory != VK_NULL_HANDLE) {
                vkFreeMemory(device, pair.second.vertexBufferMemory, nullptr);
            }
            if (pair.second.indexBuffer != VK_NULL_HANDLE) {
                vkDestroyBuffer(device, pair.second.indexBuffer, nullptr);
            }
            if (pair.second.indexBufferMemory != VK_NULL_HANDLE) {
                vkFreeMemory(device, pair.second.indexBufferMemory, nullptr);
            }
        }
    }
    meshBuffers.clear();
#endif
}

void VulkanRenderer::ensureMeshBuffers(scenegraph::GeometryNode* geomNode) {
#if defined(DROIDGFXSIM_HAS_VULKAN)
    if (!geomNode || geomNode->vertex_data.empty()) return;
    auto it = meshBuffers.find(geomNode);
    if (it != meshBuffers.end()) {
        return;
    }

    MeshBuffer mb{};
    mb.vertexCount = static_cast<uint32_t>(geomNode->vertex_data.size());
    VkDeviceSize vertexBufferSize = sizeof(scenegraph::Vertex) * geomNode->vertex_data.size();

    createBuffer(vertexBufferSize,
                 VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
                 VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                 mb.vertexBuffer,
                 mb.vertexBufferMemory);
    if (mb.vertexBuffer == VK_NULL_HANDLE) {
        return;
    }

    uploadBufferData(mb.vertexBufferMemory, geomNode->vertex_data.data(), vertexBufferSize);

    if (!geomNode->index_data.empty()) {
        mb.indexCount = static_cast<uint32_t>(geomNode->index_data.size());
        VkDeviceSize indexBufferSize = sizeof(uint32_t) * geomNode->index_data.size();

        createBuffer(indexBufferSize,
                     VK_BUFFER_USAGE_INDEX_BUFFER_BIT,
                     VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                     mb.indexBuffer,
                     mb.indexBufferMemory);
        if (mb.indexBuffer == VK_NULL_HANDLE) {
            vkDestroyBuffer(device, mb.vertexBuffer, nullptr);
            if (mb.vertexBufferMemory != VK_NULL_HANDLE) {
                vkFreeMemory(device, mb.vertexBufferMemory, nullptr);
            }
            return;
        }

        uploadBufferData(mb.indexBufferMemory, geomNode->index_data.data(), indexBufferSize);
    }

    meshBuffers[geomNode] = mb;
#else
    (void)geomNode;
#endif
}

bool VulkanRenderer::createInstance() {
#if defined(DROIDGFXSIM_HAS_VULKAN)
    VkApplicationInfo appInfo{};
    appInfo.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
    appInfo.pApplicationName = "droidgfxsim";
    appInfo.applicationVersion = VK_MAKE_VERSION(1, 0, 0);
    appInfo.pEngineName = "droidgfxsim_engine";
    appInfo.engineVersion = VK_MAKE_VERSION(1, 0, 0);
    appInfo.apiVersion = VK_API_VERSION_1_3;

    std::vector<const char*> requiredExtensions;
    if (!isHeadless && window != nullptr) {
#if defined(DESKTOP_APP) && !defined(__ANDROID__)
        uint32_t glfwExtCount = 0;
        const char** glfwExts = glfwGetRequiredInstanceExtensions(&glfwExtCount);
        if (glfwExts && glfwExtCount > 0) {
            for (uint32_t i = 0; i < glfwExtCount; i++) {
                requiredExtensions.push_back(glfwExts[i]);
            }
        } else {
            LOGI("GLFW required instance extensions not available; falling back to headless Vulkan");
            isHeadless = true;
        }
#endif
    }

    uint32_t availableExtCount = 0;
    vkEnumerateInstanceExtensionProperties(nullptr, &availableExtCount, nullptr);
    std::vector<VkExtensionProperties> availableExtensions(availableExtCount);
    vkEnumerateInstanceExtensionProperties(nullptr, &availableExtCount, availableExtensions.data());

    std::vector<const char*> validExtensions;
    for (const char* req : requiredExtensions) {
        bool found = false;
        for (const auto& ext : availableExtensions) {
            if (std::strcmp(req, ext.extensionName) == 0) {
                found = true;
                break;
            }
        }
        if (found) {
            validExtensions.push_back(req);
        } else {
            LOGI("Instance extension %s not supported by loader", req);
        }
    }

    VkInstanceCreateInfo createInfo{};
    createInfo.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
    createInfo.pApplicationInfo = &appInfo;
    createInfo.enabledExtensionCount = static_cast<uint32_t>(validExtensions.size());
    createInfo.ppEnabledExtensionNames = validExtensions.empty() ? nullptr : validExtensions.data();
    createInfo.enabledLayerCount = 0;

    VkResult res = vkCreateInstance(&createInfo, nullptr, &instance);
    if (res != VK_SUCCESS) {
        // Fallback to Vulkan 1.0 apiVersion if 1.3 unsupported by older loader
        appInfo.apiVersion = VK_API_VERSION_1_0;
        res = vkCreateInstance(&createInfo, nullptr, &instance);
    }

    if (res != VK_SUCCESS) {
        LOGE("Failed to create Vulkan instance (VkResult %d)", res);
        return false;
    }

    LOGI("Vulkan instance created successfully (API version 1.3 target)");

    if (!isHeadless && window != nullptr) {
#if defined(DESKTOP_APP) && !defined(__ANDROID__)
        res = glfwCreateWindowSurface(instance, window, nullptr, &surface);
        if (res != VK_SUCCESS) {
            LOGI("Failed to create GLFW window surface (%d); falling back to headless mode", res);
            surface = VK_NULL_HANDLE;
            isHeadless = true;
        } else {
            LOGI("GLFW Vulkan window surface created successfully");
        }
#else
        isHeadless = true;
#endif
    }

    return true;
#else
    return false;
#endif
}

bool VulkanRenderer::pickPhysicalDevice() {
#if defined(DROIDGFXSIM_HAS_VULKAN)
    uint32_t deviceCount = 0;
    vkEnumeratePhysicalDevices(instance, &deviceCount, nullptr);
    if (deviceCount == 0) {
        LOGE("Failed to find GPUs with Vulkan support");
        return false;
    }

    std::vector<VkPhysicalDevice> devices(deviceCount);
    vkEnumeratePhysicalDevices(instance, &deviceCount, devices.data());

    physicalDevice = VK_NULL_HANDLE;
    int bestScore = -1;

    for (const auto& deviceCandidate : devices) {
        VkPhysicalDeviceProperties props;
        VkPhysicalDeviceFeatures features;
        vkGetPhysicalDeviceProperties(deviceCandidate, &props);
        vkGetPhysicalDeviceFeatures(deviceCandidate, &features);

        uint32_t queueFamilyCount = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(deviceCandidate, &queueFamilyCount, nullptr);
        std::vector<VkQueueFamilyProperties> queueFamilies(queueFamilyCount);
        vkGetPhysicalDeviceQueueFamilyProperties(deviceCandidate, &queueFamilyCount, queueFamilies.data());

        int gIndex = -1;
        int pIndex = -1;

        for (uint32_t i = 0; i < queueFamilyCount; i++) {
            if (queueFamilies[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) {
                gIndex = static_cast<int>(i);
            }
            if (!isHeadless && surface != VK_NULL_HANDLE) {
                VkBool32 presentSupport = false;
                vkGetPhysicalDeviceSurfaceSupportKHR(deviceCandidate, i, surface, &presentSupport);
                if (presentSupport) {
                    pIndex = static_cast<int>(i);
                }
            }
        }

        if (gIndex >= 0 && (isHeadless || pIndex >= 0)) {
            int score = 1;
            if (props.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU) score = 4;
            else if (props.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU) score = 3;
            else if (props.deviceType == VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU) score = 2;

            if (score > bestScore) {
                bestScore = score;
                physicalDevice = deviceCandidate;
                graphicsQueueFamilyIndex = static_cast<uint32_t>(gIndex);
                presentQueueFamilyIndex = (pIndex >= 0) ? static_cast<uint32_t>(pIndex) : graphicsQueueFamilyIndex;
                LOGI("Selected Vulkan physical device: %s (Type: %d)", props.deviceName, props.deviceType);
            }
        }
    }

    if (physicalDevice == VK_NULL_HANDLE) {
        if (!isHeadless) {
            LOGI("No device supported surface presentation; switching to headless offscreen rendering");
            isHeadless = true;
            if (surface != VK_NULL_HANDLE) {
                vkDestroySurfaceKHR(instance, surface, nullptr);
                surface = VK_NULL_HANDLE;
            }
            return pickPhysicalDevice();
        }
        LOGE("Failed to find a suitable Vulkan physical device");
        return false;
    }

    return true;
#else
    return false;
#endif
}

bool VulkanRenderer::createLogicalDevice() {
#if defined(DROIDGFXSIM_HAS_VULKAN)
    std::vector<VkDeviceQueueCreateInfo> queueCreateInfos;
    std::set<uint32_t> uniqueQueueFamilies = { graphicsQueueFamilyIndex, presentQueueFamilyIndex };

    float queuePriority = 1.0f;
    for (uint32_t queueFamily : uniqueQueueFamilies) {
        VkDeviceQueueCreateInfo queueCreateInfo{};
        queueCreateInfo.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
        queueCreateInfo.queueFamilyIndex = queueFamily;
        queueCreateInfo.queueCount = 1;
        queueCreateInfo.pQueuePriorities = &queuePriority;
        queueCreateInfos.push_back(queueCreateInfo);
    }

    VkPhysicalDeviceFeatures deviceFeatures{};

    std::vector<const char*> deviceExtensions;
    if (!isHeadless && surface != VK_NULL_HANDLE) {
        deviceExtensions.push_back(VK_KHR_SWAPCHAIN_EXTENSION_NAME);
    }

    VkDeviceCreateInfo createInfo{};
    createInfo.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
    createInfo.queueCreateInfoCount = static_cast<uint32_t>(queueCreateInfos.size());
    createInfo.pQueueCreateInfos = queueCreateInfos.data();
    createInfo.pEnabledFeatures = &deviceFeatures;
    createInfo.enabledExtensionCount = static_cast<uint32_t>(deviceExtensions.size());
    createInfo.ppEnabledExtensionNames = deviceExtensions.empty() ? nullptr : deviceExtensions.data();

    VkResult res = vkCreateDevice(physicalDevice, &createInfo, nullptr, &device);
    if (res != VK_SUCCESS) {
        LOGE("Failed to create Vulkan logical device (VkResult %d)", res);
        return false;
    }

    vkGetDeviceQueue(device, graphicsQueueFamilyIndex, 0, &graphicsQueue);
    if (!isHeadless && surface != VK_NULL_HANDLE) {
        vkGetDeviceQueue(device, presentQueueFamilyIndex, 0, &presentQueue);
    } else {
        presentQueue = graphicsQueue;
    }

    LOGI("Vulkan logical device and queues initialized successfully");
    return true;
#else
    return false;
#endif
}

bool VulkanRenderer::createSwapChain() {
#if defined(DROIDGFXSIM_HAS_VULKAN)
    if (isHeadless || surface == VK_NULL_HANDLE) {
        // Headless offscreen rendering mode setup
        swapChainExtent = { 1200, 800 };
        swapChainImageFormat = VK_FORMAT_R8G8B8A8_UNORM;

        createImage(swapChainExtent.width,
                    swapChainExtent.height,
                    swapChainImageFormat,
                    VK_IMAGE_TILING_OPTIMAL,
                    VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
                    VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
                    offscreenImage,
                    offscreenImageMemory);
        if (offscreenImage == VK_NULL_HANDLE) {
            return false;
        }

        offscreenImageView = createImageView(offscreenImage, swapChainImageFormat, VK_IMAGE_ASPECT_COLOR_BIT);
        if (offscreenImageView == VK_NULL_HANDLE) {
            return false;
        }

        swapChainImages.clear();
        swapChainImages.push_back(offscreenImage);
        swapChainImageViews.clear();
        swapChainImageViews.push_back(offscreenImageView);
        LOGI("Headless Vulkan offscreen framebuffer target created (%ux%u)", swapChainExtent.width, swapChainExtent.height);
        return true;
    }

    // Windowed presentation mode setup
    VkSurfaceCapabilitiesKHR capabilities;
    vkGetPhysicalDeviceSurfaceCapabilitiesKHR(physicalDevice, surface, &capabilities);

    uint32_t formatCount = 0;
    vkGetPhysicalDeviceSurfaceFormatsKHR(physicalDevice, surface, &formatCount, nullptr);
    std::vector<VkSurfaceFormatKHR> formats(formatCount);
    if (formatCount > 0) {
        vkGetPhysicalDeviceSurfaceFormatsKHR(physicalDevice, surface, &formatCount, formats.data());
    }

    VkSurfaceFormatKHR surfaceFormat = formats.empty() ?
        VkSurfaceFormatKHR{ VK_FORMAT_B8G8R8A8_UNORM, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR } : formats[0];
    for (const auto& availableFormat : formats) {
        if ((availableFormat.format == VK_FORMAT_B8G8R8A8_UNORM ||
             availableFormat.format == VK_FORMAT_R8G8B8A8_UNORM) &&
            availableFormat.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) {
            surfaceFormat = availableFormat;
            break;
        }
    }
    swapChainImageFormat = surfaceFormat.format;

    if (capabilities.currentExtent.width != std::numeric_limits<uint32_t>::max() && capabilities.currentExtent.width > 0) {
        swapChainExtent = capabilities.currentExtent;
    } else {
        int width = 1200, height = 800;
#if defined(DESKTOP_APP) && !defined(__ANDROID__)
        if (window) {
            glfwGetFramebufferSize(window, &width, &height);
        }
#endif
        swapChainExtent.width = std::clamp(static_cast<uint32_t>(width), capabilities.minImageExtent.width, capabilities.maxImageExtent.width);
        swapChainExtent.height = std::clamp(static_cast<uint32_t>(height), capabilities.minImageExtent.height, capabilities.maxImageExtent.height);
    }

    uint32_t imageCount = capabilities.minImageCount + 1;
    if (capabilities.maxImageCount > 0 && imageCount > capabilities.maxImageCount) {
        imageCount = capabilities.maxImageCount;
    }

    VkSwapchainCreateInfoKHR createInfo{};
    createInfo.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
    createInfo.surface = surface;
    createInfo.minImageCount = imageCount;
    createInfo.imageFormat = surfaceFormat.format;
    createInfo.imageColorSpace = surfaceFormat.colorSpace;
    createInfo.imageExtent = swapChainExtent;
    createInfo.imageArrayLayers = 1;
    createInfo.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;

    uint32_t queueFamilyIndices[] = { graphicsQueueFamilyIndex, presentQueueFamilyIndex };
    if (graphicsQueueFamilyIndex != presentQueueFamilyIndex) {
        createInfo.imageSharingMode = VK_SHARING_MODE_CONCURRENT;
        createInfo.queueFamilyIndexCount = 2;
        createInfo.pQueueFamilyIndices = queueFamilyIndices;
    } else {
        createInfo.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
    }

    createInfo.preTransform = capabilities.currentTransform;
    createInfo.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    VkPresentModeKHR selectedPresentMode = VK_PRESENT_MODE_FIFO_KHR;
    if (!vsync_enabled) {
        uint32_t presentModeCount = 0;
        vkGetPhysicalDeviceSurfacePresentModesKHR(physicalDevice, surface, &presentModeCount, nullptr);
        if (presentModeCount > 0) {
            std::vector<VkPresentModeKHR> presentModes(presentModeCount);
            vkGetPhysicalDeviceSurfacePresentModesKHR(physicalDevice, surface, &presentModeCount, presentModes.data());
            if (std::find(presentModes.begin(), presentModes.end(), VK_PRESENT_MODE_IMMEDIATE_KHR) != presentModes.end()) {
                selectedPresentMode = VK_PRESENT_MODE_IMMEDIATE_KHR;
            } else if (std::find(presentModes.begin(), presentModes.end(), VK_PRESENT_MODE_MAILBOX_KHR) != presentModes.end()) {
                selectedPresentMode = VK_PRESENT_MODE_MAILBOX_KHR;
            }
        }
    }
    createInfo.presentMode = selectedPresentMode;
    createInfo.clipped = VK_TRUE;

    VkResult res = vkCreateSwapchainKHR(device, &createInfo, nullptr, &swapChain);
    if (res != VK_SUCCESS) {
        LOGE("Failed to create Vulkan swap chain (%d); falling back to headless mode", res);
        isHeadless = true;
        return createSwapChain();
    }

    uint32_t actualImageCount = 0;
    vkGetSwapchainImagesKHR(device, swapChain, &actualImageCount, nullptr);
    swapChainImages.resize(actualImageCount);
    vkGetSwapchainImagesKHR(device, swapChain, &actualImageCount, swapChainImages.data());

    swapChainImageViews.resize(swapChainImages.size());
    for (size_t i = 0; i < swapChainImages.size(); i++) {
        swapChainImageViews[i] = createImageView(swapChainImages[i], swapChainImageFormat, VK_IMAGE_ASPECT_COLOR_BIT);
        if (swapChainImageViews[i] == VK_NULL_HANDLE) {
            LOGE("Failed to create swap chain image view %zu", i);
            return false;
        }
    }

    LOGI("Vulkan swapchain initialized (%zu images, extent: %ux%u)", swapChainImages.size(), swapChainExtent.width, swapChainExtent.height);
    return true;
#else
    return false;
#endif
}

bool VulkanRenderer::createDepthResources() {
#if defined(DROIDGFXSIM_HAS_VULKAN)
    depthFormat = findDepthFormat();
    createImage(swapChainExtent.width,
                swapChainExtent.height,
                depthFormat,
                VK_IMAGE_TILING_OPTIMAL,
                VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT,
                VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
                depthImage,
                depthImageMemory);
    if (depthImage == VK_NULL_HANDLE) {
        LOGE("Failed to create depth image");
        return false;
    }
    depthImageView = createImageView(depthImage, depthFormat, VK_IMAGE_ASPECT_DEPTH_BIT);
    if (depthImageView == VK_NULL_HANDLE) {
        LOGE("Failed to create depth image view");
        return false;
    }
    return true;
#else
    return false;
#endif
}

bool VulkanRenderer::createRenderPass() {
#if defined(DROIDGFXSIM_HAS_VULKAN)
    VkAttachmentDescription colorAttachment{};
    colorAttachment.format = swapChainImageFormat;
    colorAttachment.samples = VK_SAMPLE_COUNT_1_BIT;
    colorAttachment.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    colorAttachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    colorAttachment.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    colorAttachment.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    colorAttachment.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    colorAttachment.finalLayout = (!isHeadless && surface != VK_NULL_HANDLE) ?
        VK_IMAGE_LAYOUT_PRESENT_SRC_KHR : VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;

    VkAttachmentDescription depthAttachment{};
    depthAttachment.format = depthFormat;
    depthAttachment.samples = VK_SAMPLE_COUNT_1_BIT;
    depthAttachment.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    depthAttachment.storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    depthAttachment.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    depthAttachment.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    depthAttachment.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    depthAttachment.finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;

    VkAttachmentReference colorAttachmentRef{};
    colorAttachmentRef.attachment = 0;
    colorAttachmentRef.layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;

    VkAttachmentReference depthAttachmentRef{};
    depthAttachmentRef.attachment = 1;
    depthAttachmentRef.layout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;

    VkSubpassDescription subpass{};
    subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    subpass.colorAttachmentCount = 1;
    subpass.pColorAttachments = &colorAttachmentRef;
    subpass.pDepthStencilAttachment = &depthAttachmentRef;

    VkSubpassDependency dependency{};
    dependency.srcSubpass = VK_SUBPASS_EXTERNAL;
    dependency.dstSubpass = 0;
    dependency.srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT;
    dependency.srcAccessMask = 0;
    dependency.dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT;
    dependency.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;

    VkAttachmentDescription attachments[2] = { colorAttachment, depthAttachment };

    VkRenderPassCreateInfo renderPassInfo{};
    renderPassInfo.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
    renderPassInfo.attachmentCount = 2;
    renderPassInfo.pAttachments = attachments;
    renderPassInfo.subpassCount = 1;
    renderPassInfo.pSubpasses = &subpass;
    renderPassInfo.dependencyCount = 1;
    renderPassInfo.pDependencies = &dependency;

    VkResult res = vkCreateRenderPass(device, &renderPassInfo, nullptr, &renderPass);
    if (res != VK_SUCCESS) {
        LOGE("Failed to create Vulkan render pass (VkResult %d)", res);
        return false;
    }

    LOGI("Vulkan render pass created successfully");
    return true;
#else
    return false;
#endif
}

bool VulkanRenderer::createDescriptorSetLayout() {
#if defined(DROIDGFXSIM_HAS_VULKAN)
    VkDescriptorSetLayoutBinding uboLayoutBinding{};
    uboLayoutBinding.binding = 0;
    uboLayoutBinding.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    uboLayoutBinding.descriptorCount = 1;
    uboLayoutBinding.stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;

    VkDescriptorSetLayoutBinding samplerLayoutBinding{};
    samplerLayoutBinding.binding = 1;
    samplerLayoutBinding.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    samplerLayoutBinding.descriptorCount = 1;
    samplerLayoutBinding.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;

    VkDescriptorSetLayoutBinding bindings[2] = { uboLayoutBinding, samplerLayoutBinding };

    VkDescriptorSetLayoutCreateInfo layoutInfo{};
    layoutInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    layoutInfo.bindingCount = 2;
    layoutInfo.pBindings = bindings;

    VkResult res = vkCreateDescriptorSetLayout(device, &layoutInfo, nullptr, &descriptorSetLayout);
    if (res != VK_SUCCESS) {
        LOGE("Failed to create descriptor set layout (VkResult %d)", res);
        return false;
    }

    // Set 1: the directional shadow map, bound once per frame for the scene pipeline.
    VkDescriptorSetLayoutBinding shadowBinding{};
    shadowBinding.binding = 0;
    shadowBinding.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    shadowBinding.descriptorCount = 1;
    shadowBinding.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;

    VkDescriptorSetLayoutCreateInfo shadowLayoutInfo{};
    shadowLayoutInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    shadowLayoutInfo.bindingCount = 1;
    shadowLayoutInfo.pBindings = &shadowBinding;

    res = vkCreateDescriptorSetLayout(device, &shadowLayoutInfo, nullptr, &shadowSetLayout);
    if (res != VK_SUCCESS) {
        LOGE("Failed to create shadow descriptor set layout (VkResult %d)", res);
        return false;
    }
    return true;
#else
    return false;
#endif
}

bool VulkanRenderer::createGraphicsPipeline() {
#if defined(DROIDGFXSIM_HAS_VULKAN)
    VkShaderModuleCreateInfo vertModuleInfo{};
    vertModuleInfo.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
    vertModuleInfo.codeSize = sizeof(kVertexShaderSpv);
    vertModuleInfo.pCode = kVertexShaderSpv;

    VkShaderModule vertShaderModule = VK_NULL_HANDLE;
    VkResult res = vkCreateShaderModule(device, &vertModuleInfo, nullptr, &vertShaderModule);
    if (res != VK_SUCCESS) {
        LOGE("Failed to create vertex shader module (VkResult %d)", res);
        return false;
    }

    VkShaderModuleCreateInfo fragModuleInfo{};
    fragModuleInfo.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
    fragModuleInfo.codeSize = sizeof(kFragmentShaderSpv);
    fragModuleInfo.pCode = kFragmentShaderSpv;

    VkShaderModule fragShaderModule = VK_NULL_HANDLE;
    res = vkCreateShaderModule(device, &fragModuleInfo, nullptr, &fragShaderModule);
    if (res != VK_SUCCESS) {
        LOGE("Failed to create fragment shader module (VkResult %d)", res);
        vkDestroyShaderModule(device, vertShaderModule, nullptr);
        return false;
    }

    VkPipelineShaderStageCreateInfo vertStageInfo{};
    vertStageInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    vertStageInfo.stage = VK_SHADER_STAGE_VERTEX_BIT;
    vertStageInfo.module = vertShaderModule;
    vertStageInfo.pName = "main";

    VkPipelineShaderStageCreateInfo fragStageInfo{};
    fragStageInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    fragStageInfo.stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    fragStageInfo.module = fragShaderModule;
    fragStageInfo.pName = "main";

    VkPipelineShaderStageCreateInfo shaderStages[] = { vertStageInfo, fragStageInfo };

    VkVertexInputBindingDescription bindingDescription{};
    bindingDescription.binding = 0;
    bindingDescription.stride = sizeof(scenegraph::Vertex);
    bindingDescription.inputRate = VK_VERTEX_INPUT_RATE_VERTEX;

    VkVertexInputAttributeDescription attributeDescriptions[3]{};
    attributeDescriptions[0].binding = 0;
    attributeDescriptions[0].location = 0;
    attributeDescriptions[0].format = VK_FORMAT_R32G32B32_SFLOAT;
    attributeDescriptions[0].offset = static_cast<uint32_t>(offsetof(scenegraph::Vertex, position));

    attributeDescriptions[1].binding = 0;
    attributeDescriptions[1].location = 1;
    attributeDescriptions[1].format = VK_FORMAT_R32G32B32_SFLOAT;
    attributeDescriptions[1].offset = static_cast<uint32_t>(offsetof(scenegraph::Vertex, normal));

    attributeDescriptions[2].binding = 0;
    attributeDescriptions[2].location = 2;
    attributeDescriptions[2].format = VK_FORMAT_R32G32_SFLOAT;
    attributeDescriptions[2].offset = static_cast<uint32_t>(offsetof(scenegraph::Vertex, texcoord));

    VkPipelineVertexInputStateCreateInfo vertexInputInfo{};
    vertexInputInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
    vertexInputInfo.vertexBindingDescriptionCount = 1;
    vertexInputInfo.pVertexBindingDescriptions = &bindingDescription;
    vertexInputInfo.vertexAttributeDescriptionCount = 3;
    vertexInputInfo.pVertexAttributeDescriptions = attributeDescriptions;

    VkPipelineInputAssemblyStateCreateInfo inputAssembly{};
    inputAssembly.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
    inputAssembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    inputAssembly.primitiveRestartEnable = VK_FALSE;

    std::vector<VkDynamicState> dynamicStates = {
        VK_DYNAMIC_STATE_VIEWPORT,
        VK_DYNAMIC_STATE_SCISSOR
    };

    VkPipelineDynamicStateCreateInfo dynamicStateInfo{};
    dynamicStateInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
    dynamicStateInfo.dynamicStateCount = static_cast<uint32_t>(dynamicStates.size());
    dynamicStateInfo.pDynamicStates = dynamicStates.data();

    VkPipelineViewportStateCreateInfo viewportState{};
    viewportState.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
    viewportState.viewportCount = 1;
    viewportState.scissorCount = 1;

    VkPipelineRasterizationStateCreateInfo rasterizer{};
    rasterizer.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
    rasterizer.depthClampEnable = VK_FALSE;
    rasterizer.rasterizerDiscardEnable = VK_FALSE;
    rasterizer.polygonMode = VK_POLYGON_MODE_FILL;
    rasterizer.lineWidth = 1.0f;
    rasterizer.cullMode = VK_CULL_MODE_BACK_BIT;
    rasterizer.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    rasterizer.depthBiasEnable = VK_FALSE;

    VkPipelineMultisampleStateCreateInfo multisampling{};
    multisampling.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
    multisampling.sampleShadingEnable = VK_FALSE;
    multisampling.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

    VkPipelineDepthStencilStateCreateInfo depthStencil{};
    depthStencil.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
    depthStencil.depthTestEnable = VK_TRUE;
    depthStencil.depthWriteEnable = VK_TRUE;
    depthStencil.depthCompareOp = VK_COMPARE_OP_LESS;
    depthStencil.depthBoundsTestEnable = VK_FALSE;
    depthStencil.stencilTestEnable = VK_FALSE;

    VkPipelineColorBlendAttachmentState colorBlendAttachment{};
    colorBlendAttachment.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                                          VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
    colorBlendAttachment.blendEnable = VK_FALSE;

    VkPipelineColorBlendStateCreateInfo colorBlending{};
    colorBlending.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
    colorBlending.logicOpEnable = VK_FALSE;
    colorBlending.attachmentCount = 1;
    colorBlending.pAttachments = &colorBlendAttachment;

    VkPushConstantRange pushConstantRange{};
    pushConstantRange.stageFlags = VK_SHADER_STAGE_VERTEX_BIT;
    pushConstantRange.offset = 0;
    pushConstantRange.size = sizeof(PushConstantBlock);

    VkPipelineLayoutCreateInfo pipelineLayoutInfo{};
    pipelineLayoutInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    const VkDescriptorSetLayout setLayouts[2] = { descriptorSetLayout, shadowSetLayout };
    pipelineLayoutInfo.setLayoutCount = 2;
    pipelineLayoutInfo.pSetLayouts = setLayouts;
    pipelineLayoutInfo.pushConstantRangeCount = 1;
    pipelineLayoutInfo.pPushConstantRanges = &pushConstantRange;

    res = vkCreatePipelineLayout(device, &pipelineLayoutInfo, nullptr, &pipelineLayout);
    if (res != VK_SUCCESS) {
        LOGE("Failed to create pipeline layout (VkResult %d)", res);
        vkDestroyShaderModule(device, vertShaderModule, nullptr);
        vkDestroyShaderModule(device, fragShaderModule, nullptr);
        return false;
    }

    VkGraphicsPipelineCreateInfo pipelineInfo{};
    pipelineInfo.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
    pipelineInfo.stageCount = 2;
    pipelineInfo.pStages = shaderStages;
    pipelineInfo.pVertexInputState = &vertexInputInfo;
    pipelineInfo.pInputAssemblyState = &inputAssembly;
    pipelineInfo.pViewportState = &viewportState;
    pipelineInfo.pRasterizationState = &rasterizer;
    pipelineInfo.pMultisampleState = &multisampling;
    pipelineInfo.pDepthStencilState = &depthStencil;
    pipelineInfo.pColorBlendState = &colorBlending;
    pipelineInfo.pDynamicState = &dynamicStateInfo;
    pipelineInfo.layout = pipelineLayout;
    pipelineInfo.renderPass = renderPass;
    pipelineInfo.subpass = 0;

    // Two variants of the scene pipeline: shadows compiled in (specialization constant 0 = true)
    // and compiled out (false), used while the Shadows toggle is off.
    VkBool32 shadowsCompiledIn = VK_TRUE;
    VkSpecializationMapEntry specEntry{};
    specEntry.constantID = 0;
    specEntry.offset = 0;
    specEntry.size = sizeof(VkBool32);
    VkSpecializationInfo specInfo{};
    specInfo.mapEntryCount = 1;
    specInfo.pMapEntries = &specEntry;
    specInfo.dataSize = sizeof(VkBool32);
    specInfo.pData = &shadowsCompiledIn;
    shaderStages[1].pSpecializationInfo = &specInfo;

    res = vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &pipelineInfo, nullptr, &graphicsPipeline);
    if (res == VK_SUCCESS) {
        shadowsCompiledIn = VK_FALSE;
        res = vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &pipelineInfo, nullptr, &graphicsPipelineNoShadows);
    }

    vkDestroyShaderModule(device, vertShaderModule, nullptr);
    vkDestroyShaderModule(device, fragShaderModule, nullptr);

    if (res != VK_SUCCESS) {
        LOGE("Failed to create graphics pipeline (VkResult %d)", res);
        return false;
    }

    LOGI("Vulkan graphics pipeline created successfully");
    return true;
#else
    return false;
#endif
}

bool VulkanRenderer::createSkyboxPipeline() {
#if defined(DROIDGFXSIM_HAS_VULKAN)
    if (device == VK_NULL_HANDLE || renderPass == VK_NULL_HANDLE) {
        return false;
    }

    VkDescriptorSetLayoutBinding binding{};
    binding.binding = 0;
    binding.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    binding.descriptorCount = 1;
    binding.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;

    VkDescriptorSetLayoutCreateInfo setInfo{};
    setInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    setInfo.bindingCount = 1;
    setInfo.pBindings = &binding;
    VkResult res = vkCreateDescriptorSetLayout(device, &setInfo, nullptr, &skyboxSetLayout);
    if (res != VK_SUCCESS) {
        LOGE("Failed to create skybox descriptor set layout (VkResult %d)", res);
        skyboxSetLayout = VK_NULL_HANDLE;
        return false;
    }

    VkPushConstantRange pushRange{};
    pushRange.stageFlags = VK_SHADER_STAGE_VERTEX_BIT;
    pushRange.offset = 0;
    pushRange.size = static_cast<uint32_t>(sizeof(glm::mat4));

    VkPipelineLayoutCreateInfo layoutInfo{};
    layoutInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    layoutInfo.setLayoutCount = 1;
    layoutInfo.pSetLayouts = &skyboxSetLayout;
    layoutInfo.pushConstantRangeCount = 1;
    layoutInfo.pPushConstantRanges = &pushRange;
    res = vkCreatePipelineLayout(device, &layoutInfo, nullptr, &skyboxPipelineLayout);
    if (res != VK_SUCCESS) {
        LOGE("Failed to create skybox pipeline layout (VkResult %d)", res);
        skyboxPipelineLayout = VK_NULL_HANDLE;
        return false;
    }

    VkShaderModuleCreateInfo vertModuleInfo{};
    vertModuleInfo.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
    vertModuleInfo.codeSize = sizeof(kSkyboxVertexShaderSpv);
    vertModuleInfo.pCode = kSkyboxVertexShaderSpv;
    VkShaderModule vertModule = VK_NULL_HANDLE;
    res = vkCreateShaderModule(device, &vertModuleInfo, nullptr, &vertModule);
    if (res != VK_SUCCESS) {
        LOGE("Failed to create skybox vertex shader module (VkResult %d)", res);
        return false;
    }

    VkShaderModuleCreateInfo fragModuleInfo{};
    fragModuleInfo.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
    fragModuleInfo.codeSize = sizeof(kSkyboxFragmentShaderSpv);
    fragModuleInfo.pCode = kSkyboxFragmentShaderSpv;
    VkShaderModule fragModule = VK_NULL_HANDLE;
    res = vkCreateShaderModule(device, &fragModuleInfo, nullptr, &fragModule);
    if (res != VK_SUCCESS) {
        LOGE("Failed to create skybox fragment shader module (VkResult %d)", res);
        vkDestroyShaderModule(device, vertModule, nullptr);
        return false;
    }

    VkPipelineShaderStageCreateInfo stages[2]{};
    stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    stages[0].module = vertModule;
    stages[0].pName = "main";
    stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    stages[1].module = fragModule;
    stages[1].pName = "main";

    VkPipelineVertexInputStateCreateInfo vertexInput{};
    vertexInput.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;

    VkPipelineInputAssemblyStateCreateInfo inputAssembly{};
    inputAssembly.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
    inputAssembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;

    const VkDynamicState dynamicStates[] = {
        VK_DYNAMIC_STATE_VIEWPORT,
        VK_DYNAMIC_STATE_SCISSOR
    };
    VkPipelineDynamicStateCreateInfo dynamicState{};
    dynamicState.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
    dynamicState.dynamicStateCount = 2;
    dynamicState.pDynamicStates = dynamicStates;

    VkPipelineViewportStateCreateInfo viewportState{};
    viewportState.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
    viewportState.viewportCount = 1;
    viewportState.scissorCount = 1;

    VkPipelineRasterizationStateCreateInfo rasterizer{};
    rasterizer.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
    rasterizer.polygonMode = VK_POLYGON_MODE_FILL;
    rasterizer.cullMode = VK_CULL_MODE_NONE;
    rasterizer.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    rasterizer.lineWidth = 1.0f;

    VkPipelineMultisampleStateCreateInfo multisampling{};
    multisampling.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
    multisampling.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

    // Same test as GL3 drawSkybox: LEQUAL against a depth just inside the far plane, no depth writes.
    VkPipelineDepthStencilStateCreateInfo depthStencil{};
    depthStencil.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
    depthStencil.depthTestEnable = VK_TRUE;
    depthStencil.depthWriteEnable = VK_FALSE;
    depthStencil.depthCompareOp = VK_COMPARE_OP_LESS_OR_EQUAL;

    VkPipelineColorBlendAttachmentState colorBlendAttachment{};
    colorBlendAttachment.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                                          VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;

    VkPipelineColorBlendStateCreateInfo colorBlending{};
    colorBlending.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
    colorBlending.attachmentCount = 1;
    colorBlending.pAttachments = &colorBlendAttachment;

    VkGraphicsPipelineCreateInfo pipelineInfo{};
    pipelineInfo.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
    pipelineInfo.stageCount = 2;
    pipelineInfo.pStages = stages;
    pipelineInfo.pVertexInputState = &vertexInput;
    pipelineInfo.pInputAssemblyState = &inputAssembly;
    pipelineInfo.pViewportState = &viewportState;
    pipelineInfo.pRasterizationState = &rasterizer;
    pipelineInfo.pMultisampleState = &multisampling;
    pipelineInfo.pDepthStencilState = &depthStencil;
    pipelineInfo.pColorBlendState = &colorBlending;
    pipelineInfo.pDynamicState = &dynamicState;
    pipelineInfo.layout = skyboxPipelineLayout;
    pipelineInfo.renderPass = renderPass;
    pipelineInfo.subpass = 0;

    res = vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &pipelineInfo, nullptr, &skyboxPipeline);
    vkDestroyShaderModule(device, vertModule, nullptr);
    vkDestroyShaderModule(device, fragModule, nullptr);
    if (res != VK_SUCCESS) {
        LOGE("Failed to create skybox pipeline (VkResult %d)", res);
        skyboxPipeline = VK_NULL_HANDLE;
        return false;
    }

    LOGI("Vulkan skybox pipeline created");
    return true;
#else
    return false;
#endif
}

bool VulkanRenderer::createFramebuffers() {
#if defined(DROIDGFXSIM_HAS_VULKAN)
    swapChainFramebuffers.resize(swapChainImageViews.size());

    for (size_t i = 0; i < swapChainImageViews.size(); i++) {
        VkImageView attachments[2] = {
            swapChainImageViews[i],
            depthImageView
        };

        VkFramebufferCreateInfo framebufferInfo{};
        framebufferInfo.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
        framebufferInfo.renderPass = renderPass;
        framebufferInfo.attachmentCount = 2;
        framebufferInfo.pAttachments = attachments;
        framebufferInfo.width = swapChainExtent.width;
        framebufferInfo.height = swapChainExtent.height;
        framebufferInfo.layers = 1;

        VkResult res = vkCreateFramebuffer(device, &framebufferInfo, nullptr, &swapChainFramebuffers[i]);
        if (res != VK_SUCCESS) {
            LOGE("Failed to create framebuffer %zu (VkResult %d)", i, res);
            return false;
        }
    }

    LOGI("Created %zu Vulkan framebuffers", swapChainFramebuffers.size());
    return true;
#else
    return false;
#endif
}

bool VulkanRenderer::createCommandPool() {
#if defined(DROIDGFXSIM_HAS_VULKAN)
    VkCommandPoolCreateInfo poolInfo{};
    poolInfo.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
    poolInfo.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    poolInfo.queueFamilyIndex = graphicsQueueFamilyIndex;

    VkResult res = vkCreateCommandPool(device, &poolInfo, nullptr, &commandPool);
    if (res != VK_SUCCESS) {
        LOGE("Failed to create Vulkan command pool (VkResult %d)", res);
        return false;
    }

    LOGI("Vulkan command pool created successfully");
    return true;
#else
    return false;
#endif
}

bool VulkanRenderer::createUniformBuffer() {
#if defined(DROIDGFXSIM_HAS_VULKAN)
    createBuffer(sizeof(FrameUBO),
                 VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
                 VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                 uniformBuffer,
                 uniformBufferMemory);
    if (uniformBuffer == VK_NULL_HANDLE || uniformBufferMemory == VK_NULL_HANDLE) {
        return false;
    }

    VkResult res = vkMapMemory(device, uniformBufferMemory, 0, sizeof(FrameUBO), 0, &uniformBufferMapped);
    if (res != VK_SUCCESS || uniformBufferMapped == nullptr) {
        LOGE("Failed to persistently map uniform buffer memory (VkResult %d)", res);
        return false;
    }

    FrameUBO initialUbo{};
    initialUbo.proj = glm::mat4(1.0f);
    initialUbo.view = glm::mat4(1.0f);
    initialUbo.lightPos = glm::vec4(kLightWorld, 1.0f);
    initialUbo.lightSpace = glm::mat4(1.0f);
    initialUbo.lightDirWorld = glm::vec4(glm::normalize(kLightWorld), 0.0f);
    initialUbo.shadowParams = glm::vec4(0.0f);
    std::memcpy(uniformBufferMapped, &initialUbo, sizeof(FrameUBO));
    return true;
#else
    return false;
#endif
}

bool VulkanRenderer::createDescriptorPool() {
#if defined(DROIDGFXSIM_HAS_VULKAN)
    VkDescriptorPoolSize poolSizes[2]{};
    poolSizes[0].type = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    poolSizes[0].descriptorCount = 128;
    poolSizes[1].type = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    poolSizes[1].descriptorCount = 128;

    VkDescriptorPoolCreateInfo poolInfo{};
    poolInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    poolInfo.poolSizeCount = 2;
    poolInfo.pPoolSizes = poolSizes;
    poolInfo.maxSets = 128;

    VkResult res = vkCreateDescriptorPool(device, &poolInfo, nullptr, &descriptorPool);
    if (res != VK_SUCCESS) {
        LOGE("Failed to create Vulkan descriptor pool (VkResult %d)", res);
        return false;
    }
    return true;
#else
    return false;
#endif
}

bool VulkanRenderer::createDefaultTexture() {
#if defined(DROIDGFXSIM_HAS_VULKAN)
    const unsigned char whitePixel[4] = { 255, 255, 255, 255 };
    return createTextureFromRGBA(whitePixel, 1, 1, defaultTexture);
#else
    return false;
#endif
}

bool VulkanRenderer::createCommandBuffers() {
#if defined(DROIDGFXSIM_HAS_VULKAN)
    commandBuffers.resize(swapChainFramebuffers.size());

    VkCommandBufferAllocateInfo allocInfo{};
    allocInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    allocInfo.commandPool = commandPool;
    allocInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    allocInfo.commandBufferCount = static_cast<uint32_t>(commandBuffers.size());

    VkResult res = vkAllocateCommandBuffers(device, &allocInfo, commandBuffers.data());
    if (res != VK_SUCCESS) {
        LOGE("Failed to allocate command buffers (VkResult %d)", res);
        return false;
    }

    LOGI("Allocated %zu Vulkan command buffers", commandBuffers.size());
    return true;
#else
    return false;
#endif
}

bool VulkanRenderer::createSyncObjects() {
#if defined(DROIDGFXSIM_HAS_VULKAN)
    VkSemaphoreCreateInfo semaphoreInfo{};
    semaphoreInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;

    VkFenceCreateInfo fenceInfo{};
    fenceInfo.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
    fenceInfo.flags = VK_FENCE_CREATE_SIGNALED_BIT;

    VkResult r1 = vkCreateSemaphore(device, &semaphoreInfo, nullptr, &imageAvailableSemaphore);
    VkResult r2 = vkCreateSemaphore(device, &semaphoreInfo, nullptr, &renderFinishedSemaphore);
    VkResult r3 = vkCreateFence(device, &fenceInfo, nullptr, &inFlightFence);

    if (r1 != VK_SUCCESS || r2 != VK_SUCCESS || r3 != VK_SUCCESS) {
        LOGE("Failed to create Vulkan sync objects (%d, %d, %d)", r1, r2, r3);
        return false;
    }

    LOGI("Vulkan synchronization objects created successfully");
    return true;
#else
    return false;
#endif
}

void VulkanRenderer::cleanupSwapChain() {
#if defined(DROIDGFXSIM_HAS_VULKAN)
    if (device == VK_NULL_HANDLE) return;

    if (commandPool != VK_NULL_HANDLE && !commandBuffers.empty()) {
        vkFreeCommandBuffers(device, commandPool, static_cast<uint32_t>(commandBuffers.size()), commandBuffers.data());
        commandBuffers.clear();
    }

    for (auto fb : swapChainFramebuffers) {
        if (fb != VK_NULL_HANDLE) {
            vkDestroyFramebuffer(device, fb, nullptr);
        }
    }
    swapChainFramebuffers.clear();

    if (depthImageView != VK_NULL_HANDLE) {
        vkDestroyImageView(device, depthImageView, nullptr);
        depthImageView = VK_NULL_HANDLE;
    }
    if (depthImage != VK_NULL_HANDLE) {
        vkDestroyImage(device, depthImage, nullptr);
        depthImage = VK_NULL_HANDLE;
    }
    if (depthImageMemory != VK_NULL_HANDLE) {
        vkFreeMemory(device, depthImageMemory, nullptr);
        depthImageMemory = VK_NULL_HANDLE;
    }

    for (auto iv : swapChainImageViews) {
        if (iv != VK_NULL_HANDLE && iv != offscreenImageView) {
            vkDestroyImageView(device, iv, nullptr);
        }
    }
    swapChainImageViews.clear();

    if (swapChain != VK_NULL_HANDLE) {
        vkDestroySwapchainKHR(device, swapChain, nullptr);
        swapChain = VK_NULL_HANDLE;
    }
    swapChainImages.clear();
#endif
}

bool VulkanRenderer::recreateSwapChain() {
#if defined(DROIDGFXSIM_HAS_VULKAN)
    if (isHeadless || device == VK_NULL_HANDLE || surface == VK_NULL_HANDLE) {
        return false;
    }

    int width = 0;
    int height = 0;
#if defined(DESKTOP_APP) && !defined(__ANDROID__)
    if (window) {
        glfwGetFramebufferSize(window, &width, &height);
    }
#endif
    if (width == 0 || height == 0) {
        framebufferResized = true;
        return false;
    }

    vkDeviceWaitIdle(device);
    cleanupSwapChain();

    if (!createSwapChain() || !createDepthResources() || !createFramebuffers() || !createCommandBuffers()) {
        LOGE("Failed to recreate Vulkan swap chain");
        return false;
    }

    if (overlay_) {
        overlay_->setVulkanMinImageCount(static_cast<uint32_t>(std::max<size_t>(2, swapChainImages.size())));
    }
    framebufferResized = false;
    return true;
#else
    return false;
#endif
}

bool VulkanRenderer::init(GLFWwindow* win) {
#if defined(DROIDGFXSIM_HAS_VULKAN)
    cleanup();
    this->window = win;
    this->isHeadless = (win == nullptr);
    this->framebufferResized = false;

    LOGI("Initializing Vulkan 1.3 IRenderer backend (%s mode)...", isHeadless ? "Headless Offscreen" : "Windowed");

    if (!createInstance()) {
        LOGE("Vulkan initialization failed at createInstance");
        cleanup();
        return false;
    }
    if (!pickPhysicalDevice()) {
        LOGE("Vulkan initialization failed at pickPhysicalDevice");
        cleanup();
        return false;
    }
    if (!createLogicalDevice()) {
        LOGE("Vulkan initialization failed at createLogicalDevice");
        cleanup();
        return false;
    }
    if (!createSwapChain()) {
        LOGE("Vulkan initialization failed at createSwapChain");
        cleanup();
        return false;
    }
    if (!createDepthResources()) {
        LOGE("Vulkan initialization failed at createDepthResources");
        cleanup();
        return false;
    }
    if (!createRenderPass()) {
        LOGE("Vulkan initialization failed at createRenderPass");
        cleanup();
        return false;
    }
    if (!createDescriptorSetLayout()) {
        LOGE("Vulkan initialization failed at createDescriptorSetLayout");
        cleanup();
        return false;
    }
    if (!createGraphicsPipeline()) {
        LOGE("Vulkan initialization failed at createGraphicsPipeline");
        cleanup();
        return false;
    }
    if (!createSkyboxPipeline()) {
        // Shadows and the scene pass still run; missing faces keep the fog clear colour.
        LOGI("Vulkan skybox unavailable; background stays the clear colour");
    }
    if (!createFramebuffers()) {
        LOGE("Vulkan initialization failed at createFramebuffers");
        cleanup();
        return false;
    }
    if (!createCommandPool()) {
        LOGE("Vulkan initialization failed at createCommandPool");
        cleanup();
        return false;
    }
    if (!createUniformBuffer()) {
        LOGE("Vulkan initialization failed at createUniformBuffer");
        cleanup();
        return false;
    }
    if (!createDescriptorPool()) {
        LOGE("Vulkan initialization failed at createDescriptorPool");
        cleanup();
        return false;
    }
    if (!createDefaultTexture()) {
        LOGE("Vulkan initialization failed at createDefaultTexture");
        cleanup();
        return false;
    }
    if (!createShadowResources()) {
        LOGE("Vulkan initialization failed at createShadowResources");
        cleanup();
        return false;
    }
    if (!createCommandBuffers()) {
        LOGE("Vulkan initialization failed at createCommandBuffers");
        cleanup();
        return false;
    }
    if (!createSyncObjects()) {
        LOGE("Vulkan initialization failed at createSyncObjects");
        cleanup();
        return false;
    }

    initialized = true;
    LOGI("Vulkan 1.3 IRenderer successfully initialized and ready for draw passes");
    return true;
#else
    (void)win;
    LOGE("Cannot initialize VulkanRenderer: Vulkan is disabled or headers are missing");
    return false;
#endif
}

void VulkanRenderer::cleanup() {
#if defined(DROIDGFXSIM_HAS_VULKAN)
    if (device != VK_NULL_HANDLE) {
        vkDeviceWaitIdle(device);

        clearMeshCache();

        for (auto& pair : textures) {
            destroyTextureResource(pair.second);
        }
        textures.clear();
        destroySkyboxTexture();
        destroyShadowResources();
        destroyTextureResource(defaultTexture);

        if (uniformBufferMapped != nullptr && uniformBufferMemory != VK_NULL_HANDLE) {
            vkUnmapMemory(device, uniformBufferMemory);
            uniformBufferMapped = nullptr;
        }
        if (uniformBuffer != VK_NULL_HANDLE) {
            vkDestroyBuffer(device, uniformBuffer, nullptr);
            uniformBuffer = VK_NULL_HANDLE;
        }
        if (uniformBufferMemory != VK_NULL_HANDLE) {
            vkFreeMemory(device, uniformBufferMemory, nullptr);
            uniformBufferMemory = VK_NULL_HANDLE;
        }

        if (descriptorPool != VK_NULL_HANDLE) {
            vkDestroyDescriptorPool(device, descriptorPool, nullptr);
            descriptorPool = VK_NULL_HANDLE;
            skyboxDescriptorSet = VK_NULL_HANDLE;
        }

        if (imageAvailableSemaphore != VK_NULL_HANDLE) {
            vkDestroySemaphore(device, imageAvailableSemaphore, nullptr);
            imageAvailableSemaphore = VK_NULL_HANDLE;
        }
        if (renderFinishedSemaphore != VK_NULL_HANDLE) {
            vkDestroySemaphore(device, renderFinishedSemaphore, nullptr);
            renderFinishedSemaphore = VK_NULL_HANDLE;
        }
        if (inFlightFence != VK_NULL_HANDLE) {
            vkDestroyFence(device, inFlightFence, nullptr);
            inFlightFence = VK_NULL_HANDLE;
        }

        cleanupSwapChain();

        if (commandPool != VK_NULL_HANDLE) {
            vkDestroyCommandPool(device, commandPool, nullptr);
            commandPool = VK_NULL_HANDLE;
        }

        if (graphicsPipeline != VK_NULL_HANDLE) {
            vkDestroyPipeline(device, graphicsPipeline, nullptr);
            graphicsPipeline = VK_NULL_HANDLE;
        }
        if (graphicsPipelineNoShadows != VK_NULL_HANDLE) {
            vkDestroyPipeline(device, graphicsPipelineNoShadows, nullptr);
            graphicsPipelineNoShadows = VK_NULL_HANDLE;
        }
        if (skyboxPipeline != VK_NULL_HANDLE) {
            vkDestroyPipeline(device, skyboxPipeline, nullptr);
            skyboxPipeline = VK_NULL_HANDLE;
        }
        if (pipelineLayout != VK_NULL_HANDLE) {
            vkDestroyPipelineLayout(device, pipelineLayout, nullptr);
            pipelineLayout = VK_NULL_HANDLE;
        }
        if (skyboxPipelineLayout != VK_NULL_HANDLE) {
            vkDestroyPipelineLayout(device, skyboxPipelineLayout, nullptr);
            skyboxPipelineLayout = VK_NULL_HANDLE;
        }
        if (descriptorSetLayout != VK_NULL_HANDLE) {
            vkDestroyDescriptorSetLayout(device, descriptorSetLayout, nullptr);
            descriptorSetLayout = VK_NULL_HANDLE;
        }
        if (shadowSetLayout != VK_NULL_HANDLE) {
            vkDestroyDescriptorSetLayout(device, shadowSetLayout, nullptr);
            shadowSetLayout = VK_NULL_HANDLE;
        }
        if (skyboxSetLayout != VK_NULL_HANDLE) {
            vkDestroyDescriptorSetLayout(device, skyboxSetLayout, nullptr);
            skyboxSetLayout = VK_NULL_HANDLE;
        }
        if (renderPass != VK_NULL_HANDLE) {
            vkDestroyRenderPass(device, renderPass, nullptr);
            renderPass = VK_NULL_HANDLE;
        }

        if (offscreenImageView != VK_NULL_HANDLE) {
            vkDestroyImageView(device, offscreenImageView, nullptr);
            offscreenImageView = VK_NULL_HANDLE;
        }
        if (offscreenImage != VK_NULL_HANDLE) {
            vkDestroyImage(device, offscreenImage, nullptr);
            offscreenImage = VK_NULL_HANDLE;
        }
        if (offscreenImageMemory != VK_NULL_HANDLE) {
            vkFreeMemory(device, offscreenImageMemory, nullptr);
            offscreenImageMemory = VK_NULL_HANDLE;
        }

        vkDestroyDevice(device, nullptr);
        device = VK_NULL_HANDLE;
    }

    if (instance != VK_NULL_HANDLE) {
        if (surface != VK_NULL_HANDLE) {
            vkDestroySurfaceKHR(instance, surface, nullptr);
            surface = VK_NULL_HANDLE;
        }
        vkDestroyInstance(instance, nullptr);
        instance = VK_NULL_HANDLE;
    }

    swapChainImages.clear();
    physicalDevice = VK_NULL_HANDLE;
    graphicsQueue = VK_NULL_HANDLE;
    presentQueue = VK_NULL_HANDLE;
    window = nullptr;
    overlay_ = nullptr;
    framebufferResized = false;
    initialized = false;
    hasFrustum = false;
    renderStats = {};
#endif
}

bool VulkanRenderer::createShadowResources() {
#if defined(DROIDGFXSIM_HAS_VULKAN)
    // Descriptor set 1 always exists so the scene pipeline has something valid bound; it points at
    // the default white texture until (and unless) the shadow map is created.
    VkDescriptorPoolSize poolSize{};
    poolSize.type = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    poolSize.descriptorCount = 1;
    VkDescriptorPoolCreateInfo poolInfo{};
    poolInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    poolInfo.poolSizeCount = 1;
    poolInfo.pPoolSizes = &poolSize;
    poolInfo.maxSets = 1;
    if (vkCreateDescriptorPool(device, &poolInfo, nullptr, &shadowDescriptorPool) != VK_SUCCESS) {
        LOGE("Failed to create shadow descriptor pool");
        return false;
    }
    VkDescriptorSetAllocateInfo allocInfo{};
    allocInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
    allocInfo.descriptorPool = shadowDescriptorPool;
    allocInfo.descriptorSetCount = 1;
    allocInfo.pSetLayouts = &shadowSetLayout;
    if (vkAllocateDescriptorSets(device, &allocInfo, &shadowDescriptorSet) != VK_SUCCESS) {
        LOGE("Failed to allocate shadow descriptor set");
        return false;
    }
    auto writeShadowDescriptor = [this](VkImageView view, VkSampler sampler) {
        VkDescriptorImageInfo imageInfo{};
        imageInfo.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        imageInfo.imageView = view;
        imageInfo.sampler = sampler;
        VkWriteDescriptorSet write{};
        write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        write.dstSet = shadowDescriptorSet;
        write.dstBinding = 0;
        write.descriptorCount = 1;
        write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        write.pImageInfo = &imageInfo;
        vkUpdateDescriptorSets(device, 1, &write, 0, nullptr);
    };
    writeShadowDescriptor(defaultTexture.view, defaultTexture.sampler);

    // From here on a failure only disables shadows; the renderer keeps working without them.
    auto disableShadows = [this](const char* why) {
        LOGE("Vulkan shadows unavailable (%s); rendering without shadows", why);
        destroyShadowMapResources();
        return true;
    };

    // 1. Depth image that is both a depth attachment and sampled in the scene pass.
    shadowFormat = VK_FORMAT_UNDEFINED;
    const VkFormat candidates[] = { VK_FORMAT_D32_SFLOAT, VK_FORMAT_D16_UNORM };
    for (VkFormat candidate : candidates) {
        VkFormatProperties props{};
        vkGetPhysicalDeviceFormatProperties(physicalDevice, candidate, &props);
        const VkFormatFeatureFlags need = VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT;
        if ((props.optimalTilingFeatures & need) == need) {
            shadowFormat = candidate;
            break;
        }
    }
    if (shadowFormat == VK_FORMAT_UNDEFINED) return disableShadows("no sampled depth format");

    createImage(kShadowMapSize, kShadowMapSize, shadowFormat, VK_IMAGE_TILING_OPTIMAL,
                VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, shadowImage, shadowImageMemory);
    if (shadowImage == VK_NULL_HANDLE) return disableShadows("depth image");
    shadowImageView = createImageView(shadowImage, shadowFormat, VK_IMAGE_ASPECT_DEPTH_BIT);
    if (shadowImageView == VK_NULL_HANDLE) return disableShadows("depth image view");

    // Nearest filtering + manual 16-tap PCF in the shader, as in the GL3 path. Outside the map
    // reads as depth 1.0 (unshadowed).
    VkSamplerCreateInfo samplerInfo{};
    samplerInfo.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
    samplerInfo.magFilter = VK_FILTER_NEAREST;
    samplerInfo.minFilter = VK_FILTER_NEAREST;
    samplerInfo.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    samplerInfo.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
    samplerInfo.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
    samplerInfo.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
    samplerInfo.borderColor = VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE;
    samplerInfo.maxLod = 0.0f;
    if (vkCreateSampler(device, &samplerInfo, nullptr, &shadowSampler) != VK_SUCCESS) return disableShadows("sampler");

    // 2. Depth-only render pass; leaves the map ready for sampling.
    VkAttachmentDescription depthAttachment{};
    depthAttachment.format = shadowFormat;
    depthAttachment.samples = VK_SAMPLE_COUNT_1_BIT;
    depthAttachment.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    depthAttachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    depthAttachment.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    depthAttachment.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    depthAttachment.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    depthAttachment.finalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

    VkAttachmentReference depthRef{};
    depthRef.attachment = 0;
    depthRef.layout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;

    VkSubpassDescription subpass{};
    subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    subpass.colorAttachmentCount = 0;
    subpass.pDepthStencilAttachment = &depthRef;

    VkSubpassDependency deps[2]{};
    // Previous frame's scene-pass reads finish before this frame's depth writes.
    deps[0].srcSubpass = VK_SUBPASS_EXTERNAL;
    deps[0].dstSubpass = 0;
    deps[0].srcStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
    deps[0].srcAccessMask = VK_ACCESS_SHADER_READ_BIT;
    deps[0].dstStageMask = VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
    deps[0].dstAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    // Depth writes finish before the scene pass samples the map.
    deps[1].srcSubpass = 0;
    deps[1].dstSubpass = VK_SUBPASS_EXTERNAL;
    deps[1].srcStageMask = VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
    deps[1].srcAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    deps[1].dstStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
    deps[1].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;

    VkRenderPassCreateInfo rpInfo{};
    rpInfo.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
    rpInfo.attachmentCount = 1;
    rpInfo.pAttachments = &depthAttachment;
    rpInfo.subpassCount = 1;
    rpInfo.pSubpasses = &subpass;
    rpInfo.dependencyCount = 2;
    rpInfo.pDependencies = deps;
    if (vkCreateRenderPass(device, &rpInfo, nullptr, &shadowRenderPass) != VK_SUCCESS) return disableShadows("render pass");

    VkFramebufferCreateInfo fbInfo{};
    fbInfo.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
    fbInfo.renderPass = shadowRenderPass;
    fbInfo.attachmentCount = 1;
    fbInfo.pAttachments = &shadowImageView;
    fbInfo.width = kShadowMapSize;
    fbInfo.height = kShadowMapSize;
    fbInfo.layers = 1;
    if (vkCreateFramebuffer(device, &fbInfo, nullptr, &shadowFramebuffer) != VK_SUCCESS) return disableShadows("framebuffer");

    // 3. Depth-only pipeline (shares the scene pipeline layout: UBO in set 0, model push constant).
    VkShaderModuleCreateInfo moduleInfo{};
    moduleInfo.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
    moduleInfo.codeSize = sizeof(kShadowDepthVertexShaderSpv);
    moduleInfo.pCode = kShadowDepthVertexShaderSpv;
    VkShaderModule vertModule = VK_NULL_HANDLE;
    if (vkCreateShaderModule(device, &moduleInfo, nullptr, &vertModule) != VK_SUCCESS) return disableShadows("shader module");

    VkPipelineShaderStageCreateInfo stage{};
    stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stage.stage = VK_SHADER_STAGE_VERTEX_BIT;
    stage.module = vertModule;
    stage.pName = "main";

    VkVertexInputBindingDescription binding{};
    binding.binding = 0;
    binding.stride = sizeof(scenegraph::Vertex);
    binding.inputRate = VK_VERTEX_INPUT_RATE_VERTEX;
    VkVertexInputAttributeDescription attr{};
    attr.binding = 0;
    attr.location = 0;
    attr.format = VK_FORMAT_R32G32B32_SFLOAT;
    attr.offset = static_cast<uint32_t>(offsetof(scenegraph::Vertex, position));
    VkPipelineVertexInputStateCreateInfo vertexInput{};
    vertexInput.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
    vertexInput.vertexBindingDescriptionCount = 1;
    vertexInput.pVertexBindingDescriptions = &binding;
    vertexInput.vertexAttributeDescriptionCount = 1;
    vertexInput.pVertexAttributeDescriptions = &attr;

    VkPipelineInputAssemblyStateCreateInfo inputAssembly{};
    inputAssembly.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
    inputAssembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;

    VkViewport viewport{};
    viewport.width = static_cast<float>(kShadowMapSize);
    viewport.height = static_cast<float>(kShadowMapSize);
    viewport.maxDepth = 1.0f;
    VkRect2D scissor{};
    scissor.extent = { kShadowMapSize, kShadowMapSize };
    VkPipelineViewportStateCreateInfo viewportState{};
    viewportState.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
    viewportState.viewportCount = 1;
    viewportState.pViewports = &viewport;
    viewportState.scissorCount = 1;
    viewportState.pScissors = &scissor;

    // Both faces go into the map (open meshes and the one-sided terrain must cast too); a depth
    // bias (as glPolygonOffset(1.5, 3.0) in GL3) plus the slope bias in the scene shader handle acne.
    VkPipelineRasterizationStateCreateInfo rasterizer{};
    rasterizer.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
    rasterizer.polygonMode = VK_POLYGON_MODE_FILL;
    rasterizer.lineWidth = 1.0f;
    rasterizer.cullMode = VK_CULL_MODE_NONE;
    rasterizer.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    rasterizer.depthBiasEnable = VK_TRUE;
    rasterizer.depthBiasConstantFactor = 1.5f;
    rasterizer.depthBiasSlopeFactor = 3.0f;

    VkPipelineMultisampleStateCreateInfo multisampling{};
    multisampling.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
    multisampling.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

    VkPipelineDepthStencilStateCreateInfo depthStencil{};
    depthStencil.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
    depthStencil.depthTestEnable = VK_TRUE;
    depthStencil.depthWriteEnable = VK_TRUE;
    depthStencil.depthCompareOp = VK_COMPARE_OP_LESS_OR_EQUAL;

    VkPipelineColorBlendStateCreateInfo colorBlending{};
    colorBlending.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
    colorBlending.attachmentCount = 0;

    VkGraphicsPipelineCreateInfo pipelineInfo{};
    pipelineInfo.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
    pipelineInfo.stageCount = 1;
    pipelineInfo.pStages = &stage;
    pipelineInfo.pVertexInputState = &vertexInput;
    pipelineInfo.pInputAssemblyState = &inputAssembly;
    pipelineInfo.pViewportState = &viewportState;
    pipelineInfo.pRasterizationState = &rasterizer;
    pipelineInfo.pMultisampleState = &multisampling;
    pipelineInfo.pDepthStencilState = &depthStencil;
    pipelineInfo.pColorBlendState = &colorBlending;
    pipelineInfo.layout = pipelineLayout;
    pipelineInfo.renderPass = shadowRenderPass;
    pipelineInfo.subpass = 0;
    VkResult res = vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &pipelineInfo, nullptr, &shadowPipeline);
    vkDestroyShaderModule(device, vertModule, nullptr);
    if (res != VK_SUCCESS) return disableShadows("pipeline");

    // 4. Put the map in the sampled layout once, cleared to the far plane, so frames that skip the
    //    depth pass (shadows toggled off) still bind a valid image.
    VkCommandBuffer cmd = beginSingleTimeCommands();
    if (cmd == VK_NULL_HANDLE) return disableShadows("command buffer");
    VkRenderPassBeginInfo rpBegin{};
    rpBegin.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
    rpBegin.renderPass = shadowRenderPass;
    rpBegin.framebuffer = shadowFramebuffer;
    rpBegin.renderArea.extent = { kShadowMapSize, kShadowMapSize };
    VkClearValue clear{};
    clear.depthStencil = { 1.0f, 0 };
    rpBegin.clearValueCount = 1;
    rpBegin.pClearValues = &clear;
    vkCmdBeginRenderPass(cmd, &rpBegin, VK_SUBPASS_CONTENTS_INLINE);
    vkCmdEndRenderPass(cmd);
    endSingleTimeCommands(cmd);

    writeShadowDescriptor(shadowImageView, shadowSampler);
    shadowMapReady = true;
    LOGI("Vulkan shadow map initialized (%ux%u, format %d)", kShadowMapSize, kShadowMapSize, static_cast<int>(shadowFormat));
    return true;
#else
    return false;
#endif
}

void VulkanRenderer::destroyShadowMapResources() {
#if defined(DROIDGFXSIM_HAS_VULKAN)
    shadowMapReady = false;
    if (device == VK_NULL_HANDLE) return;
    if (shadowPipeline != VK_NULL_HANDLE) { vkDestroyPipeline(device, shadowPipeline, nullptr); shadowPipeline = VK_NULL_HANDLE; }
    if (shadowFramebuffer != VK_NULL_HANDLE) { vkDestroyFramebuffer(device, shadowFramebuffer, nullptr); shadowFramebuffer = VK_NULL_HANDLE; }
    if (shadowRenderPass != VK_NULL_HANDLE) { vkDestroyRenderPass(device, shadowRenderPass, nullptr); shadowRenderPass = VK_NULL_HANDLE; }
    if (shadowSampler != VK_NULL_HANDLE) { vkDestroySampler(device, shadowSampler, nullptr); shadowSampler = VK_NULL_HANDLE; }
    if (shadowImageView != VK_NULL_HANDLE) { vkDestroyImageView(device, shadowImageView, nullptr); shadowImageView = VK_NULL_HANDLE; }
    if (shadowImage != VK_NULL_HANDLE) { vkDestroyImage(device, shadowImage, nullptr); shadowImage = VK_NULL_HANDLE; }
    if (shadowImageMemory != VK_NULL_HANDLE) { vkFreeMemory(device, shadowImageMemory, nullptr); shadowImageMemory = VK_NULL_HANDLE; }
#endif
}

void VulkanRenderer::destroyShadowResources() {
#if defined(DROIDGFXSIM_HAS_VULKAN)
    destroyShadowMapResources();
    if (device != VK_NULL_HANDLE && shadowDescriptorPool != VK_NULL_HANDLE) {
        vkDestroyDescriptorPool(device, shadowDescriptorPool, nullptr); // frees shadowDescriptorSet
    }
    shadowDescriptorPool = VK_NULL_HANDLE;
    shadowDescriptorSet = VK_NULL_HANDLE;
#endif
}

void VulkanRenderer::recordShadowNodeDraw(VkCommandBuffer cmd, scenegraph::Node* node, const glm::mat4& parentModel) {
#if defined(DROIDGFXSIM_HAS_VULKAN)
    if (!node) return;
    glm::mat4 currentModel = parentModel;
    if (node->type == scenegraph::NodeType::Transform) {
        currentModel = parentModel * static_cast<scenegraph::TransformNode*>(node)->matrix;
    } else if (node->type == scenegraph::NodeType::Geometry) {
        // No camera-frustum culling here: casters outside the view still cast into it.
        auto* gn = static_cast<scenegraph::GeometryNode*>(node);
        if (!gn->vertex_data.empty()) {
            ensureMeshBuffers(gn);
            auto it = meshBuffers.find(gn);
            if (it != meshBuffers.end() && it->second.vertexBuffer != VK_NULL_HANDLE) {
                PushConstantBlock pc{};
                pc.model = currentModel;
                vkCmdPushConstants(cmd, pipelineLayout, VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(PushConstantBlock), &pc);
                VkBuffer vertexBuffers[] = { it->second.vertexBuffer };
                VkDeviceSize offsets[] = { 0 };
                vkCmdBindVertexBuffers(cmd, 0, 1, vertexBuffers, offsets);
                if (it->second.indexBuffer != VK_NULL_HANDLE && it->second.indexCount > 0) {
                    vkCmdBindIndexBuffer(cmd, it->second.indexBuffer, 0, VK_INDEX_TYPE_UINT32);
                    vkCmdDrawIndexed(cmd, it->second.indexCount, 1, 0, 0, 0);
                } else {
                    vkCmdDraw(cmd, it->second.vertexCount, 1, 0, 0);
                }
            }
        }
    }
    for (scenegraph::Node* child : node->children) {
        recordShadowNodeDraw(cmd, child, currentModel);
    }
#else
    (void)cmd; (void)node; (void)parentModel;
#endif
}

void VulkanRenderer::recordShadowPass(VkCommandBuffer cmd, scenegraph::Node* rootNode) {
#if defined(DROIDGFXSIM_HAS_VULKAN)
    VkRenderPassBeginInfo rpBegin{};
    rpBegin.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
    rpBegin.renderPass = shadowRenderPass;
    rpBegin.framebuffer = shadowFramebuffer;
    rpBegin.renderArea.extent = { kShadowMapSize, kShadowMapSize };
    VkClearValue clear{};
    clear.depthStencil = { 1.0f, 0 };
    rpBegin.clearValueCount = 1;
    rpBegin.pClearValues = &clear;
    vkCmdBeginRenderPass(cmd, &rpBegin, VK_SUBPASS_CONTENTS_INLINE);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, shadowPipeline);
    // Set 0 carries the frame UBO (lightSpace); any texture's set works since the depth shader
    // does not sample.
    if (defaultTexture.descriptorSet != VK_NULL_HANDLE) {
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelineLayout,
                                0, 1, &defaultTexture.descriptorSet, 0, nullptr);
    }
    recordShadowNodeDraw(cmd, rootNode, glm::mat4(1.0f));
    vkCmdEndRenderPass(cmd);
#else
    (void)cmd; (void)rootNode;
#endif
}

IRenderer::RenderStats VulkanRenderer::getRenderStats() const {
    return renderStats;
}

bool VulkanRenderer::isSphereVisible(const scenegraph::GeometryNode* geomNode, const glm::mat4& model) const {
    if (!hasFrustum || !geomNode || geomNode->radius <= 0.0f) {
        return true;
    }
    const glm::vec3 worldCenter = glm::vec3(model * glm::vec4(
        geomNode->center[0],
        geomNode->center[1],
        geomNode->center[2],
        1.0f));
    const float maxAxis = std::max(
        glm::length(glm::vec3(model[0])),
        std::max(glm::length(glm::vec3(model[1])), glm::length(glm::vec3(model[2]))));
    return frustum.isSphereInside(worldCenter, geomNode->radius * maxAxis);
}

void VulkanRenderer::recordNodeDraw(VkCommandBuffer cmd, scenegraph::Node* node, const void* parentMatrix, VkDescriptorSet currentDescriptorSet, VkDescriptorSet& boundDescriptorSet) {
#if defined(DROIDGFXSIM_HAS_VULKAN)
    if (!node) return;

    const glm::mat4& parentMat = *static_cast<const glm::mat4*>(parentMatrix);
    glm::mat4 currentModel = parentMat;
    VkDescriptorSet activeDesc = currentDescriptorSet;

    if (node->type == scenegraph::NodeType::Material) {
        auto* mn = static_cast<scenegraph::MaterialNode*>(node);
        activeDesc = defaultTexture.descriptorSet;
        if (!mn->diffuse_texture.empty()) {
            auto texIt = textures.find(mn->diffuse_texture);
            if (texIt != textures.end() && texIt->second.descriptorSet != VK_NULL_HANDLE) {
                activeDesc = texIt->second.descriptorSet;
            }
        }
    } else if (node->type == scenegraph::NodeType::Transform) {
        auto* tn = static_cast<scenegraph::TransformNode*>(node);
        currentModel = parentMat * tn->matrix;
    } else if (node->type == scenegraph::NodeType::Geometry) {
        auto* gn = static_cast<scenegraph::GeometryNode*>(node);
        if (gn && !gn->vertex_data.empty()) {
            ensureMeshBuffers(gn);
            if (!isSphereVisible(gn, currentModel)) {
                ++renderStats.culled_nodes;
            } else {
                auto it = meshBuffers.find(gn);
                if (it != meshBuffers.end() && it->second.vertexBuffer != VK_NULL_HANDLE) {
                    if (activeDesc != VK_NULL_HANDLE && activeDesc != boundDescriptorSet) {
                        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelineLayout,
                                                0, 1, &activeDesc, 0, nullptr);
                        boundDescriptorSet = activeDesc;
                    }

                    PushConstantBlock pc{};
                    pc.model = currentModel;
                    vkCmdPushConstants(cmd, pipelineLayout, VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(PushConstantBlock), &pc);

                    VkBuffer vertexBuffers[] = { it->second.vertexBuffer };
                    VkDeviceSize offsets[] = { 0 };
                    vkCmdBindVertexBuffers(cmd, 0, 1, vertexBuffers, offsets);

                    if (it->second.indexBuffer != VK_NULL_HANDLE && it->second.indexCount > 0) {
                        vkCmdBindIndexBuffer(cmd, it->second.indexBuffer, 0, VK_INDEX_TYPE_UINT32);
                        vkCmdDrawIndexed(cmd, it->second.indexCount, 1, 0, 0, 0);
                    } else {
                        vkCmdDraw(cmd, it->second.vertexCount, 1, 0, 0);
                    }
                    ++renderStats.rendered_nodes;
                    ++renderStats.draw_calls;
                }
            }
        }
    }

    for (scenegraph::Node* child : node->children) {
        recordNodeDraw(cmd, child, &currentModel, activeDesc, boundDescriptorSet);
    }
#else
    (void)cmd; (void)node; (void)parentMatrix; (void)currentDescriptorSet; (void)boundDescriptorSet;
#endif
}

void VulkanRenderer::destroySkyboxTexture() {
#if defined(DROIDGFXSIM_HAS_VULKAN)
    if (device != VK_NULL_HANDLE) {
        if (skyboxSampler != VK_NULL_HANDLE) {
            vkDestroySampler(device, skyboxSampler, nullptr);
        }
        if (skyboxImageView != VK_NULL_HANDLE) {
            vkDestroyImageView(device, skyboxImageView, nullptr);
        }
        if (skyboxImage != VK_NULL_HANDLE) {
            vkDestroyImage(device, skyboxImage, nullptr);
        }
        if (skyboxImageMemory != VK_NULL_HANDLE) {
            vkFreeMemory(device, skyboxImageMemory, nullptr);
        }
    }
#endif
    skyboxSampler = VK_NULL_HANDLE;
    skyboxImageView = VK_NULL_HANDLE;
    skyboxImage = VK_NULL_HANDLE;
    skyboxImageMemory = VK_NULL_HANDLE;
    skyboxReady = false;
    skyboxLoadedDir.clear();
}

bool VulkanRenderer::loadSkyboxCubemap(const std::string& dir) {
#if !defined(DROIDGFXSIM_HAS_VULKAN)
    (void)dir;
    return false;
#else
    skyboxLoadedDir = dir;
    skyboxReady = false;
    if (device == VK_NULL_HANDLE || commandPool == VK_NULL_HANDLE || descriptorPool == VK_NULL_HANDLE ||
        skyboxSetLayout == VK_NULL_HANDLE) {
        LOGE("Skybox: Vulkan device is not ready to load '%s'", dir.c_str());
        return false;
    }

    AssetManager* mgr = skyboxAssetManager;
#if !defined(__ANDROID__)
    std::unique_ptr<AssetManager> owned;
    if (!mgr) {
        owned.reset(new AssetManager());
        mgr = owned.get();
    }
#endif
    if (!mgr) {
        LOGE("Skybox: no asset manager available to load '%s'", dir.c_str());
        return false;
    }

    struct Face {
        int w = 0;
        int h = 0;
        std::vector<unsigned char> rgba;
    };
    Face faces[6];
    for (int face = 0; face < 6; ++face) {
        bool found = false;
        for (const char* ext : kSkyboxFaceExtensions) {
            const std::string path = dir + "/" + kSkyboxFaceNames[face] + ext;
            Image img(path.c_str(), mgr);
            if (img.data == nullptr || img.w <= 0 || img.h <= 0) {
                continue;
            }
            const size_t pixels = static_cast<size_t>(img.w) * static_cast<size_t>(img.h);
            faces[face].w = img.w;
            faces[face].h = img.h;
            faces[face].rgba.assign(pixels * 4u, 255);
            if (img.comp == 4) {
                std::memcpy(faces[face].rgba.data(), img.data, pixels * 4u);
            } else if (img.comp == 3) {
                for (size_t i = 0; i < pixels; ++i) {
                    faces[face].rgba[i * 4u + 0] = img.data[i * 3u + 0];
                    faces[face].rgba[i * 4u + 1] = img.data[i * 3u + 1];
                    faces[face].rgba[i * 4u + 2] = img.data[i * 3u + 2];
                }
            } else if (img.comp == 2) {
                for (size_t i = 0; i < pixels; ++i) {
                    const unsigned char v = img.data[i * 2u];
                    faces[face].rgba[i * 4u + 0] = v;
                    faces[face].rgba[i * 4u + 1] = v;
                    faces[face].rgba[i * 4u + 2] = v;
                    faces[face].rgba[i * 4u + 3] = img.data[i * 2u + 1];
                }
            } else if (img.comp == 1) {
                for (size_t i = 0; i < pixels; ++i) {
                    const unsigned char v = img.data[i];
                    faces[face].rgba[i * 4u + 0] = v;
                    faces[face].rgba[i * 4u + 1] = v;
                    faces[face].rgba[i * 4u + 2] = v;
                }
            }
            found = true;
            break;
        }
        if (!found) {
            LOGE("Skybox: missing cubemap face '%s/%s(.jpg|.png)'", dir.c_str(), kSkyboxFaceNames[face]);
            return false;
        }
    }

    const int width = faces[0].w;
    const int height = faces[0].h;
    for (int face = 1; face < 6; ++face) {
        if (faces[face].w != width || faces[face].h != height) {
            LOGE("Skybox: cubemap face %d is %dx%d, expected %dx%d", face, faces[face].w, faces[face].h, width, height);
            return false;
        }
    }

    VkFormatProperties formatProps{};
    vkGetPhysicalDeviceFormatProperties(physicalDevice, VK_FORMAT_R8G8B8A8_UNORM, &formatProps);
    const VkFormatFeatureFlags needed = VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT | VK_FORMAT_FEATURE_TRANSFER_DST_BIT;
    if ((formatProps.optimalTilingFeatures & needed) != needed) {
        LOGE("Skybox: R8G8B8A8_UNORM cannot be used as a sampled cubemap on this device");
        return false;
    }

    const VkDeviceSize faceBytes = static_cast<VkDeviceSize>(width) * static_cast<VkDeviceSize>(height) * 4u;
    const VkDeviceSize imageBytes = faceBytes * 6u;
    std::vector<unsigned char> packed(static_cast<size_t>(imageBytes));
    for (int face = 0; face < 6; ++face) {
        std::memcpy(packed.data() + static_cast<size_t>(face) * static_cast<size_t>(faceBytes),
                    faces[face].rgba.data(), static_cast<size_t>(faceBytes));
    }

    VkBuffer stagingBuffer = VK_NULL_HANDLE;
    VkDeviceMemory stagingMemory = VK_NULL_HANDLE;
    createBuffer(imageBytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                 VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                 stagingBuffer, stagingMemory);
    if (stagingBuffer == VK_NULL_HANDLE || stagingMemory == VK_NULL_HANDLE) {
        if (stagingBuffer != VK_NULL_HANDLE) vkDestroyBuffer(device, stagingBuffer, nullptr);
        if (stagingMemory != VK_NULL_HANDLE) vkFreeMemory(device, stagingMemory, nullptr);
        return false;
    }
    uploadBufferData(stagingMemory, packed.data(), imageBytes);

    VkImage newImage = VK_NULL_HANDLE;
    VkDeviceMemory newMemory = VK_NULL_HANDLE;
    VkImageView newView = VK_NULL_HANDLE;
    auto destroyNew = [&]() {
        if (newView != VK_NULL_HANDLE) vkDestroyImageView(device, newView, nullptr);
        if (newImage != VK_NULL_HANDLE) vkDestroyImage(device, newImage, nullptr);
        if (newMemory != VK_NULL_HANDLE) vkFreeMemory(device, newMemory, nullptr);
        newView = VK_NULL_HANDLE;
        newImage = VK_NULL_HANDLE;
        newMemory = VK_NULL_HANDLE;
    };
    auto destroyStaging = [&]() {
        if (stagingBuffer != VK_NULL_HANDLE) vkDestroyBuffer(device, stagingBuffer, nullptr);
        if (stagingMemory != VK_NULL_HANDLE) vkFreeMemory(device, stagingMemory, nullptr);
        stagingBuffer = VK_NULL_HANDLE;
        stagingMemory = VK_NULL_HANDLE;
    };

    VkImageCreateInfo imageInfo{};
    imageInfo.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    imageInfo.flags = VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT;
    imageInfo.imageType = VK_IMAGE_TYPE_2D;
    imageInfo.extent.width = static_cast<uint32_t>(width);
    imageInfo.extent.height = static_cast<uint32_t>(height);
    imageInfo.extent.depth = 1;
    imageInfo.mipLevels = 1;
    imageInfo.arrayLayers = 6;
    imageInfo.format = VK_FORMAT_R8G8B8A8_UNORM;
    imageInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
    imageInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    imageInfo.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    imageInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    imageInfo.samples = VK_SAMPLE_COUNT_1_BIT;
    if (vkCreateImage(device, &imageInfo, nullptr, &newImage) != VK_SUCCESS) {
        LOGE("Skybox: failed to create cubemap image");
        destroyStaging();
        return false;
    }

    VkMemoryRequirements memRequirements{};
    vkGetImageMemoryRequirements(device, newImage, &memRequirements);
    VkMemoryAllocateInfo allocInfo{};
    allocInfo.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    allocInfo.allocationSize = memRequirements.size;
    allocInfo.memoryTypeIndex = findMemoryType(memRequirements.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (vkAllocateMemory(device, &allocInfo, nullptr, &newMemory) != VK_SUCCESS ||
        vkBindImageMemory(device, newImage, newMemory, 0) != VK_SUCCESS) {
        LOGE("Skybox: failed to allocate cubemap memory");
        destroyNew();
        destroyStaging();
        return false;
    }

    VkCommandBuffer uploadCmd = beginSingleTimeCommands();
    if (uploadCmd == VK_NULL_HANDLE) {
        destroyNew();
        destroyStaging();
        return false;
    }

    VkImageMemoryBarrier toTransfer{};
    toTransfer.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    toTransfer.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    toTransfer.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    toTransfer.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    toTransfer.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    toTransfer.image = newImage;
    toTransfer.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    toTransfer.subresourceRange.baseMipLevel = 0;
    toTransfer.subresourceRange.levelCount = 1;
    toTransfer.subresourceRange.baseArrayLayer = 0;
    toTransfer.subresourceRange.layerCount = 6;
    toTransfer.srcAccessMask = 0;
    toTransfer.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    vkCmdPipelineBarrier(uploadCmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         0, 0, nullptr, 0, nullptr, 1, &toTransfer);

    VkBufferImageCopy regions[6]{};
    for (uint32_t face = 0; face < 6; ++face) {
        regions[face].bufferOffset = faceBytes * face;
        regions[face].imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        regions[face].imageSubresource.mipLevel = 0;
        regions[face].imageSubresource.baseArrayLayer = face;
        regions[face].imageSubresource.layerCount = 1;
        regions[face].imageExtent = { static_cast<uint32_t>(width), static_cast<uint32_t>(height), 1 };
    }
    vkCmdCopyBufferToImage(uploadCmd, stagingBuffer, newImage, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 6, regions);

    VkImageMemoryBarrier toSample = toTransfer;
    toSample.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    toSample.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    toSample.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    toSample.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    vkCmdPipelineBarrier(uploadCmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                         0, 0, nullptr, 0, nullptr, 1, &toSample);
    endSingleTimeCommands(uploadCmd);
    destroyStaging();

    VkImageViewCreateInfo viewInfo{};
    viewInfo.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    viewInfo.image = newImage;
    viewInfo.viewType = VK_IMAGE_VIEW_TYPE_CUBE;
    viewInfo.format = VK_FORMAT_R8G8B8A8_UNORM;
    viewInfo.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    viewInfo.subresourceRange.baseMipLevel = 0;
    viewInfo.subresourceRange.levelCount = 1;
    viewInfo.subresourceRange.baseArrayLayer = 0;
    viewInfo.subresourceRange.layerCount = 6;
    if (vkCreateImageView(device, &viewInfo, nullptr, &newView) != VK_SUCCESS) {
        LOGE("Skybox: failed to create cubemap image view");
        destroyNew();
        return false;
    }

    if (skyboxSampler == VK_NULL_HANDLE) {
        VkSamplerCreateInfo samplerInfo{};
        samplerInfo.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
        samplerInfo.magFilter = VK_FILTER_LINEAR;
        samplerInfo.minFilter = VK_FILTER_LINEAR;
        samplerInfo.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
        samplerInfo.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        samplerInfo.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        samplerInfo.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        samplerInfo.minLod = 0.0f;
        samplerInfo.maxLod = 0.0f;
        if (vkCreateSampler(device, &samplerInfo, nullptr, &skyboxSampler) != VK_SUCCESS) {
            LOGE("Skybox: failed to create cubemap sampler");
            destroyNew();
            return false;
        }
    }

    if (skyboxDescriptorSet == VK_NULL_HANDLE) {
        VkDescriptorSetAllocateInfo setAlloc{};
        setAlloc.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
        setAlloc.descriptorPool = descriptorPool;
        setAlloc.descriptorSetCount = 1;
        setAlloc.pSetLayouts = &skyboxSetLayout;
        if (vkAllocateDescriptorSets(device, &setAlloc, &skyboxDescriptorSet) != VK_SUCCESS) {
            LOGE("Skybox: failed to allocate descriptor set");
            destroyNew();
            return false;
        }
    }

    VkDescriptorImageInfo imageDescriptor{};
    imageDescriptor.sampler = skyboxSampler;
    imageDescriptor.imageView = newView;
    imageDescriptor.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    VkWriteDescriptorSet write{};
    write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    write.dstSet = skyboxDescriptorSet;
    write.dstBinding = 0;
    write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    write.descriptorCount = 1;
    write.pImageInfo = &imageDescriptor;
    vkUpdateDescriptorSets(device, 1, &write, 0, nullptr);

    if (skyboxImageView != VK_NULL_HANDLE) vkDestroyImageView(device, skyboxImageView, nullptr);
    if (skyboxImage != VK_NULL_HANDLE) vkDestroyImage(device, skyboxImage, nullptr);
    if (skyboxImageMemory != VK_NULL_HANDLE) vkFreeMemory(device, skyboxImageMemory, nullptr);
    skyboxImage = newImage;
    skyboxImageMemory = newMemory;
    skyboxImageView = newView;
    skyboxReady = true;
    LOGI("Skybox: loaded cubemap from '%s' (%dx%d)", dir.c_str(), width, height);
    return true;
#endif
}

void VulkanRenderer::ensureSkyboxLoaded() {
#if defined(DROIDGFXSIM_HAS_VULKAN)
    if (!initialized || skyboxPipeline == VK_NULL_HANDLE || skyboxDir.empty()) {
        return;
    }
    if (skyboxReady && skyboxLoadedDir == skyboxDir) {
        return;
    }
    loadSkyboxCubemap(skyboxDir);
#endif
}

void VulkanRenderer::recordSkyboxDraw(VkCommandBuffer cmd, Camera* camera) {
#if defined(DROIDGFXSIM_HAS_VULKAN)
    if (!skyboxReady || skyboxDir.empty() || camera == nullptr ||
        skyboxPipeline == VK_NULL_HANDLE || skyboxDescriptorSet == VK_NULL_HANDLE) {
        return;
    }
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, skyboxPipeline);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, skyboxPipelineLayout,
                            0, 1, &skyboxDescriptorSet, 0, nullptr);
    // Strip translation, matching GL3SceneGraphRenderer::drawSkybox, then invert on the CPU.
    const glm::mat4 viewRot = glm::mat4(glm::mat3(camera->modelview_matrix));
    const glm::mat4 invProjView = glm::inverse(camera->projection_matrix * viewRot);
    vkCmdPushConstants(cmd, skyboxPipelineLayout, VK_SHADER_STAGE_VERTEX_BIT,
                       0, sizeof(glm::mat4), glm::value_ptr(invProjView));
    vkCmdDraw(cmd, 3, 1, 0, 0);
    ++renderStats.draw_calls;
#else
    (void)cmd;
    (void)camera;
#endif
}

void VulkanRenderer::recordCommandBuffer(VkCommandBuffer cmd, uint32_t imageIndex, scenegraph::Node* rootNode, Camera* camera) {
#if defined(DROIDGFXSIM_HAS_VULKAN)
    renderStats = {};
    hasFrustum = (camera != nullptr);
    if (camera != nullptr) {
        frustum.update(camera->projection_matrix * camera->modelview_matrix);
    }
    // Runtime toggle (ImGui "Shadows" checkbox / --no-shadows): when off, the depth pass is
    // skipped entirely and the scene shader does not sample the shadow map.
    const bool shadowPass = droidgfxsim::shadowsEnabled() && shadowMapReady &&
                            rootNode != nullptr && camera != nullptr;
    if (uniformBufferMapped != nullptr) {
        FrameUBO ubo{};
        const glm::mat4 clipFix = glToVkClip();
        if (camera != nullptr) {
            ubo.proj = clipFix * camera->projection_matrix;
            ubo.view = camera->modelview_matrix;
            ubo.lightSpace = clipFix * fitDirectionalShadowMatrix(camera->modelview_matrix);
        } else {
            ubo.proj = clipFix;
            ubo.view = glm::mat4(1.0f);
            ubo.lightSpace = glm::mat4(1.0f);
        }
        ubo.lightPos = glm::vec4(kLightWorld, 1.0f);
        ubo.lightDirWorld = glm::vec4(glm::normalize(kLightWorld), 0.0f);
        ubo.shadowParams = glm::vec4(shadowPass ? 1.0f : 0.0f, 0.0f, 0.0f, 0.0f);
        std::memcpy(uniformBufferMapped, &ubo, sizeof(FrameUBO));
    }

    VkCommandBufferBeginInfo beginInfo{};
    beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;

    if (vkBeginCommandBuffer(cmd, &beginInfo) != VK_SUCCESS) {
        LOGE("Failed to begin recording Vulkan command buffer");
        return;
    }

    if (shadowPass) {
        recordShadowPass(cmd, rootNode);
    }

    VkRenderPassBeginInfo renderPassInfo{};
    renderPassInfo.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
    renderPassInfo.renderPass = renderPass;
    renderPassInfo.framebuffer = swapChainFramebuffers[imageIndex];
    renderPassInfo.renderArea.offset = {0, 0};
    renderPassInfo.renderArea.extent = swapChainExtent;

    VkClearValue clearValues[2]{};
    clearValues[0].color = {{0.55f, 0.68f, 0.82f, 1.0f}};
    clearValues[1].depthStencil = {1.0f, 0};
    renderPassInfo.clearValueCount = 2;
    renderPassInfo.pClearValues = clearValues;

    vkCmdBeginRenderPass(cmd, &renderPassInfo, VK_SUBPASS_CONTENTS_INLINE);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                      (shadowPass || graphicsPipelineNoShadows == VK_NULL_HANDLE) ? graphicsPipeline : graphicsPipelineNoShadows);

    VkViewport viewport{};
    viewport.x = 0.0f;
    viewport.y = 0.0f;
    viewport.width = static_cast<float>(swapChainExtent.width);
    viewport.height = static_cast<float>(swapChainExtent.height);
    viewport.minDepth = 0.0f;
    viewport.maxDepth = 1.0f;
    vkCmdSetViewport(cmd, 0, 1, &viewport);

    VkRect2D scissor{};
    scissor.offset = {0, 0};
    scissor.extent = swapChainExtent;
    vkCmdSetScissor(cmd, 0, 1, &scissor);

    if (shadowDescriptorSet != VK_NULL_HANDLE) {
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelineLayout,
                                1, 1, &shadowDescriptorSet, 0, nullptr);
    }

    VkDescriptorSet boundDescriptorSet = VK_NULL_HANDLE;
    if (defaultTexture.descriptorSet != VK_NULL_HANDLE) {
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelineLayout,
                                0, 1, &defaultTexture.descriptorSet, 0, nullptr);
        boundDescriptorSet = defaultTexture.descriptorSet;
    }

    glm::mat4 identityModel = glm::mat4(1.0f);
    if (rootNode != nullptr) {
        recordNodeDraw(cmd, rootNode, &identityModel, defaultTexture.descriptorSet, boundDescriptorSet);
    }

    // After opaque geometry, at the far plane. Not part of the shadow depth pass.
    recordSkyboxDraw(cmd, camera);

    if (!isHeadless && overlay_ != nullptr) {
        overlay_->renderVulkanDrawData(static_cast<void*>(cmd));
    }

    vkCmdEndRenderPass(cmd);

    if (vkEndCommandBuffer(cmd) != VK_SUCCESS) {
        LOGE("Failed to finalize recording Vulkan command buffer");
    }
#else
    (void)cmd; (void)imageIndex; (void)rootNode; (void)camera;
#endif
}

void VulkanRenderer::render(scenegraph::Node* node, Camera* camera) {
#if defined(DROIDGFXSIM_HAS_VULKAN)
    renderStats = {};
    if (!initialized || device == VK_NULL_HANDLE) {
        return;
    }

    vkWaitForFences(device, 1, &inFlightFence, VK_TRUE, UINT64_MAX);
    ensureSkyboxLoaded();

    if (!isHeadless && swapChain != VK_NULL_HANDLE) {
        if (framebufferResized) {
            recreateSwapChain();
            return;
        }

        uint32_t imageIndex = 0;
        VkResult res = vkAcquireNextImageKHR(device, swapChain, UINT64_MAX, imageAvailableSemaphore, VK_NULL_HANDLE, &imageIndex);
        if (res == VK_ERROR_OUT_OF_DATE_KHR) {
            recreateSwapChain();
            return;
        } else if (res != VK_SUCCESS && res != VK_SUBOPTIMAL_KHR) {
            LOGE("Failed to acquire next Vulkan swap chain image (VkResult %d)", res);
            return;
        }

        vkResetFences(device, 1, &inFlightFence);
        vkResetCommandBuffer(commandBuffers[imageIndex], 0);
        recordCommandBuffer(commandBuffers[imageIndex], imageIndex, node, camera);

        VkSubmitInfo submitInfo{};
        submitInfo.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;

        VkSemaphore waitSemaphores[] = { imageAvailableSemaphore };
        VkPipelineStageFlags waitStages[] = { VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT };
        submitInfo.waitSemaphoreCount = 1;
        submitInfo.pWaitSemaphores = waitSemaphores;
        submitInfo.pWaitDstStageMask = waitStages;
        submitInfo.commandBufferCount = 1;
        submitInfo.pCommandBuffers = &commandBuffers[imageIndex];

        VkSemaphore signalSemaphores[] = { renderFinishedSemaphore };
        submitInfo.signalSemaphoreCount = 1;
        submitInfo.pSignalSemaphores = signalSemaphores;

        VkResult submitRes = vkQueueSubmit(graphicsQueue, 1, &submitInfo, inFlightFence);
        if (submitRes != VK_SUCCESS) {
            LOGE("Failed to submit draw command buffer to graphics queue (VkResult %d)", submitRes);
            return;
        }

        VkPresentInfoKHR presentInfo{};
        presentInfo.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
        presentInfo.waitSemaphoreCount = 1;
        presentInfo.pWaitSemaphores = signalSemaphores;

        VkSwapchainKHR swapChains[] = { swapChain };
        presentInfo.swapchainCount = 1;
        presentInfo.pSwapchains = swapChains;
        presentInfo.pImageIndices = &imageIndex;

        VkResult presentRes = vkQueuePresentKHR(presentQueue, &presentInfo);
        if (presentRes == VK_ERROR_OUT_OF_DATE_KHR || presentRes == VK_SUBOPTIMAL_KHR ||
            res == VK_SUBOPTIMAL_KHR || framebufferResized) {
            framebufferResized = false;
            recreateSwapChain();
        } else if (presentRes != VK_SUCCESS) {
            LOGE("Failed to present Vulkan swap chain image (VkResult %d)", presentRes);
        }
    } else {
        // Headless offscreen rendering mode pass
        vkResetFences(device, 1, &inFlightFence);
        uint32_t imageIndex = 0;
        vkResetCommandBuffer(commandBuffers[imageIndex], 0);
        recordCommandBuffer(commandBuffers[imageIndex], imageIndex, node, camera);

        VkSubmitInfo submitInfo{};
        submitInfo.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
        submitInfo.commandBufferCount = 1;
        submitInfo.pCommandBuffers = &commandBuffers[imageIndex];

        VkResult res = vkQueueSubmit(graphicsQueue, 1, &submitInfo, inFlightFence);
        if (res != VK_SUCCESS) {
            LOGE("Failed to submit headless command buffer (VkResult %d)", res);
            return;
        }

        vkWaitForFences(device, 1, &inFlightFence, VK_TRUE, UINT64_MAX);
    }
#else
    (void)node; (void)camera;
#endif
}
