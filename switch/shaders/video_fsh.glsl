#version 460

// Hardware-accelerated YUV -> RGB fragment shader for Switch (deko3d).
// Supports:
//   mode 0.0: NV12    (plane0 = R8 Y, plane1 = RG8 UV) — NVTEGRA zero-copy & SW NV12
//   mode 1.0: YUV420P (plane0 = R8 Y, plane1 = R8 U, plane2 = R8 V)
//   mode 2.0: NV21    (plane0 = R8 Y, plane1 = RG8 VU)
// Note: never call textureSize() here (uam issue #40 returns bogus values on hardware).

layout (location = 0) in vec2 vUv;
layout (location = 0) out vec4 outColor;

layout (binding = 0) uniform sampler2D plane0;
layout (binding = 1) uniform sampler2D plane1;
layout (binding = 2) uniform sampler2D plane2;

layout (std140, binding = 0) uniform VideoParams {
    mat3 yuvmat;      // col0, col1, col2 (each padded to vec4)
    vec4 offsetMode;  // xyz = YUV offset, w = 0(NV12) / 1(YUV420P) / 2(NV21)
    vec4 uvRect;      // xy = origin offset, zw = visible luma UV scale (visW/lumaW, visH/lumaH)
    vec4 sharpData;   // x = unsharp strength, y = overshoot clamp, zw = one luma texel in UV
    vec4 chromaData;  // xy = max chroma UV (clamped half-texel inside), zw = visible chroma UV scale
} u;

void main() {
    vec2 baseUv = clamp(vUv, 0.0, 1.0);
    vec2 uv = baseUv * u.uvRect.zw + u.uvRect.xy;

    vec2 px = u.sharpData.zw;
    vec2 lmax = max(vec2(0.0), u.uvRect.zw - 0.5 * px);
    vec2 luv = clamp(uv, vec2(0.0), lmax);

    float y = texture(plane0, luv).r;
    if (u.sharpData.x > 0.0) {
        float yl = texture(plane0, clamp(luv - vec2(px.x, 0.0), vec2(0.0), lmax)).r;
        float yr = texture(plane0, clamp(luv + vec2(px.x, 0.0), vec2(0.0), lmax)).r;
        float yu = texture(plane0, clamp(luv - vec2(0.0, px.y), vec2(0.0), lmax)).r;
        float yd = texture(plane0, clamp(luv + vec2(0.0, px.y), vec2(0.0), lmax)).r;
        float avg = 0.25 * (yl + yr + yu + yd);
        float lo = min(y, min(min(yl, yr), min(yu, yd)));
        float hi = max(y, max(max(yl, yr), max(yu, yd)));
        y = clamp(y + (y - avg) * u.sharpData.x,
                  max(0.0, lo - u.sharpData.y),
                  min(1.0, hi + u.sharpData.y));
    }

    vec2 cuv = clamp(baseUv * u.chromaData.zw + u.uvRect.xy, vec2(0.0), max(vec2(0.0), u.chromaData.xy));
    float cb;
    float cr;
    if (u.offsetMode.w < 0.5) {
        vec2 cc = texture(plane1, cuv).rg;
        cb = cc.r;
        cr = cc.g;
    } else if (u.offsetMode.w < 1.5) {
        cb = texture(plane1, cuv).r;
        cr = texture(plane2, cuv).r;
    } else {
        vec2 cc = texture(plane1, cuv).rg;
        cb = cc.g;
        cr = cc.r;
    }

    vec3 yuv = vec3(y, cb, cr) - u.offsetMode.xyz;
    vec3 rgb = u.yuvmat * yuv;
    outColor = vec4(clamp(rgb, 0.0, 1.0), 1.0);
}
