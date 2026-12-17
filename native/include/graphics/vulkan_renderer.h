// Copyright (C) 2017-2026 Chris Liebert

#ifndef _VULKAN_RENDERER_H_
#define _VULKAN_RENDERER_H_

#include "graphics/renderer_interface.h"
#include "graphics/imgui_overlay.h"
#include "graphics/Frustum.h"
#include <vector>
#include <string>
#include <map>
#include <cstdint>

// Forward declarations
struct GLFWwindow;
struct Image;

#if defined(DROIDGFXSIM_HAS_VULKAN) || (defined(__has_include) && __has_include(<vulkan/vulkan.h>))
#ifndef DROIDGFXSIM_HAS_VULKAN
#define DROIDGFXSIM_HAS_VULKAN 1
#endif
#include <vulkan/vulkan.h>
#else
// Stand-in definitions when Vulkan headers are not present
typedef struct VkInstance_T* VkInstance;
typedef struct VkPhysicalDevice_T* VkPhysicalDevice;
typedef struct VkDevice_T* VkDevice;
typedef struct VkQueue_T* VkQueue;
typedef struct VkSurfaceKHR_T* VkSurfaceKHR;
typedef struct VkSwapchainKHR_T* VkSwapchainKHR;
typedef struct VkImage_T* VkImage;
typedef struct VkImageView_T* VkImageView;
typedef struct VkRenderPass_T* VkRenderPass;
typedef struct VkPipelineLayout_T* VkPipelineLayout;
typedef struct VkPipeline_T* VkPipeline;
typedef struct VkFramebuffer_T* VkFramebuffer;
typedef struct VkCommandPool_T* VkCommandPool;
typedef struct VkCommandBuffer_T* VkCommandBuffer;
typedef struct VkSemaphore_T* VkSemaphore;
typedef struct VkFence_T* VkFence;
typedef struct VkDeviceMemory_T* VkDeviceMemory;
typedef struct VkBuffer_T* VkBuffer;
typedef struct VkDescriptorSetLayout_T* VkDescriptorSetLayout;
typedef struct VkDescriptorPool_T* VkDescriptorPool;
typedef struct VkDescriptorSet_T* VkDescriptorSet;
typedef struct VkSampler_T* VkSampler;
typedef uint32_t VkFormat;
typedef uint32_t VkMemoryPropertyFlags;
typedef uint32_t VkBufferUsageFlags;
typedef uint64_t VkDeviceSize;
typedef struct VkExtent2D {
    uint32_t width;
    uint32_t height;
} VkExtent2D;
#endif

namespace scenegraph {
    class Node;
    class GeometryNode;
}

class Camera;

class VulkanRenderer : public IRenderer {
public:
    VulkanRenderer();
    virtual ~VulkanRenderer() override;

    bool init(GLFWwindow* window = nullptr);
    void cleanup();
    virtual void render(scenegraph::Node* node, Camera* camera) override;
    virtual RenderStats getRenderStats() const override;
    static bool isSupported();

    void loadTextures(std::map<std::string, Image*>& images);
    void setOverlay(ImGuiOverlay* overlay);
    ImGuiVulkanInitInfo getImGuiInitInfo() const;
    void onResize(int width, int height);
    void setVSync(bool enabled);
    bool isVSyncEnabled() const { return vsync_enabled; }
    void clearMeshCache();
    virtual void setSkyboxDirectory(const std::string& dir) override;
    virtual void setSkyboxAssetManager(AssetManager* mgr) override;

    // Helper initialization methods
    bool createInstance();
    bool pickPhysicalDevice();
    bool createLogicalDevice();
    bool createSwapChain();
    bool createDepthResources();
    bool createRenderPass();
    bool createDescriptorSetLayout();
    bool createGraphicsPipeline();
    bool createFramebuffers();
    bool createCommandPool();
    bool createUniformBuffer();
    bool createDescriptorPool();
    bool createDefaultTexture();
    bool createCommandBuffers();
    bool createSyncObjects();

    // Required member variables per specification
    VkInstance instance;
    VkPhysicalDevice physicalDevice;
    VkDevice device;
    VkQueue graphicsQueue;
    VkQueue presentQueue;
    VkSurfaceKHR surface;
    VkSwapchainKHR swapChain;
    std::vector<VkImage> swapChainImages;
    std::vector<VkImageView> swapChainImageViews;
    VkRenderPass renderPass;
    VkPipelineLayout pipelineLayout;
    VkPipeline graphicsPipeline;
    std::vector<VkFramebuffer> swapChainFramebuffers;
    VkCommandPool commandPool;
    std::vector<VkCommandBuffer> commandBuffers;
    VkSemaphore imageAvailableSemaphore;
    VkSemaphore renderFinishedSemaphore;
    VkFence inFlightFence;

private:
    GLFWwindow* window;
    bool isHeadless;
    bool initialized;
    bool framebufferResized;
    bool vsync_enabled;
    uint32_t graphicsQueueFamilyIndex;
    uint32_t presentQueueFamilyIndex;
    VkExtent2D swapChainExtent;
    VkFormat swapChainImageFormat;
    VkFormat depthFormat;

    // Depth buffer resources
    VkImage depthImage;
    VkDeviceMemory depthImageMemory;
    VkImageView depthImageView;

    // Headless / offscreen support resources
    VkImage offscreenImage;
    VkDeviceMemory offscreenImageMemory;
    VkImageView offscreenImageView;

    // Uniform buffer & descriptors
    VkDescriptorSetLayout descriptorSetLayout;
    VkDescriptorPool descriptorPool;
    VkBuffer uniformBuffer;
    VkDeviceMemory uniformBufferMemory;
    void* uniformBufferMapped;

    struct TextureResource {
        VkImage image = VK_NULL_HANDLE;
        VkDeviceMemory memory = VK_NULL_HANDLE;
        VkImageView view = VK_NULL_HANDLE;
        VkSampler sampler = VK_NULL_HANDLE;
        VkDescriptorSet descriptorSet = VK_NULL_HANDLE;
    };
    TextureResource defaultTexture;

    // Directional shadow map (same technique and settings as the GL3 ShadowMap path).
    VkDescriptorSetLayout shadowSetLayout;    // set 1: shadow map sampler
    VkDescriptorPool shadowDescriptorPool;
    VkDescriptorSet shadowDescriptorSet;
    VkRenderPass shadowRenderPass;
    VkPipeline shadowPipeline;
    VkImage shadowImage;
    VkDeviceMemory shadowImageMemory;
    VkImageView shadowImageView;
    VkSampler shadowSampler;
    VkFramebuffer shadowFramebuffer;
    VkFormat shadowFormat{};
    bool shadowMapReady;
    VkPipeline graphicsPipelineNoShadows = VK_NULL_HANDLE; // scene pipeline with the shadow lookup compiled out

    // Cubemap skybox, matching GL3SceneGraphRenderer (full-screen triangle at the far plane).
    AssetManager* skyboxAssetManager = nullptr;
    std::string skyboxDir;
    std::string skyboxLoadedDir;
    VkDescriptorSetLayout skyboxSetLayout = VK_NULL_HANDLE;
    VkPipelineLayout skyboxPipelineLayout = VK_NULL_HANDLE;
    VkPipeline skyboxPipeline = VK_NULL_HANDLE;
    VkImage skyboxImage = VK_NULL_HANDLE;
    VkDeviceMemory skyboxImageMemory = VK_NULL_HANDLE;
    VkImageView skyboxImageView = VK_NULL_HANDLE;
    VkSampler skyboxSampler = VK_NULL_HANDLE;
    VkDescriptorSet skyboxDescriptorSet = VK_NULL_HANDLE;
    bool skyboxReady = false;
    std::map<std::string, TextureResource> textures;
    ImGuiOverlay* overlay_;
    Frustum frustum;
    bool hasFrustum;
    RenderStats renderStats;

    // Mesh buffer cache
    struct MeshBuffer {
        VkBuffer vertexBuffer;
        VkDeviceMemory vertexBufferMemory;
        VkBuffer indexBuffer;
        VkDeviceMemory indexBufferMemory;
        uint32_t indexCount;
        uint32_t vertexCount;
    };
    std::map<scenegraph::GeometryNode*, MeshBuffer> meshBuffers;

    uint32_t findMemoryType(uint32_t typeFilter, uint32_t properties);
    VkFormat findDepthFormat();
    void createBuffer(uint64_t size, uint32_t usage, uint32_t properties, VkBuffer& buffer, VkDeviceMemory& bufferMemory);
    void uploadBufferData(VkDeviceMemory memory, const void* data, uint64_t size);
    void createImage(uint32_t width, uint32_t height, uint32_t format, uint32_t tiling, uint32_t usage, uint32_t properties, VkImage& image, VkDeviceMemory& imageMemory);
    VkImageView createImageView(VkImage image, uint32_t format, uint32_t aspectFlags);
    VkCommandBuffer beginSingleTimeCommands();
    void endSingleTimeCommands(VkCommandBuffer commandBuffer);
    void transitionImageLayout(VkImage image, uint32_t format, uint32_t oldLayout, uint32_t newLayout);
    void copyBufferToImage(VkBuffer buffer, VkImage image, uint32_t width, uint32_t height);
    bool createTextureFromRGBA(const unsigned char* rgbaPixels, uint32_t width, uint32_t height, TextureResource& outTex);
    void destroyTextureResource(TextureResource& tex);
    bool createShadowResources();
    void destroyShadowMapResources();
    void destroyShadowResources();
    bool createSkyboxPipeline();
    void destroySkyboxTexture();
    bool loadSkyboxCubemap(const std::string& dir);
    void ensureSkyboxLoaded();
    void recordSkyboxDraw(VkCommandBuffer cmd, Camera* camera);
    void recordShadowPass(VkCommandBuffer cmd, scenegraph::Node* rootNode);
    void recordShadowNodeDraw(VkCommandBuffer cmd, scenegraph::Node* node, const glm::mat4& parentModel);
    void cleanupSwapChain();
    bool recreateSwapChain();
    void ensureMeshBuffers(scenegraph::GeometryNode* geomNode);
    bool isSphereVisible(const scenegraph::GeometryNode* geomNode, const glm::mat4& model) const;
    void recordCommandBuffer(VkCommandBuffer cmd, uint32_t imageIndex, scenegraph::Node* rootNode, Camera* camera);
    void recordNodeDraw(VkCommandBuffer cmd, scenegraph::Node* node, const void* parentMatrix, VkDescriptorSet currentDescriptorSet, VkDescriptorSet& boundDescriptorSet);
};

#endif // _VULKAN_RENDERER_H_
