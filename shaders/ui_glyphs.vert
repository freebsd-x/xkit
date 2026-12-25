#version 450

// ui_text.vert for many glyphs in one draw: what that takes from push constants for
// each glyph, this takes from a buffer, one entry a glyph (an instance). Drawn by a CPU,
// a draw a glyph cost more than its pixels.

layout(location = 0) in vec4 inColor;
layout(location = 1) in vec4 inRect;   // pos, size
layout(location = 2) in vec4 inUV;     // uv_pos, uv_size

layout(location = 0) out vec2 outUV;
layout(location = 1) flat out vec4 outColor;

layout(push_constant) uniform PushConstants {
    vec2 screen_size;
} pc;

void main() {
    vec2 uv = vec2(
        (gl_VertexIndex == 1 || gl_VertexIndex == 3) ? 1.0 : 0.0,
        (gl_VertexIndex == 2 || gl_VertexIndex == 3) ? 1.0 : 0.0
    );
    outUV = inUV.xy + uv * inUV.zw;
    outColor = inColor;

    vec2 pixel_pos = inRect.xy + uv * inRect.zw;
    vec2 ndc = (pixel_pos / pc.screen_size) * 2.0 - 1.0;

    gl_Position = vec4(ndc, 0.0, 1.0);
}
