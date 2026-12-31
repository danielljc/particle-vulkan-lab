#version 450
#extension GL_GOOGLE_include_directive : require
#include "model.glsl"
layout(location=0) out vec2 uv;
void main() {
    uv = corners[gl_VertexIndex];
    gl_Position = projectPixel(vec2(112,88) + 160.0 * uv);
}
