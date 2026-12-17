// Copyright (C) 2017-2026 Chris Liebert
// Vulkan scene fragment shader. Mirrors the GL3SceneGraphRenderer fragment shader (gl3_renderer.cc):
// hemisphere sky/earth ambient, sun diffuse + Blinn-Phong specular, 16-tap Poisson PCF directional
// shadows, sampled diffuseTexture, worldPos.xz micro-grain and horizon fog.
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

layout(set = 0, binding = 1) uniform sampler2D diffuseTexture;
layout(set = 1, binding = 0) uniform sampler2D shadowMap;

layout(location = 0) in vec3 fragPos;
layout(location = 1) in vec3 normal;
layout(location = 2) in vec3 worldPos;
layout(location = 3) in vec3 worldNormal;
layout(location = 4) in vec2 texcoord;
layout(location = 5) in vec3 lightPosView;
layout(location = 6) in vec4 fragPosLightSpace;

layout(location = 0) out vec4 color;

// Specialization constant: VulkanRenderer builds one scene pipeline with shadows compiled in and
// one without, and binds the latter when shadows are toggled off, so the PCF loop costs nothing
// then (some drivers, e.g. llvmpipe, would otherwise still run it under a uniform branch).
layout(constant_id = 0) const bool kShadowsCompiledIn = true;

// 16-tap Poisson-disk PCF, from sdlgl3-wavefront shaders/shadow_mapping.frag
const vec2 poissonDisk[16] = vec2[](
    vec2(-0.94201624, -0.39906216), vec2( 0.94558609, -0.76890725),
    vec2(-0.09418410, -0.92938870), vec2( 0.34495938,  0.29387760),
    vec2(-0.91588581,  0.45771432), vec2(-0.81544232, -0.87912464),
    vec2(-0.38277543,  0.27676845), vec2( 0.97484398,  0.75648379),
    vec2( 0.44323325, -0.97511554), vec2( 0.53742981, -0.47373420),
    vec2(-0.26496911, -0.41893023), vec2( 0.79197514,  0.19090188),
    vec2(-0.24188840,  0.99706507), vec2(-0.81409955,  0.91437590),
    vec2( 0.19984126,  0.78641367), vec2( 0.14383161, -0.14100790));

float shadowCalculation(vec3 wNorm) {
    // lightSpace already maps to Vulkan clip space: x,y in [-1,1] (y down), z in [0,1].
    vec3 p = fragPosLightSpace.xyz / fragPosLightSpace.w;
    vec2 uv = p.xy * 0.5 + 0.5;
    // Outside the light box: unshadowed.
    if (uv.x < 0.0 || uv.x > 1.0 || uv.y < 0.0 || uv.y > 1.0 || p.z < 0.0 || p.z > 1.0) return 0.0;
    float bias = max(0.0015 * (1.0 - max(dot(wNorm, ubo.lightDirWorld.xyz), 0.0)), 0.00035);
    vec2 texelSize = 1.0 / vec2(textureSize(shadowMap, 0));
    float shadow = 0.0;
    for (int i = 0; i < 16; ++i) {
        float pcfDepth = texture(shadowMap, uv + poissonDisk[i] * texelSize * 2.0).r;
        shadow += (p.z - bias > pcfDepth) ? 1.0 : 0.0;
    }
    return shadow / 16.0;
}

float hash21(vec2 p) {
    p = fract(p * vec2(123.34, 456.21));
    p += dot(p, p + 45.32);
    return fract(p.x * p.y);
}

float valueNoise(vec2 p) {
    vec2 i = floor(p);
    vec2 f = fract(p);
    vec2 u = f * f * (3.0 - 2.0 * f);
    float a = hash21(i);
    float b = hash21(i + vec2(1.0, 0.0));
    float c = hash21(i + vec2(0.0, 1.0));
    float d = hash21(i + vec2(1.0, 1.0));
    return mix(mix(a, b, u.x), mix(c, d, u.x), u.y);
}

void main() {
    // Hemisphere sky/earth ambient
    vec3 wNorm = (dot(worldNormal, worldNormal) > 0.0001) ? normalize(worldNormal) : vec3(0.0, 1.0, 0.0);
    vec3 hemiAmbient = mix(vec3(0.32, 0.28, 0.24), vec3(0.58, 0.72, 0.88),
        clamp(wNorm.y * 0.5 + 0.5, 0.0, 1.0)) * 0.42;

    // Sun key light (diffuse + subtle Blinn-Phong specular)
    vec3 lightColor = vec3(1.0, 0.97, 0.91);
    vec3 norm = (dot(normal, normal) > 0.0001) ? normalize(normal) : vec3(0.0, 0.0, 1.0);
    vec3 lightDir = normalize(lightPosView - fragPos);
    float diff = max(dot(norm, lightDir), 0.0);
    vec3 diffuse = diff * lightColor;

    vec3 viewDir = normalize(-fragPos);
    vec3 halfwayDir = normalize(lightDir + viewDir);
    float spec = pow(max(dot(norm, halfwayDir), 0.0), 32.0);
    vec3 specular = 0.18 * spec * lightColor;

    // Shadowed fragments keep only the hemisphere ambient.
    float shadow = 0.0;
    if (kShadowsCompiledIn && ubo.shadowParams.x > 0.5) {
        shadow = shadowCalculation(wNorm);
    }
    vec3 result = hemiAmbient + (1.0 - shadow) * (diffuse + specular);
    vec4 texColor = texture(diffuseTexture, texcoord);

    // Multi-scale world-space micro-grain modulation faded over distance
    float dist = length(fragPos);
    float microMod = 1.0;
    if (dist < 42.0) {
        float nCoarse = valueNoise(worldPos.xz * 2.0);
        float nFine = valueNoise(worldPos.xz * 8.333 + vec2(17.3, 9.1));
        float grain = 0.60 * nCoarse + 0.40 * nFine;
        float detailFade = 1.0 - smoothstep(10.0, 42.0, dist);
        microMod = mix(1.0, 0.90 + 0.20 * grain, detailFade);
    }

    vec3 litColor = (texColor.rgb * microMod) * result;
    float fogFactor = smoothstep(48.0, 120.0, dist);
    vec3 fogColor = vec3(0.55, 0.68, 0.82);
    color = vec4(mix(litColor, fogColor, fogFactor), texColor.a);
}
