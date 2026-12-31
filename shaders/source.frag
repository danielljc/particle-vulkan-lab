#version 450
#extension GL_GOOGLE_include_directive : require
#include "model.glsl"
layout(location=0) in vec2 uv;
layout(location=0) out vec4 outColor;
layout(std430,binding=0) readonly buffer Source { uint pixels[]; };
void main() {
    uvec2 dims = uvec2(frame.columns, frame.rows);
    uvec2 p = min(uvec2(clamp(uv,0.0,1.0) * vec2(dims)), dims-1);
    vec4 color = unpackUnorm4x8(pixels[p.y * frame.columns + p.x]);
    float alpha = color.a * (1.0 - smoothstep(0.0,.10,(frame.progress-releaseTime(uv))*2.0));
    outColor = vec4(color.rgb*alpha,alpha);
}
