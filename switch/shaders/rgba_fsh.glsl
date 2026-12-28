#version 460

layout (location = 0) in vec2 vUv;
layout (location = 0) out vec4 outColor;

layout (binding = 0) uniform sampler2D tex0;

layout (std140, binding = 0) uniform RgbaParams {
    vec4 uvScale;  // xy = visible UV scale (visW/texW, visH/texH), z = opacity (0..1), w = unused
} u;

void main() {
    vec2 uv = clamp(vUv, 0.0, 1.0) * u.uvScale.xy;
    vec4 c = texture(tex0, uv);
    outColor = vec4(c.rgb, c.a * u.uvScale.z);
}
