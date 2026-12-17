// Copyright (C) 2017-2026 Chris Liebert
// Samples the scene cubemap. Matches GL3 shaders/skybox.frag (no fog, opaque alpha).
// Rebuild the embedded SPIR-V with tools/compile_vulkan_shaders.sh after editing.
#version 450

layout(location = 0) in vec3 texcoord;
layout(set = 0, binding = 0) uniform samplerCube skybox;
layout(location = 0) out vec4 color;

void main() {
    color = vec4(texture(skybox, texcoord).rgb, 1.0);
}
