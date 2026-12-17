#version 450

// the default shader for draws without a texture: the vertex color as it is (see Graphics::setColor()). goes with
// VK_default_v

layout(location = 0) in vec4 fragColor;

layout(location = 0) out vec4 outColor;

void main() {
    outColor = fragColor;
}
