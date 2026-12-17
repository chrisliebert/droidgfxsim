// Copyright (C) 2017-2026 Chris Liebert
// Vulkan scene vertex shader. Mirrors the GL3SceneGraphRenderer vertex shader (gl3_renderer.cc).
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
layout(location = 1) in vec3 vNormal;
layout(location = 2) in vec2 vTexCoord;

layout(location = 0) out vec3 fragPos;
layout(location = 1) out vec3 normal;
layout(location = 2) out vec3 worldPos;
layout(location = 3) out vec3 worldNormal;
layout(location = 4) out vec2 texcoord;
layout(location = 5) out vec3 lightPosView;
layout(location = 6) out vec4 fragPosLightSpace;

void main() {
    vec4 wp = pc.model * vec4(vPosition, 1.0);
    mat4 modelView = ubo.view * pc.model;
    gl_Position = ubo.proj * ubo.view * wp;
    fragPos = vec3(modelView * vec4(vPosition, 1.0));
    worldPos = wp.xyz;
    normal = mat3(transpose(inverse(modelView))) * vNormal;
    worldNormal = mat3(pc.model) * vNormal;
    lightPosView = vec3(ubo.view * vec4(ubo.lightPos.xyz, 1.0));
    texcoord = vTexCoord;
    fragPosLightSpace = ubo.lightSpace * wp;
}
