#version 450

layout(location = 0) in vec3 inPos;
layout(location = 1) in vec4 inCol;
layout(location = 2) in vec2 inTex;

layout(location = 0) out vec2 tex_coord;

layout(set = 1, binding = 0) uniform VertexUniforms {
    mat4 mvp;
    float unclipRadius;  // the baked body radius, to draw it unclipped (0 keeps it clipped)
} vu;

void main() {
    // inPos.z: how much longer the offset in inTex gets unclipped
    float grow = vu.unclipRadius > 0.0 ? inPos.z : 0.0;
    gl_Position = vu.mvp * vec4(inPos.xy + inTex * (grow * vu.unclipRadius), 0.0, 1.0);
    tex_coord = inTex * (1.0 + grow);
}
