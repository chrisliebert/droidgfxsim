#version 300 es
precision mediump float;

in vec3 texcoord;
uniform samplerCube skybox;
out vec4 color;

void main() {
    color = vec4(texture(skybox, texcoord).rgb, 1.0);
}
