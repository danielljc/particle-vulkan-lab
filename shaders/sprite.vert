#version 450
#extension GL_GOOGLE_include_directive : require
#include "model.glsl"
layout(std430,binding=0) readonly buffer Sprites { Record sprites[]; };
layout(std430,binding=1) readonly buffer Indices { uint indices[]; };
layout(location=0) out vec2 uv;
layout(location=1) out vec4 color;
void main() {
    uint i = uint(gl_InstanceIndex);
    if (frame.indirect != 0) i = indices[i];
    Record s = sprites[i];
    uv = 2.0 * corners[gl_VertexIndex] - 1.0;
    color = vec4(s.color.rgb,s.data.w);
    gl_Position = projectPixel(s.data.xy + s.data.z * uv);
}
