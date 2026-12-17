#version 300 es

// Cubemap skybox drawn as one full-screen triangle at the far plane (depth test GL_LEQUAL,
// after the opaque geometry). Each corner's view direction comes from the inverse of
// projection * viewRot (viewRot = mat4(mat3(view)), translation stripped on the CPU), so the
// sky stays centred on the camera. A full-screen triangle never crosses the near plane or
// needs clipping, unlike a camera-centred cube; the iOS Simulator's GLES drew such a cube
// as stray triangles.

layout(location = 0) in vec3 vPosition; // clip-space xy of the full-screen triangle

uniform mat4 projection;
uniform mat4 viewRot;

out vec3 texcoord;

void main() {
    // Far-plane point under this pixel; w > 0, so xyz alone is the view direction.
    texcoord = (inverse(projection * viewRot) * vec4(vPosition.xy, 1.0, 1.0)).xyz;
    // z just inside the far plane so cleared depth (1.0) passes GL_LEQUAL on every driver.
    gl_Position = vec4(vPosition.xy, 0.99999, 1.0);
}
