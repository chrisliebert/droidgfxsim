// Copyright (C) 2017-2026 Chris Liebert
// Vulkan shadow-map depth pass (same role as the GL3 ShadowMap depth program in shadow_map.cc).
// Rebuild the embedded SPIR-V with tools/compile_vulkan_shaders.sh after editing.
#version 450

layout(set = 0, binding = 0, std140) uniform FrameUBO {
    mat4 proj;            // GL projection pre-multiplied by the GL->Vulkan clip fix-up
    mat4 view;
    vec4 lightPos;        // world-space sun position
    mat4 lightSpace;      // world -> Vulkan light clip space (z in [0,1])
    vec4 lightDirWorld;   // normalized world-space direction towards the sun
    vec4 shadowParams;    // x: 1 when this frame rendered the shadow map, 0 when shadows are off
} ubo;

layout(push_constant, std430) uniform PushConstants {
    mat4 model;
} pc;

layout(location = 0) in vec3 vPosition;

void main() {
    gl_Position = ubo.lightSpace * pc.model * vec4(vPosition, 1.0);
}
