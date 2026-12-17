#ifndef _RENDERER_INTERFACE_H_
#define _RENDERER_INTERFACE_H_

#include <map>
#include <string>

namespace scenegraph {
    class Node;
}

class Camera;
class AssetManager;
typedef struct Image Image;

class IRenderer {
public:
    struct RenderStats {
        int rendered_nodes = 0;
        int culled_nodes = 0;
        int draw_calls = 0;
    };

    virtual ~IRenderer() = default;
    virtual void render(scenegraph::Node* node, Camera* camera) = 0;
    virtual RenderStats getRenderStats() const { return {}; }
    // Directory (relative to the assets root) holding cubemap faces px/nx/py/ny/pz/nz (.jpg/.png).
    // Empty disables the skybox (clear colour shows). The GL3 renderer and the Vulkan renderer implement this.
    virtual void setSkyboxDirectory(const std::string& dir) { (void)dir; }
    // Asset manager used to read skybox faces (Android needs the app's AAssetManager-backed instance).
    virtual void setSkyboxAssetManager(AssetManager* mgr) { (void)mgr; }
    // Called after the scene graph has been replaced (scene preset switch). Renderers that cache GPU
    // buffers by scene-node pointer must drop those caches, because freed node addresses get reused by
    // the new scene. Newly loaded material images are passed in so missing textures can be uploaded.
    virtual void onSceneReloaded(std::map<std::string, Image*>& images) { (void)images; }
};

#endif // _RENDERER_INTERFACE_H_
