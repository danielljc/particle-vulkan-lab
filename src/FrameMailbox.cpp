#include "FrameMailbox.hpp"
#include <stdexcept>

namespace particles {

FrameMailbox::FrameMailbox(size_t slots) {
    if (!slots || slots > maxSlots) {
        throw std::invalid_argument("frame slot count must be in [1,3]");
    }
    slots_.resize(slots);
}

std::optional<Ticket> FrameMailbox::reserve() {
    std::lock_guard lock(mutex_);
    if (sequence_ == UINT64_MAX) {
        throw std::overflow_error("frame sequence exhausted");
    }
    for (size_t index = 0; index < slots_.size(); ++index) {
        auto &entry = slots_[index];
        if (entry.state != State::Free) {
            continue;
        }
        entry.ticket = {index, generation_, ++sequence_};
        entry.state = State::InFlight;
        ++totals_.accepted;
        return entry.ticket;
    }
    // Leave a ready frame available to the consumer even at saturation.
    ++totals_.backpressure;
    return std::nullopt;
}

bool FrameMailbox::matches(Ticket ticket, State state) const {
    return ticket.slot < slots_.size() && slots_[ticket.slot].state == state &&
           slots_[ticket.slot].ticket == ticket;
}

void FrameMailbox::discardReady() {
    if (!ready_) {
        return;
    }
    slots_[*ready_].state = State::Free;
    ready_.reset();
    ++totals_.superseded;
}

bool FrameMailbox::complete(Ticket ticket, bool success) {
    std::lock_guard lock(mutex_);
    if (!matches(ticket, State::InFlight)) {
        return false;
    }
    auto &entry = slots_[ticket.slot];
    if (!success) {
        entry.state = State::Free;
        ++totals_.failed;
        return true;
    }
    // Check the watermark even after the latest frame has already been acquired.
    if (ticket.generation != generation_ || ticket.sequence <= latestSuccess_) {
        entry.state = State::Free;
        ++totals_.superseded;
        return true;
    }
    discardReady();
    latestSuccess_ = ticket.sequence;
    entry.state = State::Ready;
    ready_ = ticket.slot;
    return true;
}

std::optional<Ticket> FrameMailbox::acquireLatest() {
    std::lock_guard lock(mutex_);
    if (!ready_) {
        return std::nullopt;
    }
    auto &entry = slots_[*ready_];
    ready_.reset();
    entry.state = State::Leased;
    ++totals_.acquired;
    return entry.ticket;
}

bool FrameMailbox::release(Ticket ticket) {
    std::lock_guard lock(mutex_);
    if (!matches(ticket, State::Leased)) {
        return false;
    }
    slots_[ticket.slot].state = State::Free;
    return true;
}

void FrameMailbox::invalidate() {
    std::lock_guard lock(mutex_);
    if (generation_ == UINT64_MAX) {
        throw std::overflow_error("frame generation exhausted");
    }
    ++generation_;
    discardReady();
}

MailboxStats FrameMailbox::stats() const {
    std::lock_guard lock(mutex_);
    auto result = totals_;
    for (const auto &entry : slots_) {
        switch (entry.state) {
        case State::Free:
            ++result.free;
            break;
        case State::Ready:
            ++result.ready;
            break;
        case State::InFlight:
            ++result.inFlight;
            break;
        case State::Leased:
            ++result.leased;
            break;
        }
    }
    return result;
}
} // namespace particles
