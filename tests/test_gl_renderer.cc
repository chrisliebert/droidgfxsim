// Copyright (C) 2017-2026 Chris Liebert
// Live offscreen OpenGL 2/3 renderer telemetry, hierarchical transform stack, frustum culling, and ParticleSystem GL tests

#include <glad/glad.h>
#include <GLFW/glfw3.h>

#include "test_helpers.h"
#include "application/application.h"
#include "graphics/camera.h"
#include "graphics/gl2_renderer.h"
#include "graphics/gl3_renderer.h"
#include "graphics/particle_system.h"
#include "graphics/renderer_interface.h"
#include "graphics/scene_graph.h"

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <iostream>
#include <map>
#include <string>

namespace {

struct TestTriangleScene {
    scenegraph::Node* root = nullptr;
    scenegraph::TransformNode* trans = nullptr;
};

scenegraph::GeometryNode* createUnitTriangleGeometry(const char* name) {
    auto* geom = new scenegraph::GeometryNode();
    geom->name = name;
    geom->vertex_data = {
        {{-0.5f, -0.5f, 0.0f}, {0.0f, 0.0f, 1.0f}, {0.0f, 0.0f}},
        {{ 0.5f, -0.5f, 0.0f}, {0.0f, 0.0f, 1.0f}, {1.0f, 0.0f}},
        {{ 0.0f,  0.5f, 0.0f}, {0.0f, 0.0f, 1.0f}, {0.5f, 1.0f}}
    };
    geom->index_data = {0, 1, 2};
    geom->computeWelzlBoundingSphere();
    return geom;
}

TestTriangleScene createTriangleScene() {
    TestTriangleScene scene;
    scene.root = new scenegraph::Node();
    scene.root->name = "GLTestRoot";

    auto* mat = new scenegraph::MaterialNode();
    mat->name = "GLTestMat";
    mat->diffuse_texture = "test_white_8x8";

    scene.trans = new scenegraph::TransformNode();
    scene.trans->name = "GLTestTrans";
    scene.trans->matrix = glm::mat4(1.0f);

    scene.trans->children.push_back(createUnitTriangleGeometry("GLTestTriangle"));
    mat->children.push_back(scene.trans);
    scene.root->children.push_back(mat);
    return scene;
}

// root -> Material -> ParentTransform(+5,0,0) -> ChildTransform(0,0,-5) -> ChildGeom
//                  -> SiblingGeom at (0,0,0)
scenegraph::Node* createHierarchyScene() {
    auto* root = new scenegraph::Node();
    root->name = "GLHierarchyRoot";

    auto* mat = new scenegraph::MaterialNode();
    mat->name = "GLHierarchyMat";
    mat->diffuse_texture = "test_white_8x8";

    auto* parent_trans = new scenegraph::TransformNode();
    parent_trans->name = "ParentTransform";
    parent_trans->matrix = glm::translate(glm::mat4(1.0f), glm::vec3(5.0f, 0.0f, 0.0f));

    auto* child_trans = new scenegraph::TransformNode();
    child_trans->name = "ChildTransform";
    child_trans->matrix = glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, 0.0f, -5.0f));

    child_trans->children.push_back(createUnitTriangleGeometry("ChildTriangle"));
    parent_trans->children.push_back(child_trans);

    mat->children.push_back(parent_trans);
    mat->children.push_back(createUnitTriangleGeometry("SiblingTriangle"));
    root->children.push_back(mat);
    return root;
}

Camera createTestCamera() {
    Camera camera;
    camera.position = glm::vec3(0.0f, 0.0f, 3.0f);
    camera.setProjection(45.0f, 1.0f, 0.1f, 100.0f);
    camera.update();
    return camera;
}

void verifyHierarchicalTransformStack(IRenderer& renderer, int& failures) {
    scenegraph::Node* hierarchy = createHierarchyScene();

    // View 1: Aimed at composed world position (5, 0, -5); sibling at (0, 0, 0) is behind camera
    Camera child_cam;
    child_cam.position = glm::vec3(5.0f, 0.0f, -2.0f);
    child_cam.setProjection(30.0f, 1.0f, 0.1f, 20.0f);
    child_cam.update();

    renderer.render(hierarchy, &child_cam);
    const IRenderer::RenderStats child_stats = renderer.getRenderStats();
    ASSERT_TRUE(child_stats.rendered_nodes == 1);
    ASSERT_TRUE(child_stats.culled_nodes == 1);
    ASSERT_TRUE(child_stats.draw_calls == 1);

    // View 2: Aimed at (0, 0, 0) with far=4.0f so (5, 0, -5) is outside frustum;
    // sibling must remain at (0, 0, 0) with zero bleed from ParentTransform/ChildTransform
    Camera sibling_cam;
    sibling_cam.position = glm::vec3(0.0f, 0.0f, 3.0f);
    sibling_cam.setProjection(30.0f, 1.0f, 0.1f, 4.0f);
    sibling_cam.update();

    renderer.render(hierarchy, &sibling_cam);
    const IRenderer::RenderStats sibling_stats = renderer.getRenderStats();
    ASSERT_TRUE(sibling_stats.rendered_nodes == 1);
    ASSERT_TRUE(sibling_stats.culled_nodes == 1);
    ASSERT_TRUE(sibling_stats.draw_calls == 1);

    scenegraph::destroy(hierarchy);
}

int testGL2Renderer() {
    int failures = 0;

    glfwDefaultWindowHints();
    glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 2);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 1);

    GLFWwindow* window = glfwCreateWindow(64, 64, "GL2RendererTest", nullptr, nullptr);
    if (!window) {
        std::cout << "  [NOTICE] Offscreen GL 2.1 context unavailable; skipping GL2 renderer test." << std::endl;
        return 0;
    }

    glfwMakeContextCurrent(window);
    if (!gladLoadGLLoader((GLADloadproc)glfwGetProcAddress)) {
        std::cout << "  [NOTICE] GLAD load failed for GL2; skipping GL2 renderer test." << std::endl;
        glfwDestroyWindow(window);
        return 0;
    }

    TestTriangleScene scene = createTriangleScene();
    Camera camera = createTestCamera();

    {
        std::map<std::string, Image*> images;
        images["test_white_8x8"] = new Image();
        GL2SceneGraphRenderer renderer(images);
        ASSERT_TRUE(images.empty());

        // Visible triangle inside frustum
        renderer.render(scene.root, &camera);
        const IRenderer::RenderStats visible = renderer.getRenderStats();
        ASSERT_TRUE(visible.rendered_nodes == 1);
        ASSERT_TRUE(visible.culled_nodes == 0);
        ASSERT_TRUE(visible.draw_calls == 1);

        // Translate triangle behind camera (camera at z=3 looking -Z)
        scene.trans->matrix = glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, 0.0f, 50.0f));
        renderer.render(scene.root, &camera);
        const IRenderer::RenderStats culled = renderer.getRenderStats();
        ASSERT_TRUE(culled.culled_nodes == 1);
        ASSERT_TRUE(culled.rendered_nodes == 0);
        ASSERT_TRUE(culled.draw_calls == 0);

        // Null-safety guards reset stats cleanly
        renderer.render(nullptr, &camera);
        const IRenderer::RenderStats empty = renderer.getRenderStats();
        ASSERT_TRUE(empty.rendered_nodes == 0);
        ASSERT_TRUE(empty.culled_nodes == 0);
        ASSERT_TRUE(empty.draw_calls == 0);
        renderer.render(scene.root, nullptr);

        // Hierarchical transform stack & sibling isolation regression
        verifyHierarchicalTransformStack(renderer, failures);
    }

    scenegraph::destroy(scene.root);
    glfwMakeContextCurrent(nullptr);
    glfwDestroyWindow(window);
    return failures;
}

int testGL3RendererAndParticles() {
    int failures = 0;

    glfwDefaultWindowHints();
    glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 3);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);

    GLFWwindow* window = glfwCreateWindow(64, 64, "GL3RendererTest", nullptr, nullptr);
    if (!window) {
        std::cout << "  [NOTICE] Offscreen GL 3.3 Core context unavailable; skipping GL3 renderer test." << std::endl;
        return 0;
    }

    glfwMakeContextCurrent(window);
    if (!gladLoadGLLoader((GLADloadproc)glfwGetProcAddress)) {
        std::cout << "  [NOTICE] GLAD load failed for GL3; skipping GL3 renderer test." << std::endl;
        glfwDestroyWindow(window);
        return 0;
    }

    TestTriangleScene scene = createTriangleScene();
    Camera camera = createTestCamera();

    {
        std::map<std::string, Image*> images;
        images["test_white_8x8"] = new Image();
        GL3SceneGraphRenderer renderer(images);
        ASSERT_TRUE(images.empty());

        // Visible triangle inside frustum
        renderer.render(scene.root, &camera);
        const IRenderer::RenderStats visible = renderer.getRenderStats();
        ASSERT_TRUE(visible.rendered_nodes == 1);
        ASSERT_TRUE(visible.culled_nodes == 0);
        ASSERT_TRUE(visible.draw_calls == 1);

        // Translate triangle behind camera (0, 0, 50)
        scene.trans->matrix = glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, 0.0f, 50.0f));
        renderer.render(scene.root, &camera);
        const IRenderer::RenderStats culled = renderer.getRenderStats();
        ASSERT_TRUE(culled.culled_nodes == 1);
        ASSERT_TRUE(culled.rendered_nodes == 0);
        ASSERT_TRUE(culled.draw_calls == 0);

        // Null-safety guards reset stats cleanly
        renderer.render(nullptr, &camera);
        const IRenderer::RenderStats empty = renderer.getRenderStats();
        ASSERT_TRUE(empty.rendered_nodes == 0);
        ASSERT_TRUE(empty.culled_nodes == 0);
        ASSERT_TRUE(empty.draw_calls == 0);
        renderer.render(scene.root, nullptr);

        // Hierarchical transform stack & sibling isolation regression
        verifyHierarchicalTransformStack(renderer, failures);

        // ParticleSystem GL render & cleanup inside active GL3 Core 3.3 context
        ParticleSystem particles;
        particles.init(64);
        particles.emitBurst(glm::vec3(0.0f), glm::vec3(0.0f, 1.0f, 0.0f), 16);
        ASSERT_TRUE(particles.getActiveCount() == 16);
        particles.update(0.016f);
        const glm::mat4 vp = camera.projection_matrix * camera.modelview_matrix;
        particles.render(vp);
        particles.clear();
        ASSERT_TRUE(particles.getActiveCount() == 0);
    }

    // Live Application default-scene visibility regression (T112 + T113)
    {
        Application app;
        ASSERT_TRUE(app.scenegraph_root != nullptr);
        ASSERT_TRUE(app.camera != nullptr);
        app.resize(1200, 800);
        app.cascade_mode_active = true;
        app.max_debris_pool = 250;
        app.cascade_spawn_rate = 1.0f;
        const int initial_body_count = app.getRigidBodyCount();

        for (int i = 0; i < 180; ++i) {
            app.step();
        }

        const int body_count = app.getRigidBodyCount();
        ASSERT_TRUE(body_count >= initial_body_count + 2);
        ASSERT_TRUE(body_count <= 250);

        GL3SceneGraphRenderer app_renderer(app.images);
        ASSERT_TRUE(app.images.empty());
        app.render(&app_renderer);

        const IRenderer::RenderStats app_stats = app_renderer.getRenderStats();
        std::cout << "  [GL3 Application Default Scene] rendered=" << app_stats.rendered_nodes
                  << ", culled=" << app_stats.culled_nodes
                  << ", draw_calls=" << app_stats.draw_calls
                  << ", initial_bodies=" << initial_body_count
                  << ", rigid_bodies=" << body_count << std::endl;
        ASSERT_TRUE(app_stats.rendered_nodes >= 40);
        ASSERT_TRUE(app_stats.culled_nodes <= 5);
    }

    scenegraph::destroy(scene.root);
    glfwMakeContextCurrent(nullptr);
    glfwDestroyWindow(window);
    return failures;
}

} // namespace

int runGLRendererTests() {
    if (!glfwInit()) {
        std::cout << "  [NOTICE] GLFW init unavailable; skipping GL2/GL3 renderer tests." << std::endl;
        return 0;
    }

    int failures = 0;
    failures += testGL2Renderer();
    failures += testGL3RendererAndParticles();

    glfwTerminate();
    return failures;
}
