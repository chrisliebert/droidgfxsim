#include "test_helpers.h"
#include "common/asset_manager.hpp"
#include "graphics/wavefront_factory.h"

#include <cmath>
#include <glm/gtc/matrix_transform.hpp>

namespace {

size_t countGeometryNodes(const scenegraph::Node* node, bool& all_valid_bounds, size_t& nonzero_transforms) {
    if (!node) return 0;
    size_t count = 0;
    if (const auto* trans = dynamic_cast<const scenegraph::TransformNode*>(node)) {
        if (std::abs(trans->matrix[3].x) > 1e-3f ||
            std::abs(trans->matrix[3].y) > 1e-3f ||
            std::abs(trans->matrix[3].z) > 1e-3f) {
            nonzero_transforms++;
        }
    }
    if (const auto* geom = dynamic_cast<const scenegraph::GeometryNode*>(node)) {
        count++;
        const bool centered = std::abs(geom->center[0]) < 1e-4f &&
                              std::abs(geom->center[1]) < 1e-4f &&
                              std::abs(geom->center[2]) < 1e-4f;
        if (geom->vertex_data.empty() || geom->index_data.empty() || geom->radius <= 0.0f || !centered) {
            all_valid_bounds = false;
        }
    }
    for (const auto* child : node->children) {
        count += countGeometryNodes(child, all_valid_bounds, nonzero_transforms);
    }
    return count;
}

} // namespace

int runWavefrontTests() {
    int failures = 0;

    AssetManager mgr;

    // Test 1: Load test.obj and verify geometry nodes + locally centered Welzl bounding spheres
    {
        WavefrontSceneGraphFactory factory;
        bool loaded = factory.addWavefront("test.obj", glm::mat4(1.0f), &mgr);
        ASSERT_TRUE(loaded);
        if (!loaded) {
            return failures;
        }

        scenegraph::Node* root = factory.build();
        ASSERT_TRUE(root != nullptr);
        if (!root) {
            return failures;
        }

        ASSERT_FALSE(root->children.empty());
        bool all_valid_bounds = true;
        size_t nonzero_transforms = 0;
        size_t geom_count = countGeometryNodes(root, all_valid_bounds, nonzero_transforms);
        ASSERT_TRUE(geom_count > 0);
        ASSERT_TRUE(all_valid_bounds);

        scenegraph::destroy(root);
    }

    // Test 2: Non-identity transform and real models.obj multi-material ingestion
    {
        WavefrontSceneGraphFactory factory;
        glm::mat4 xform = glm::translate(glm::mat4(1.0f), glm::vec3(5.0f, 0.0f, -2.0f));
        bool loaded = factory.addWavefront("models.obj", xform, &mgr);
        ASSERT_TRUE(loaded);
        if (loaded) {
            ASSERT_FALSE(factory.textures.empty());
            ASSERT_FALSE(factory.wavefront_files.empty());

            scenegraph::Node* root = factory.build();
            ASSERT_TRUE(root != nullptr);
            if (root) {
                ASSERT_FALSE(root->children.empty());
                bool all_valid_bounds = true;
                size_t nonzero_transforms = 0;
                size_t geom_count = countGeometryNodes(root, all_valid_bounds, nonzero_transforms);
                ASSERT_TRUE(geom_count > 0);
                ASSERT_TRUE(all_valid_bounds);
                ASSERT_TRUE(nonzero_transforms > 0);
                scenegraph::destroy(root);
            }
        }
    }

    // Test 3: Negative safety tests (missing OBJ, path traversal, and null inputs)
    {
        WavefrontSceneGraphFactory missing_factory;
        ASSERT_FALSE(missing_factory.addWavefront("nonexistent_model_xyz.obj", glm::mat4(1.0f), &mgr));

        WavefrontSceneGraphFactory traversal_factory;
        ASSERT_FALSE(traversal_factory.addWavefront("../test.obj", glm::mat4(1.0f), &mgr));

        WavefrontSceneGraphFactory null_factory;
        ASSERT_FALSE(null_factory.addWavefront(nullptr, glm::mat4(1.0f), &mgr));
        ASSERT_FALSE(null_factory.addWavefront("test.obj", glm::mat4(1.0f), nullptr));
    }

    return failures;
}
