#include "Renderer.hpp"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <sstream>

using namespace particles;
namespace fs = std::filesystem;

namespace {
using Image = std::vector<std::uint8_t>;
Image copyImage(const Renderer &renderer) {
    const auto pixels = renderer.pixels();
    return Image(pixels.begin(), pixels.end());
}

void validateStates(const Renderer &renderer, const Snapshot &snapshot, const Parameters &frame) {
    auto states = renderer.states();
    auto selected = renderer.selected();
    size_t active = 0;
    float maxError = 0;
    for (U32 i = 0; i < frame.count; ++i) {
        const auto expected = evaluate(seedAt(i, snapshot), frame);
        const auto &actual = states[i];
        const float error =
            std::max(std::abs(expected.x - actual.x), std::abs(expected.y - actual.y));
        require(std::isfinite(actual.x) && std::isfinite(actual.y) && error < .01f &&
                    std::abs(actual.opacity - expected.opacity) < .0001f &&
                    std::abs(actual.radius - expected.radius) < .0001f,
                "state diverged from CPU oracle");
        maxError = std::max(maxError, error);
        for (unsigned k = 0; k < 4; ++k) {
            require(std::abs(actual.rgba[k] - expected.rgba[k]) < .0001f,
                    "captured colour mismatch");
        }
        if (visible(actual, frame)) {
            require(active < selected.size() && selected[active] == i,
                    "selection changed paint order");
            ++active;
        }
    }
    require(active == selected.size(), "selection count mismatch");
    if (frame.count == capacity && frame.progress == .49f) {
        std::cout << "state_check=" << frame.count << " active=" << active
                  << " max_error_px=" << maxError << '\n';
    }
}

void checkFrame(Renderer &renderer, const Snapshot &source, U32 count, float t) {
    const auto params = parameters(count, t, source, true);
    renderer.render(count, t, false);
    const auto direct = copyImage(renderer);
    renderer.render(count, t, true);
    require(std::equal(direct.begin(), direct.end(), renderer.pixels().begin()),
            "indirect draw changed RGBA");
    validateStates(renderer, source, params);
    if (t == 0 || t == 1 || !count) {
        require(renderer.selected().empty(), "stale indirect count");
    }
}

void verify(Renderer &renderer) {
    checkClipping();
    std::cout << "PASS ordered quad clipping (7 x 1025)\n";
    auto image = landscape();
    renderer.reset(image);
    for (auto count : {1u, 127u, 128u, 129u, 511u, 512u, 513u, 2000u, 49999u, capacity, 0u}) {
        checkFrame(renderer, image, count, .49f);
    }
    for (auto t : {0.f, .125f, .375f, .625f, .875f, 1.f}) {
        checkFrame(renderer, image, capacity, t);
        size_t ink = 0;
        auto pixels = renderer.pixels();
        for (size_t i = 0; i < pixels.size(); i += 4) {
            require(pixels[i + 3] == 255, "incorrect alpha over opaque background");
            if (pixels[i] != 12 || pixels[i + 1] != 18 || pixels[i + 2] != 32) {
                ++ink;
            }
        }
        if (t == 0) {
            require(ink > side * side * 9 / 10, "missing initial thumbnail");
        }
        if (t == 1) {
            require(!ink, "residual pixels on last frame");
        }
    }
    for (auto percent : {100u, 0u, 10u, 50u, 90u}) {
        auto sample = coverage(percent);
        renderer.reset(sample);
        checkFrame(renderer, sample, capacity, .49f);
        auto expected = referenceIndices(sample, parameters(capacity, .49f, sample, true));
        const auto indices = renderer.selected();
        require(std::equal(indices.begin(), indices.end(), expected.begin(), expected.end()),
                "GPU selection disagrees with independent CPU indices");
        if (percent == 100) {
            require(indices.size() == capacity, "opaque stress count");
            for (const auto &s : renderer.states()) {
                require(s.opacity > 0 && s.x >= 0 && s.x < width && s.y >= 0 && s.y < height,
                        "stress instance not active and in viewport");
            }
        }
    }
    renderer.reset(image);
    renderer.render(capacity, .4f, true);
    const auto before = copyImage(renderer);
    bool rejected = false;
    try {
        renderer.reset({1, 1, {}});
    } catch (const std::invalid_argument &) {
        rejected = true;
    }
    require(rejected, "malformed snapshot accepted");
    renderer.render(capacity, .4f, true);
    require(before == copyImage(renderer), "failed reset corrupted active snapshot");
    std::cout << "PASS 22 paired frames, 50000 active instances, replacement and terminal clear\n";
}

std::ofstream output(const fs::path &path) {
    std::ofstream file;
    file.exceptions(std::ios::failbit | std::ios::badbit);
    file.open(path, std::ios::binary);
    return file;
}

void dumpFrame(const fs::path &dir, int index, const Renderer &renderer) {
    std::ostringstream name;
    name << std::setfill('0') << std::setw(2) << index << ".ppm";
    const auto pixels = renderer.pixels();
    auto file = output(dir / name.str());
    file << "P6\n" << width << ' ' << height << "\n255\n";
    std::vector<char> row(width * 3);
    for (U32 y = 0; y < height; ++y) {
        for (U32 x = 0; x < width; ++x) {
            std::copy_n(pixels.data() + 4 * (y * width + x), 3, row.data() + 3 * x);
        }
        file.write(row.data(), row.size());
    }
    file.close();
}

void replay(Renderer &renderer, const fs::path &dir) {
    require(fs::create_directories(dir), "choose a new replay directory");
    auto source = landscape();
    renderer.reset(source);
    auto visibility = output(dir / "visibility.csv");
    visibility << "frame,progress,submitted,selected,changed_pixels\n";
    size_t total = 0;
    for (int i = 0; i <= 48; ++i) {
        float t = float(i) / 48;
        checkFrame(renderer, source, capacity, t);
        size_t kept = renderer.selected().size();
        total += kept;
        visibility << i << ',' << t << ',' << capacity << ',' << kept << ",0\n";
        dumpFrame(dir, i, renderer);
    }
    visibility.close();
    auto metadata = output(dir / "result.txt");
    metadata << "device=" << renderer.deviceName() << "\nsoftware=" << renderer.software()
             << "\nframes=49\ndirect=" << 49 * capacity << "\nindirect=" << total
             << "\nvalidation=PASS\n";
    metadata.close();
    std::cout << "PASS replay: 49 equivalent frames, " << total << " selected instances\n";
}

void benchmark(Renderer &renderer, const fs::path &filePath) {
    require(!fs::exists(filePath), "choose a new benchmark output");
    auto samples = output(filePath);
    samples << "coverage,round,selected,direct_wall_ms,indirect_wall_ms\n";
    for (auto coveragePercent : {0u, 10u, 50u, 90u, 100u}) {
        auto source = coverage(coveragePercent);
        renderer.reset(source);
        checkFrame(renderer, source, capacity, .49f);
        const auto selected = renderer.selected().size();
        for (int i = -4; i < 20; ++i) {
            std::array<double, 2> wall{};
            for (int pass = 0; pass < 2; ++pass) {
                const auto mode = (i + 4 + pass) % 2;
                const auto start = std::chrono::steady_clock::now();
                renderer.render(capacity, .49f, mode != 0, false);
                const auto elapsed = std::chrono::steady_clock::now() - start;
                wall[mode] = std::chrono::duration<double, std::milli>(elapsed).count();
            }
            if (i >= 0) {
                samples << coveragePercent << ',' << i << ',' << selected << ',' << wall[0] << ','
                        << wall[1] << '\n';
            }
        }
    }
    samples.close();
    std::cout << "PASS 100 paired submit-to-fence samples without readback\n";
}
} // namespace

int main(int argc, char **argv) {
    try {
        const std::string mode = argc > 1 ? argv[1] : "--verify";
        const bool verifyMode = mode == "--verify" && argc <= 2;
        require(verifyMode || (argc == 3 && (mode == "--replay" || mode == "--benchmark")),
                "usage: particle_lab [--verify | --replay NEW_DIR | --benchmark NEW_CSV]");
        Renderer renderer;
        std::cout << "Vulkan device: " << renderer.deviceName()
                  << ", cpu_device=" << renderer.software() << std::endl;
        if (verifyMode) {
            verify(renderer);
        } else if (mode == "--replay") {
            replay(renderer, argv[2]);
        } else {
            benchmark(renderer, argv[2]);
        }
        return 0;
    } catch (const std::exception &e) {
        std::cerr << "FAIL: " << e.what() << '\n';
        return 1;
    }
}
