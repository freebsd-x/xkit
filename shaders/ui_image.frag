#version 450

layout(location = 0) in vec2 inUV;
layout(location = 0) out vec4 outColor;

layout(binding = 0) uniform sampler2D texSampler;

layout(push_constant) uniform PushConstants {
    layout(offset = 40) float opacity;   // after ui_image.vert's
    float premultiplied;                 // its colours, by its alpha
} pc;

void main() {
    outColor = texture(texSampler, inUV);
    if (pc.premultiplied > 0.5 && outColor.a > 0.0) outColor.rgb = min(outColor.rgb / outColor.a, vec3(1.0));
    outColor.a *= pc.opacity;
}