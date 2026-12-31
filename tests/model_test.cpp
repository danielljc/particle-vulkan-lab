#include "Model.hpp"
#include <algorithm>
#include <cmath>
#include <iostream>
#include <stdexcept>

using namespace particles;
namespace {
void check(bool ok) {
    if (!ok) {
        throw std::runtime_error("model invariant failed");
    }
}
void reject(auto operation) {
    try {
        operation();
    } catch (const std::invalid_argument &) {
        return;
    }
    throw std::runtime_error("invalid input accepted");
}
} // namespace

int main() {
    auto source = landscape();
    check(groupCount(0) == 0 && groupCount(128) == 1 && groupCount(129) == 2);
    check(groupCount(capacity) == 391);
    reject([&] { parameters(capacity + 1, 0, source, true); });
    reject([&] { parameters(1, NAN, source, true); });
    reject([&] { parameters(1, 1.1f, source, true); });
    reject([&] { parameters(1, -.1f, source, true); });
    reject([] { Snapshot{0, 1, {}}.validate(); });
    reject([] { Snapshot{2, 2, {1}}.validate(); });
    reject([] { coverage(101); });
    for (auto percent : {0u, 10u, 50u, 90u, 100u}) {
        auto snapshot = coverage(percent);
        auto f = parameters(capacity, .49f, snapshot, true);
        auto indices = referenceIndices(snapshot, f);
        check(std::is_sorted(indices.begin(), indices.end()));
        if (percent == 100) {
            check(indices.size() == capacity);
        }
        if (!percent) {
            check(indices.empty());
        }
        std::cout << "coverage=" << percent << " selected=" << indices.size() << '\n';
    }
    for (auto t : {0.f, 1.f}) {
        check(referenceIndices(source, parameters(capacity, t, source, true)).empty());
    }
    auto f = parameters(capacity, .49f, source, true);
    check(visible({-.5f, 10, 1, .001f, {}}, f));
    check(!visible({-1, 10, 1, 1, {}}, f));
    auto middle = referenceIndices(source, f);
    check(middle.size() == 49247);
    check(referenceIndices(source, parameters(capacity, 43.f / 48.f, source, true)).size() == 4484);
    std::cout << "PASS CPU oracle, empty endpoints, coverage and bounds\n";
}
