#include "FrameMailbox.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <iostream>
#include <random>
#include <stdexcept>
#include <thread>

using namespace particles;

namespace {
void check(bool ok, const char *reason) {
    if (!ok) {
        throw std::runtime_error(reason);
    }
}

void checkConservation(const FrameMailbox &mailbox, size_t capacity) {
    const auto m = mailbox.stats();
    check(m.ready <= 1, "multiple ready frames");
    check(m.free + m.ready + m.inFlight + m.leased == capacity, "slot accounting failed");
    check(m.accepted == m.failed + m.superseded + m.acquired + m.ready + m.inFlight,
          "lost accepted frame");
    check(m.leased <= m.acquired, "lease without acquisition");
}

void testLimits() {
    for (size_t size : {size_t(0), size_t(4), SIZE_MAX}) {
        try {
            FrameMailbox bad(size);
        } catch (const std::invalid_argument &) {
            continue;
        }
        throw std::runtime_error("accepted invalid slot count");
    }
    FrameMailbox mailbox(1);
    auto first = mailbox.reserve().value();
    check(!mailbox.reserve(), "overwrote in-flight frame");
    check(!mailbox.acquireLatest(), "published before completion");
    check(!mailbox.release(first), "released in-flight slot");
    check(mailbox.complete(first, true), "completion lost");
    check(!mailbox.reserve(), "overwrote only ready frame");
    check(!mailbox.release(first), "released before acquisition");
    check(mailbox.acquireLatest() == first, "missing ready frame");
    check(!mailbox.reserve(), "overwrote borrowed frame");
    mailbox.invalidate();
    check(!mailbox.reserve(), "invalidation stole a lease");
    check(mailbox.release(first), "old lease could not retire");
    auto second = mailbox.reserve().value();
    check(first.slot == second.slot && first.generation != second.generation, "generation alias");
    check(!mailbox.complete(first, true), "stale completion");
    check(!mailbox.release(first), "stale release");
    check(mailbox.complete(second, false), "failure was lost");
    check(!mailbox.acquireLatest(), "failed frame published");
    check(mailbox.stats().backpressure == 4, "incorrect retry count");
    checkConservation(mailbox, 1);
}

void testAllCompletionOrders() {
    std::array<int, 3> order = {0, 1, 2};
    do {
        for (uint32_t failures = 0; failures < 8; ++failures) {
            FrameMailbox mailbox(3);
            std::array<Ticket, 3> tickets;
            for (auto &ticket : tickets) {
                ticket = mailbox.reserve().value();
            }
            for (int i : order) {
                bool success = (failures & (1u << i)) == 0;
                check(mailbox.complete(tickets[i], success), "unexpected completion rejection");
                check(!mailbox.complete(tickets[i], true), "duplicate completion");
                checkConservation(mailbox, 3);
            }
            std::optional<Ticket> expected;
            for (size_t i = 0; i < tickets.size(); ++i) {
                if (!(failures & (1u << i))) {
                    expected = tickets[i];
                }
            }
            auto output = mailbox.acquireLatest();
            check(output == expected, "failed or older frame won");
            if (output) {
                check(mailbox.release(*output), "lease release failed");
            }
            check(mailbox.stats().free == 3, "completion left slot pinned");
        }
    } while (std::next_permutation(order.begin(), order.end()));
}

void testLateCallback() {
    FrameMailbox mailbox(3);
    auto a = mailbox.reserve().value();
    auto b = mailbox.reserve().value();
    check(mailbox.complete(b, true), "completion failed");
    check(mailbox.acquireLatest() == b, "newest frame unavailable");
    check(mailbox.release(b), "release failed");
    check(mailbox.complete(a, true), "older callback refused");
    check(!mailbox.acquireLatest(), "older callback republished after presentation");
    auto stale = mailbox.reserve().value();
    mailbox.invalidate();
    auto current = mailbox.reserve().value();
    check(mailbox.complete(current, true), "current frame lost");
    check(mailbox.complete(stale, true), "stale callback did not retire");
    check(mailbox.acquireLatest() == current, "cancelled callback won");
    check(!mailbox.release({SIZE_MAX, 1, 1}), "invalid slot accepted");
    check(mailbox.release(current), "failed to release current frame");
    checkConservation(mailbox, 3);
}

void randomizedLifecycle() {
    FrameMailbox mailbox(3);
    std::mt19937 rng(20261230);
    std::vector<Ticket> pending;
    std::vector<Ticket> borrowed;
    uint64_t generation = 1;
    uint64_t highWater = 0;
    std::optional<Ticket> available;
    for (int step = 0; step < 20000; ++step) {
        int action = rng() % 10;
        if (action < 4) {
            const bool full = pending.size() + borrowed.size() + available.has_value() == 3;
            auto frame = mailbox.reserve();
            check(frame.has_value() != full, "incorrect pressure decision");
            if (frame) {
                check(frame->generation == generation, "incorrect generation");
                for (auto t : borrowed) {
                    check(t.slot != frame->slot, "borrowed slot reused");
                }
                for (auto t : pending) {
                    check(t.slot != frame->slot, "pending slot reused");
                }
                pending.push_back(*frame);
            }
        } else if (action < 7 && !pending.empty()) {
            const auto idx = rng() % pending.size();
            auto frame = pending[idx];
            pending.erase(pending.begin() + idx);
            bool ok = rng() % 5 != 0;
            check(mailbox.complete(frame, ok), "unmatched pending frame");
            if (ok && frame.generation == generation && frame.sequence > highWater) {
                available = frame;
                highWater = frame.sequence;
            }
        } else if (action == 7) {
            auto frame = mailbox.acquireLatest();
            check(frame == available, "unexpected visible frame");
            if (frame) {
                borrowed.push_back(*frame);
            }
            available.reset();
        } else if (action == 8 && !borrowed.empty()) {
            check(mailbox.release(borrowed.back()), "return failed");
            borrowed.pop_back();
        } else {
            mailbox.invalidate();
            ++generation;
            available.reset();
        }
        checkConservation(mailbox, 3);
    }
    mailbox.invalidate();
    for (auto frame : pending) {
        mailbox.complete(frame, true);
    }
    for (auto frame : borrowed) {
        mailbox.release(frame);
    }
    check(mailbox.stats().free == 3, "lifecycle did not drain");
}

void testConcurrentRetirement() {
    FrameMailbox mailbox(3);
    for (int round = 0; round < 100; ++round) {
        auto a = mailbox.reserve().value();
        auto b = mailbox.reserve().value();
        auto c = mailbox.reserve().value();
        std::thread first([&] { mailbox.complete(a, true); });
        std::thread second([&] { mailbox.complete(b, true); });
        mailbox.complete(c, true);
        first.join();
        second.join();
        check(mailbox.acquireLatest() == c, "completion race regressed order");
        check(mailbox.release(c), "race leaked slot");
        checkConservation(mailbox, 3);
    }
}
} // namespace

int main() {
    try {
        testLimits();
        testAllCompletionOrders();
        testLateCallback();
        randomizedLifecycle();
        testConcurrentRetirement();
        std::cout
            << "PASS mailbox: 48 order/failure cases, 20000 transitions, 100 callback races\n";
    } catch (const std::exception &e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
