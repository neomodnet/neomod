#version 450

layout(location = 0) in vec4 fragColor;
layout(location = 1) in vec2 fragTexcoord;

layout(location = 0) out vec4 outColor;

layout(set = 2, binding = 0) uniform sampler2D tex0;

layout(set = 3, binding = 0) uniform FragUniforms {
    vec4 misc; // x = texturing enabled, y = unused, z = colorless vao (use col instead of vertex color), w = unused
    vec4 col;  // global color (m_color)
} fu;

void main() {
    if (fu.misc.x > 0.5) {
        outColor = texture(tex0, fragTexcoord) * fu.col * fragColor;
    } else {
        outColor = (fu.misc.z > 0.5) ? fu.col : fragColor;
    }
}
