#version 450

// ui_image.frag for a picture with no see-through pixel, drawn as it is: its colours, and
// nothing to mix (the pipeline doesn't blend). Drawn by a CPU, a video's frames are mostly this.

layout(location = 0) in vec2 inUV;
layout(location = 0) out vec4 outColor;

layout(binding = 0) uniform sampler2D texSampler;

void main() {
    outColor = vec4(texture(texSampler, inUV).rgb, 1.0);
}
