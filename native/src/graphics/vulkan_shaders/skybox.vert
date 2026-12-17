// Copyright (C) 2017-2026 Chris Liebert
// Full-screen-triangle cubemap skybox. Matches GL3 shaders/skybox.vert:
// the triangle corners are OpenGL NDC (y up), the view direction is the far-plane
// point under inverse(projection * viewRot), and the sky is drawn at the far plane
// after opaque geometry (depth compare LESS_OR_EQUAL, depth writes off).
// Vulkan's framebuffer y axis points the other way, so only gl_Position.y is flipped.
// Rebuild the embedded SPIR-V with tools/compile_vulkan_shaders.sh after editing.
#version 450

layout(push_constant) uniform SkyPush {
    mat4 invProjView; // inverse(glProjection * viewRotation), GL convention
} pc;

layout(location = 0) out vec3 texcoord;

void main() {
    vec2 glNdc = vec2(-1.0, -1.0);
    if (gl_VertexIndex == 1) {
        glNdc = vec2(3.0, -1.0);
    } else if (gl_VertexIndex == 2) {
        glNdc = vec2(-1.0, 3.0);
    }
    texcoord = (pc.invProjView * vec4(glNdc, 1.0, 1.0)).xyz;
    gl_Position = vec4(glNdc.x, -glNdc.y, 0.99999, 1.0);
}
