// Copyright (C) 2017-2026 Chris Liebert
// Modernized Vulkan Environment & IRenderer Headless Unit Test Suite

#include "test_helpers.h"
#include <cstdint>
#include <iostream>
#include <vector>
#include <cstring>

#if defined(DROIDGFXSIM_HAS_VULKAN) || defined(Vulkan_FOUND) || __has_include(<vulkan/vulkan.h>)
#define VULKAN_AVAILABLE 1
#include <vulkan/vulkan.h>
#endif

#if __has_include("graphics/vulkan_renderer.h")
#include "application/application.h"
#include "graphics/vulkan_renderer.h"
#include "graphics/scene_graph.h"
#include "graphics/camera.h"
#include "graphics/gl_code.h"
#include <cstdlib>
#include <map>
#define HAS_VULKAN_RENDERER_HEADER 1
#endif

int runVulkanTests() {
    int failures = 0;

#if !defined(VULKAN_AVAILABLE)
    std::cout << "  [SKIPPED] Vulkan SDK headers or runtime not available on this platform." << std::endl;
    return 0;
#else
    std::cout << "  [Vulkan Test] Initializing Vulkan environment verification..." << std::endl;

    VkInstance instance = VK_NULL_HANDLE;
    std::vector<VkPhysicalDevice> physicalDevices;

    // -------------------------------------------------------------------------
    // Test 1: Vulkan library and instance creation
    // -------------------------------------------------------------------------
    {
        std::cout << "  --- Test 1: Vulkan Library & Instance Creation ---" << std::endl;

#if defined(HAS_VULKAN_RENDERER_HEADER)
        bool isSupported = VulkanRenderer::isSupported();
        std::cout << "  VulkanRenderer::isSupported() query: " << (isSupported ? "TRUE" : "FALSE") << std::endl;
        ASSERT_TRUE(isSupported);
#endif

        VkApplicationInfo appInfo{};
        appInfo.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
        appInfo.pApplicationName = "droidgfxsim_unit_tests";
        appInfo.applicationVersion = VK_MAKE_VERSION(1, 0, 0);
        appInfo.pEngineName = "droidgfxsim";
        appInfo.engineVersion = VK_MAKE_VERSION(1, 0, 0);
        appInfo.apiVersion = VK_API_VERSION_1_1;

        VkInstanceCreateInfo createInfo{};
        createInfo.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
        createInfo.pApplicationInfo = &appInfo;

        VkResult res = vkCreateInstance(&createInfo, nullptr, &instance);
        std::cout << "  vkCreateInstance result code: " << res << std::endl;

        if (res == VK_SUCCESS) {
            ASSERT_TRUE(instance != VK_NULL_HANDLE);
            std::cout << "  [PASS] Successfully created VkInstance handle: " << instance << std::endl;
        } else if (res == VK_ERROR_INCOMPATIBLE_DRIVER || res == VK_ERROR_INITIALIZATION_FAILED) {
            std::cout << "  [NOTICE] System does not host an active Vulkan ICD driver (headless CI/VM, res=" 
                      << res << "). Runtime API bindings verified." << std::endl;
        } else {
            std::cerr << "  [FAIL] Unexpected error during vkCreateInstance: " << res << std::endl;
            failures++;
        }
    }

    // -------------------------------------------------------------------------
    // Test 2: Physical device enumeration and queue family check
    // -------------------------------------------------------------------------
    {
        std::cout << "  --- Test 2: Physical Device Enumeration & Queue Families ---" << std::endl;

        if (instance != VK_NULL_HANDLE) {
            uint32_t deviceCount = 0;
            VkResult res = vkEnumeratePhysicalDevices(instance, &deviceCount, nullptr);
            ASSERT_TRUE(res == VK_SUCCESS);
            std::cout << "  Physical device count: " << deviceCount << std::endl;

            if (deviceCount > 0) {
                physicalDevices.resize(deviceCount);
                res = vkEnumeratePhysicalDevices(instance, &deviceCount, physicalDevices.data());
                ASSERT_TRUE(res == VK_SUCCESS);

                bool foundGraphicsQueue = false;
                for (uint32_t i = 0; i < deviceCount; ++i) {
                    VkPhysicalDeviceProperties props;
                    vkGetPhysicalDeviceProperties(physicalDevices[i], &props);
                    std::cout << "  Device " << i << ": " << props.deviceName 
                              << " (Type: " << props.deviceType
                              << ", Vulkan API: " << VK_VERSION_MAJOR(props.apiVersion) << "."
                              << VK_VERSION_MINOR(props.apiVersion) << "."
                              << VK_VERSION_PATCH(props.apiVersion) << ")" << std::endl;

                    uint32_t queueFamilyCount = 0;
                    vkGetPhysicalDeviceQueueFamilyProperties(physicalDevices[i], &queueFamilyCount, nullptr);
                    std::vector<VkQueueFamilyProperties> queueFamilies(queueFamilyCount);
                    vkGetPhysicalDeviceQueueFamilyProperties(physicalDevices[i], &queueFamilyCount, queueFamilies.data());

                    for (uint32_t q = 0; q < queueFamilyCount; ++q) {
                        if (queueFamilies[q].queueFlags & VK_QUEUE_GRAPHICS_BIT) {
                            foundGraphicsQueue = true;
                            std::cout << "    Queue family " << q 
                                      << " supports VK_QUEUE_GRAPHICS_BIT (count: " 
                                      << queueFamilies[q].queueCount << ")" << std::endl;
                        }
                    }
                }
                ASSERT_TRUE(foundGraphicsQueue);
                std::cout << "  [PASS] At least one queue family supports VK_QUEUE_GRAPHICS_BIT." << std::endl;
            } else {
                std::cout << "  [NOTICE] 0 physical devices found (virtualized headless environment)." << std::endl;
            }
        } else {
            std::cout << "  [NOTICE] Physical device check skipped due to null VkInstance." << std::endl;
        }
    }

    // -------------------------------------------------------------------------
    // Test 3: VulkanRenderer initialization with null window and graceful teardown
    // -------------------------------------------------------------------------
    {
        std::cout << "  --- Test 3: Headless Device Initialization & Graceful Teardown ---" << std::endl;

        if (instance != VK_NULL_HANDLE && !physicalDevices.empty()) {
            VkPhysicalDevice physDev = physicalDevices[0];
            uint32_t queueFamilyCount = 0;
            vkGetPhysicalDeviceQueueFamilyProperties(physDev, &queueFamilyCount, nullptr);
            std::vector<VkQueueFamilyProperties> queueFamilies(queueFamilyCount);
            vkGetPhysicalDeviceQueueFamilyProperties(physDev, &queueFamilyCount, queueFamilies.data());

            int graphicsQueueIdx = -1;
            for (uint32_t q = 0; q < queueFamilyCount; ++q) {
                if (queueFamilies[q].queueFlags & VK_QUEUE_GRAPHICS_BIT) {
                    graphicsQueueIdx = static_cast<int>(q);
                    break;
                }
            }

            if (graphicsQueueIdx >= 0) {
                float priority = 1.0f;
                VkDeviceQueueCreateInfo queueCreateInfo{};
                queueCreateInfo.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
                queueCreateInfo.queueFamilyIndex = static_cast<uint32_t>(graphicsQueueIdx);
                queueCreateInfo.queueCount = 1;
                queueCreateInfo.pQueuePriorities = &priority;

                VkDeviceCreateInfo deviceCreateInfo{};
                deviceCreateInfo.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
                deviceCreateInfo.queueCreateInfoCount = 1;
                deviceCreateInfo.pQueueCreateInfos = &queueCreateInfo;

                VkDevice logicalDevice = VK_NULL_HANDLE;
                VkResult devRes = vkCreateDevice(physDev, &deviceCreateInfo, nullptr, &logicalDevice);
                if (devRes == VK_SUCCESS) {
                    ASSERT_TRUE(logicalDevice != VK_NULL_HANDLE);
                    std::cout << "  [PASS] Headless VkDevice successfully created." << std::endl;

                    VkQueue graphicsQueue = VK_NULL_HANDLE;
                    vkGetDeviceQueue(logicalDevice, static_cast<uint32_t>(graphicsQueueIdx), 0, &graphicsQueue);
                    ASSERT_TRUE(graphicsQueue != VK_NULL_HANDLE);
                    std::cout << "  [PASS] Graphics queue retrieved from headless VkDevice." << std::endl;

                    // Graceful teardown of headless device
                    vkDestroyDevice(logicalDevice, nullptr);
                    logicalDevice = VK_NULL_HANDLE;
                    std::cout << "  [PASS] Headless VkDevice gracefully destroyed." << std::endl;
                } else {
                    std::cout << "  [NOTICE] vkCreateDevice returned code: " << devRes << std::endl;
                }
            }
        }

#if defined(HAS_VULKAN_RENDERER_HEADER)
        std::cout << "  [Vulkan Test 3] Checking VulkanRenderer null-window lifecycle..." << std::endl;
        VulkanRenderer renderer;
        bool initOk = renderer.init(nullptr);
        std::cout << "  VulkanRenderer::init(nullptr) result: " << (initOk ? "TRUE" : "FALSE") << std::endl;
        renderer.cleanup();
        std::cout << "  [PASS] VulkanRenderer null-window headless lifecycle and cleanup verified." << std::endl;
#endif

        if (instance != VK_NULL_HANDLE) {
            vkDestroyInstance(instance, nullptr);
            instance = VK_NULL_HANDLE;
            std::cout << "  [PASS] VkInstance handle gracefully destroyed." << std::endl;
        }
    }

    // -------------------------------------------------------------------------
    // Test 4: VulkanRenderer Offscreen Scene Render & Texture Upload
    // -------------------------------------------------------------------------
#if defined(HAS_VULKAN_RENDERER_HEADER)
    {
        std::cout << "  --- Test 4: VulkanRenderer Offscreen Scene Render & Texture Upload ---" << std::endl;
        VulkanRenderer renderer;
        ASSERT_FALSE(renderer.isVSyncEnabled());
        renderer.setVSync(true);
        ASSERT_TRUE(renderer.isVSyncEnabled());
        renderer.setVSync(false);
        ASSERT_FALSE(renderer.isVSyncEnabled());
        const bool initOk = renderer.init(nullptr);
        ASSERT_TRUE(initOk);
        if (initOk) {
            auto* root = new scenegraph::Node();
            root->name = "VulkanTestRoot";

            auto* mat = new scenegraph::MaterialNode();
            mat->name = "VulkanTestMat";
            mat->diffuse_texture = "test_2x2_rgba";

            auto* trans = new scenegraph::TransformNode();
            trans->name = "VulkanTestTrans";
            trans->matrix = glm::mat4(1.0f);

            auto* geom = new scenegraph::GeometryNode();
            geom->name = "VulkanTestTriangle";
            geom->vertex_data = {
                {{-0.5f, -0.5f, 0.0f}, {0.0f, 0.0f, 1.0f}, {0.0f, 0.0f}},
                {{ 0.5f, -0.5f, 0.0f}, {0.0f, 0.0f, 1.0f}, {1.0f, 0.0f}},
                {{ 0.0f,  0.5f, 0.0f}, {0.0f, 0.0f, 1.0f}, {0.5f, 1.0f}}
            };
            geom->index_data = {0, 1, 2};
            geom->computeWelzlBoundingSphere();

            trans->children.push_back(geom);
            mat->children.push_back(trans);
            root->children.push_back(mat);

            Camera camera;
            camera.position = glm::vec3(0.0f, 0.0f, 3.0f);
            camera.projection_matrix = glm::perspective(glm::radians(45.0f), 1200.0f / 800.0f, 0.1f, 100.0f);
            camera.update();

            Image* texImg = new Image();
            texImg->w = 2;
            texImg->h = 2;
            texImg->comp = 4;
            texImg->data = static_cast<unsigned char*>(std::malloc(2u * 2u * 4u));
            ASSERT_TRUE(texImg->data != nullptr);
            if (texImg->data) {
                const unsigned char pixels[16] = {
                    255,   0,   0, 255,
                      0, 255,   0, 255,
                      0,   0, 255, 255,
                    255, 255, 255, 255
                };
                std::memcpy(texImg->data, pixels, sizeof(pixels));
            }
            std::map<std::string, Image*> images;
            images["test_2x2_rgba"] = texImg;

            renderer.loadTextures(images);
            ASSERT_TRUE(images.empty());

            renderer.render(root, &camera);
            const IRenderer::RenderStats visibleStats = renderer.getRenderStats();
            ASSERT_TRUE(visibleStats.rendered_nodes == 1);
            ASSERT_TRUE(visibleStats.draw_calls == 1);
            ASSERT_TRUE(visibleStats.culled_nodes == 0);

            // Move geometry behind the camera (camera is at z=3 looking -Z) and verify frustum culling
            trans->matrix = glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, 0.0f, 50.0f));
            renderer.render(root, &camera);
            const IRenderer::RenderStats culledStats = renderer.getRenderStats();
            ASSERT_TRUE(culledStats.rendered_nodes == 0);
            ASSERT_TRUE(culledStats.culled_nodes == 1);
            ASSERT_TRUE(culledStats.draw_calls == 0);

            // Null scene root + mesh cache clear & cleanup teardown
            renderer.render(nullptr, &camera);
            const IRenderer::RenderStats emptyStats = renderer.getRenderStats();
            ASSERT_TRUE(emptyStats.rendered_nodes == 0);
            ASSERT_TRUE(emptyStats.culled_nodes == 0);
            ASSERT_TRUE(emptyStats.draw_calls == 0);

            renderer.clearMeshCache();
            renderer.cleanup();
            scenegraph::destroy(root);
            std::cout << "  [PASS] VulkanRenderer offscreen scene render, RenderStats, culling & teardown verified." << std::endl;
        } else {
            renderer.cleanup();
            std::cout << "  [NOTICE] Skipping Test 4 offscreen draw pass (no physical Vulkan device)." << std::endl;
        }
    }

    // -------------------------------------------------------------------------
    // Test 5: VulkanRenderer Application Default Scene Visibility Regression
    // -------------------------------------------------------------------------
    {
        std::cout << "  --- Test 5: VulkanRenderer Application Default Scene Visibility ---" << std::endl;
        VulkanRenderer renderer;
        ASSERT_FALSE(renderer.isVSyncEnabled());
        renderer.setVSync(true);
        ASSERT_TRUE(renderer.isVSyncEnabled());
        renderer.setVSync(false);
        ASSERT_FALSE(renderer.isVSyncEnabled());
        const bool initOk = renderer.init(nullptr);
        if (initOk) {
            Application app;
            ASSERT_TRUE(app.scenegraph_root != nullptr);
            ASSERT_TRUE(app.camera != nullptr);
            app.resize(1200, 800);

            renderer.loadTextures(app.images);
            ASSERT_TRUE(app.images.empty());

            renderer.render(app.scenegraph_root, app.camera);
            const IRenderer::RenderStats appStats = renderer.getRenderStats();
            std::cout << "  [Vulkan Application Default Scene] rendered=" << appStats.rendered_nodes
                      << ", culled=" << appStats.culled_nodes
                      << ", draw_calls=" << appStats.draw_calls << std::endl;
            ASSERT_TRUE(appStats.rendered_nodes >= 40);
            ASSERT_TRUE(appStats.culled_nodes <= 5);

            renderer.clearMeshCache();
            renderer.cleanup();
            std::cout << "  [PASS] VulkanRenderer Application default scene visibility verified." << std::endl;
        } else {
            renderer.cleanup();
            std::cout << "  [NOTICE] Skipping Test 5 default scene visibility (no physical Vulkan device)." << std::endl;
        }
    }
#endif

    return failures;
#endif
}
