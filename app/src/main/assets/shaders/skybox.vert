#version 300 es

// Cubemap skybox: the unit cube is centred on the camera. Translation is removed
// from the view matrix on the CPU (mat3 of the view), and gl_Position = pos.xyww
// puts every fragment at the far plane (z/w = 0.99999) so the sky only shows where no
// opaque geometry was drawn (depth test GL_LEQUAL).

layout(location = 0) in vec3 vPosition;

uniform mat4 projection;
uniform mat4 viewRot; // mat4(mat3(view)), rotation only

out vec3 texcoord;

void main() {
    texcoord = vPosition;
    vec4 pos = projection * viewRot * vec4(vPosition, 1.0);
    // z just inside the far plane: exactly w gets the whole sky clipped or depth-rejected by
    // some drivers (iOS Simulator's GLES-on-Metal showed only stray triangles).
    gl_Position = vec4(pos.xy, pos.w * 0.99999, pos.w);
}
