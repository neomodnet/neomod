#version 450

// text with an outline and/or a shadow, see TextFX. goes with VK_default_v
// the text color is the vertex color, so that the uniforms are the same for all text a font draws in one style, which
// lets the draws be batched

layout(location = 0) in vec4 fragColor;
layout(location = 1) in vec2 fragTexcoord;

layout(location = 0) out vec4 outColor;

// a = coverage, r = outline at the thickness for the DPI of the font, g = outline at the maximum thickness
// (color glyphs have their color in rgb instead)
layout(set = 2, binding = 0) uniform sampler2D tex0;

layout(std140, set = 3, binding = 0) uniform TextParams {
    vec4 col_shadow;  // shadow color, times the text alpha; a=0 disables
    vec4 col_outline; // outline color, times the text alpha; a=0 disables
    vec4 shadow_uv;   // xy = shadow UV offset, zw = soft shadow spread UV
    vec4 params;      // x = outline thickness from r (0) to g (1), y = color glyph flag, zw = their outline UV radius
} fu;

void main() {
    vec4 texSample = texture(tex0, fragTexcoord);
    float textA = texSample.a;
    bool isColor = fu.params.y > 0.5;

    // shadow (always uses alpha only; shadow is a solid-color effect)
    float shadowA = 0.0;
    if (fu.col_shadow.a > 0.0) {
        vec2 shadowCenter = fragTexcoord - fu.shadow_uv.xy;

        if (fu.shadow_uv.z > 0.0) {
            // soft shadow: 5-tap diamond kernel
            vec2 spread = fu.shadow_uv.zw;
            shadowA  = texture(tex0, shadowCenter).a                        * 0.4;
            shadowA += texture(tex0, shadowCenter + vec2(spread.x, 0.0)).a  * 0.15;
            shadowA += texture(tex0, shadowCenter - vec2(spread.x, 0.0)).a  * 0.15;
            shadowA += texture(tex0, shadowCenter + vec2(0.0, spread.y)).a  * 0.15;
            shadowA += texture(tex0, shadowCenter - vec2(0.0, spread.y)).a  * 0.15;
        } else {
            // hard shadow: single sample
            shadowA = texture(tex0, shadowCenter).a;
        }
    }

    float outlineA = 0.0;
    if (fu.col_outline.a > 0.0) {
        if (isColor) {
            // max of 8 taps on a circle, like McFontImpl::renderGlyphWithOutline() does for the other glyphs
            vec2 ox = vec2(fu.params.z, 0.0);
            vec2 oy = vec2(0.0, fu.params.w);
            vec2 dx = ox * 0.7071;
            vec2 dy = oy * 0.7071;
            outlineA = max(outlineA, texture(tex0, fragTexcoord + ox).a);
            outlineA = max(outlineA, texture(tex0, fragTexcoord - ox).a);
            outlineA = max(outlineA, texture(tex0, fragTexcoord + oy).a);
            outlineA = max(outlineA, texture(tex0, fragTexcoord - oy).a);
            outlineA = max(outlineA, texture(tex0, fragTexcoord + dx + dy).a);
            outlineA = max(outlineA, texture(tex0, fragTexcoord + dx - dy).a);
            outlineA = max(outlineA, texture(tex0, fragTexcoord - dx + dy).a);
            outlineA = max(outlineA, texture(tex0, fragTexcoord - dx - dy).a);
        } else {
            outlineA = mix(texSample.r, texSample.g, fu.params.x);
        }
    }

    // composite back-to-front: outline -> shadow -> text (premultiplied alpha)
    // for color glyphs (emoji): use texture RGB directly
    // for alpha-only glyphs (text): use the vertex color
    vec3 textRGB = isColor ? texSample.rgb : fragColor.rgb;

    float oA = outlineA * fu.col_outline.a * fragColor.a;
    vec4 result = vec4(fu.col_outline.rgb * oA, oA);

    float sA = shadowA * fu.col_shadow.a * fragColor.a;
    result = vec4(fu.col_shadow.rgb * sA, sA) + result * (1.0 - sA);

    float tA = textA * fragColor.a;
    result = vec4(textRGB * tA, tA) + result * (1.0 - tA);

    // un-premultiply for standard alpha blending
    outColor = (result.a > 0.0) ? vec4(result.rgb / result.a, result.a) : vec4(0.0);
}
