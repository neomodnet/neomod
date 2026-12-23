#version 450

// text without effects. goes with VK_default_v
// the texture only has the coverage of a glyph in its alpha, the other channels are for VK_textfx_f

layout(location = 0) in vec4 fragColor;
layout(location = 1) in vec2 fragTexcoord;

layout(location = 0) out vec4 outColor;

layout(set = 2, binding = 0) uniform sampler2D tex0;

void main() {
    outColor = vec4(fragColor.rgb, fragColor.a * texture(tex0, fragTexcoord).a);
}
