#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace particles {
using U32 = std::uint32_t;
constexpr U32 capacity = 50000;
constexpr U32 blockWidth = 128;
constexpr U32 groupCount(U32 n) {
    return n / blockWidth + (n % blockWidth != 0);
}
static_assert(groupCount(capacity) <= blockWidth * 4);
constexpr U32 width = 512;
constexpr U32 height = 320;
constexpr U32 side = 160;

// Corresponds to two vec4 values in GLSL std430. Seeds are immutable per source.
struct alignas(16) Point {
    float x, y, lift, phase;
    std::array<float, 4> rgba;
};
struct alignas(16) Sprite {
    float x, y, radius, opacity;
    std::array<float, 4> rgba;
};
struct Parameters {
    U32 count;
    float progress;
    float density;
    U32 sourceWidth;
    U32 sourceHeight;
    float viewportWidth, viewportHeight;
    U32 indirect;
};
static_assert(sizeof(Point) == 32 && sizeof(Sprite) == 32 && sizeof(Parameters) == 32);
static_assert(offsetof(Point, rgba) == 16 && offsetof(Sprite, rgba) == 16);
static_assert(offsetof(Parameters, sourceHeight) == 16 && offsetof(Parameters, indirect) == 28);

struct Snapshot {
    U32 columns;
    U32 rows;
    std::vector<U32> pixels;
    void validate() const;
};

Snapshot landscape();
Snapshot coverage(U32 percent);
void updateFrame(Parameters &frame, U32 count, float progress, bool indirect);
Parameters parameters(U32 count, float progress, const Snapshot &source, bool indirect);
Point seedAt(U32 id, const Snapshot &source);
Sprite evaluate(const Point &point, const Parameters &frame);
bool visible(const Sprite &sprite, const Parameters &frame);
std::vector<U32> referenceIndices(const Snapshot &source, const Parameters &frame);
} // namespace particles
