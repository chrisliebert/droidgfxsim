#ifndef _RENDERER_INTERFACE_H_
#define _RENDERER_INTERFACE_H_

namespace scenegraph {
    class Node;
}

class Camera;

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
};

#endif // _RENDERER_INTERFACE_H_
