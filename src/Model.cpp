#include "Model.hpp"
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace particles {
namespace {
U32 mixBits(U32 value) {
    value ^= value >> 16;
    value *= 0x7feb352du;
    value ^= value >> 15;
    value *= 0x846ca68bu;
    return value ^ (value >> 16);
}
float fraction(U32 index) {
    return float(mixBits(index) >> 8) / 16777216.f;
}
float unit(float x) {
    return std::clamp(x, 0.f, 1.f);
}
float smooth(float x) {
    const auto t = unit(x);
    return t * t * (3.f - 2.f * t);
}
U32 pack(float r, float g, float b, float a) {
    auto byte = [](float x) { return U32(std::lround(unit(x) * 255)); };
    return byte(r) | (byte(g) << 8) | (byte(b) << 16) | (byte(a) << 24);
}
} // namespace

void Snapshot::validate() const {
    if (!columns || !rows || columns > 4096 || rows > 4096 ||
        pixels.size() != size_t(columns) * rows) {
        throw std::invalid_argument("snapshot dimensions or RGBA data invalid");
    }
}

Snapshot landscape() {
    Snapshot image{side, side, std::vector<U32>(side * side)};
    for (U32 y = 0; y < side; ++y) {
        for (U32 x = 0; x < side; ++x) {
            const float u = (x + .5f) / side, v = (y + .5f) / side;
            const float dx = std::max(std::abs(u - .5f) - .36f, 0.f);
            const float dy = std::max(std::abs(v - .5f) - .36f, 0.f);
            float alpha = unit((.14f - std::hypot(dx, dy)) * side + .5f);
            std::array<float, 3> c{.27f + .60f * v, .31f + .28f * v, .64f + .07f * v};
            if (std::hypot(u - .70f, v - .31f) < .13f) {
                c = {1.f, .83f, .57f};
            }
            if (v > .63f + .12f * std::sin(6.f * u + .2f)) {
                c = {.77f, .50f, .60f};
            }
            if (v > .72f + .14f * std::sin(6.8f * u + 2.1f)) {
                c = {.39f, .35f, .56f};
            }
            if (v > .86f + .07f * std::sin(7.f * u + 3.f)) {
                c = {.20f, .23f, .39f};
            }
            image.pixels[y * side + x] = pack(c[0], c[1], c[2], alpha);
        }
    }
    return image;
}

Snapshot coverage(U32 percent) {
    if (percent > 100) {
        throw std::invalid_argument("invalid coverage");
    }
    Snapshot image{100, 100, std::vector<U32>(10000)};
    for (U32 i = 0; i < 10000; ++i) {
        const U32 alpha = (i * 37 + (i / 100) * 11) % 100 < percent ? 255 : 0;
        image.pixels[i] =
            (i & 255) | (((17 * i) & 255) << 8) | (((73 * i) & 255) << 16) | (alpha << 24);
    }
    return image;
}

void updateFrame(Parameters &frame, U32 count, float progress, bool indirect) {
    if (count > capacity || !std::isfinite(progress) || progress < 0 || progress > 1) {
        throw std::invalid_argument("particle count or clock outside supported range");
    }
    const float density = std::min(2.4f, std::sqrt(20000.f / std::max(1u, count)));
    frame.count = count;
    frame.progress = progress;
    frame.density = density;
    frame.indirect = U32(indirect);
}

Parameters parameters(U32 count, float progress, const Snapshot &source, bool indirect) {
    source.validate();
    Parameters frame{};
    frame.sourceWidth = source.columns;
    frame.sourceHeight = source.rows;
    frame.viewportWidth = width;
    frame.viewportHeight = height;
    updateFrame(frame, count, progress, indirect);
    return frame;
}

Point seedAt(U32 i, const Snapshot &source) {
    Point p{fraction(4 * i),
            fraction(4 * i + 1),
            fraction(4 * i + 2),
            6.283185f * fraction(4 * i + 3),
            {}};
    const auto value =
        source.pixels.at(U32(p.y * source.rows) * source.columns + U32(p.x * source.columns));
    for (U32 k = 0; k < 4; ++k) {
        p.rgba[k] = float((value >> (8 * k)) & 255) / 255.f;
    }
    return p;
}

Sprite evaluate(const Point &p, const Parameters &frame) {
    const auto release = .05f + .43f * (.72f * p.x + .28f * (1.f - p.y));
    const auto t = unit((frame.progress - release) * 2);
    const auto wave = std::sin(t * 6.28f + p.phase) - std::sin(p.phase);
    const auto dx = (.72f + p.lift * .72f) * t * t + .11f * t * wave;
    const auto dy = -(.12f + .50f * p.lift) * t + .13f * t * wave;
    const auto alpha = p.rgba[3] * smooth(t / .10f) * (1 - smooth((t - .30f) / .70f));
    return {112 + side * (p.x + dx), 88 + side * (p.y + dy),
            (.70f + .85f * p.lift) * (1 - .35f * t) * frame.density, alpha, p.rgba};
}

bool visible(const Sprite &s, const Parameters &f) {
    return s.opacity > 0 && s.x + s.radius > 0 && s.y + s.radius > 0 &&
           s.x - s.radius < f.viewportWidth && s.y - s.radius < f.viewportHeight;
}
std::vector<U32> referenceIndices(const Snapshot &source, const Parameters &frame) {
    std::vector<U32> result;
    for (U32 i = 0; i < frame.count; ++i) {
        if (visible(evaluate(seedAt(i, source), frame), frame)) {
            result.push_back(i);
        }
    }
    return result;
}
} // namespace particles
