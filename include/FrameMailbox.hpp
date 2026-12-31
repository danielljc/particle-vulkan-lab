#pragma once
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <optional>
#include <vector>

namespace particles {

// A ticket identifies one use of a physical slot. Sequence numbers are never
// recycled when the slot is returned or the source changes.
struct Ticket {
    size_t slot;
    uint64_t generation;
    uint64_t sequence;
    bool operator==(const Ticket &) const = default;
};

struct MailboxStats {
    uint64_t accepted = 0;
    uint64_t backpressure = 0;
    uint64_t failed = 0;
    uint64_t superseded = 0;
    uint64_t acquired = 0;
    size_t inFlight = 0;
    size_t leased = 0;
    size_t ready = 0;
    size_t free = 0;
};

// The render producer reserves slots. GPU completion and consumer release may
// run on other threads. Only completed frames can be superseded immediately.
// In-flight work and consumer leases pin their slots across generation changes.
class FrameMailbox {
public:
    explicit FrameMailbox(size_t slots);
    static constexpr size_t maxSlots = 3;

    std::optional<Ticket> reserve();
    bool complete(Ticket ticket, bool success);
    std::optional<Ticket> acquireLatest();
    bool release(Ticket ticket);
    void invalidate();
    MailboxStats stats() const;

private:
    enum class State { Free, InFlight, Ready, Leased };
    struct Entry {
        Ticket ticket{};
        State state = State::Free;
    };

    bool matches(Ticket ticket, State state) const;
    void discardReady();

    mutable std::mutex mutex_;
    std::vector<Entry> slots_;
    std::optional<size_t> ready_;
    uint64_t generation_ = 1;
    uint64_t sequence_ = 0;
    uint64_t latestSuccess_ = 0;
    MailboxStats totals_;
};

} // namespace particles
