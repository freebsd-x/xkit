#version 450

layout(location = 0) in vec2 inUV;
layout(location = 0) out vec4 outColor;

layout(binding = 0) uniform sampler2D sdfSampler;

// Must match ui_text.vert exactly: color first so the vec4 is 16-byte aligned
// at offset 0 and the following vec2s stay tightly packed (no std430 padding).
layout(push_constant) uniform PushConstants {
    vec4 color;
    vec2 pos;
    vec2 size;
    vec2 screen_size;
    vec2 uv_pos;
    vec2 uv_size;
} pc;

float coverage(vec2 uv, float w) {
    return smoothstep(-w, w, texture(sdfSampler, uv).r - 0.5);
}

void main() {
    if (pc.color.a < 0.0) {
        // A colour emoji: its own colours (premultiplied), as opaque as the text is.
        vec2 ex = dFdx(inUV) * 0.25, ey = dFdy(inUV) * 0.25;
        vec4 c = 0.25 * (texture(sdfSampler, inUV - ex - ey) + texture(sdfSampler, inUV + ex - ey) +
                         texture(sdfSampler, inUV - ex + ey) + texture(sdfSampler, inUV + ex + ey));
        if (c.a < 0.004) discard;
        outColor = vec4(min(c.rgb / c.a, vec3(1.0)), -pc.color.a * c.a);
        return;
    }
    // Anti-alias over about one screen pixel, whatever the glyph's scale. A
    // fixed ±0.05 band was far narrower than a pixel at small sizes (the atlas
    // is 48 px; 13 px text samples it at ~1/4), so a 1 px stroke — the upright
    // of a "+" — vanished depending on where it fell between pixels.
    // The band is worked out from the glyph's scale, not measured between this
    // pixel and its neighbour (fwidth of the sample): fragments are shaded in
    // blocks of 2x2 and a measured slope is the block's, so the same letter came
    // out lighter or darker by where it fell in a block: by its row, odd or even.
    // The atlas's distance goes from 0 to 1 over twice its spread of 4 texels
    // (FontAtlas::kSdfSpread): 1/8 a texel, and a pixel is `texels` of them.
    // The band is one pixel in all, half to each side. Wider, a thin stroke of
    // small text (13 px Korean) never reaches the band's far end and goes pale.
    // Shrunk a lot (small text), one sample per pixel can fall between the
    // texels of a thin stroke and miss it: average four across the pixel, each
    // anti-aliased over its own half pixel.
    vec2 dx = dFdx(inUV), dy = dFdy(inUV);
    float texels = max(length(dx), length(dy)) * float(textureSize(sdfSampler, 0).x);
    float w = max(texels * 0.125 * 0.5, 1e-4);
    float alpha;
    if (texels > 2.0) {
        float hw = w * 0.5;
        alpha = 0.25 * (coverage(inUV + 0.25 * (-dx - dy), hw) + coverage(inUV + 0.25 * (dx - dy), hw) +
                        coverage(inUV + 0.25 * (-dx + dy), hw) + coverage(inUV + 0.25 * (dx + dy), hw));
    } else {
        alpha = coverage(inUV, w);
    }
    if (alpha < 0.01) discard;
    outColor = vec4(pc.color.rgb, pc.color.a * alpha);
}