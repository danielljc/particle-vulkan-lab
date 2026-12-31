layout(push_constant) uniform Parameters {
    uint count;
    float progress;
    float density;
    uint columns;
    uint rows;
    float width;
    float height;
    uint indirect;
} frame;

struct Record {
    vec4 data;
    vec4 color;
};

float releaseTime(vec2 uv) {
    return .05 + .43 * (.72 * uv.x + .28 * (1.0 - uv.y));
}

vec4 projectPixel(vec2 pixel) {
    // Positive Vulkan viewport height maps -1 to the top edge.
    return vec4(2.0 * pixel / vec2(frame.width, frame.height) - 1.0, 0, 1);
}

const vec2 corners[4] = vec2[4](vec2(0,0), vec2(1,0), vec2(0,1), vec2(1,1));
