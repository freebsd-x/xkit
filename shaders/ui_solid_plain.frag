#version 450

// ui_solid.frag for a rectangle with square corners and no shadow: one colour all over, and
// none of that one's distances to work out for each pixel. Drawn by a CPU, a window's
// backgrounds are mostly this. Its arithmetic is ui_solid.frag's, so the pixels are the same.

layout(location = 0) out vec4 outColor;

layout(push_constant) uniform PushConstants {
    vec2 pos;
    vec2 size;
    vec2 screen_size;
    float border_radius;
    float shadow_blur;
    vec4 color;
    float shadow_alpha;
} pc;

void main() {
    float fa = pc.color.a;
    vec3 fr = (pc.color.rgb * pc.color.a) / max(fa, 0.001);
    outColor = vec4(fr, fa);
    if (outColor.a < 0.001) discard;
}
