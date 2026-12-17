#version 450

// the default shader for textured draws: the texture times the vertex color (see Graphics::setColor()). goes with
// VK_default_v

layout(location = 0) in vec4 fragColor;
layout(location = 1) in vec2 fragTexcoord;

layout(location = 0) out vec4 outColor;

layout(set = 2, binding = 0) uniform sampler2D tex0;

void main() {
    outColor = texture(tex0, fragTexcoord) * fragColor;
}
