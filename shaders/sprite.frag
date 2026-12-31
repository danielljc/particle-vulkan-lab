#version 450
layout(location=0) in vec2 uv;
layout(location=1) in vec4 color;
layout(location=0) out vec4 outColor;
void main() {
    float a = color.a * (1.0 - smoothstep(.25,1.0,dot(uv,uv)));
    outColor = vec4(color.rgb*a,a);
}
