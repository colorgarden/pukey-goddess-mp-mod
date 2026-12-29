#pragma once

#include "duel_engine.hpp"

#include <cstddef>
#include <cstdint>
#include <deque>
#include <vector>

namespace pgmp::pvp {

// Wire hash used by PGMP v3 match payloads: low 32 bits of the canonical 64-bit
// duel state hash.
inline uint32_t wire_state_hash(uint64_t full_hash) noexcept {
    return static_cast<uint32_t>(full_hash & 0xFFFFFFFFu);
}

struct TransitionJournalEntry {
    uint64_t revision = 0;
    uint64_t state_hash = 0;
    uint32_t decision_id = 0;
    uint32_t serialized_delta_bytes = 0;
    std::vector<DuelEvent> events;
};

// Bounded ring of committed match transitions plus a bounded per-seat
// idempotency cache so retried client decisions never double-apply.
class TransitionJournal {
public:
    explicit TransitionJournal(size_t capacity = 128, size_t idempotency_capacity = 512);

    void clear();
    void record(const TransitionJournalEntry& entry);
    const TransitionJournalEntry* find_by_revision(uint64_t revision) const;
    const TransitionJournalEntry* latest() const;
    size_t size() const { return entries_.size(); }
    size_t capacity() const { return capacity_; }

    void remember_idempotency(SeatId seat, uint64_t key, const TransitionResult& result);
    bool lookup_idempotency(SeatId seat, uint64_t key, TransitionResult& out) const;
    size_t idempotency_size() const { return idempotency_.size(); }

private:
    struct IdempotencyRecord {
        SeatId seat = SeatId::Host;
        uint64_t key = 0;
        TransitionResult result;
    };

    size_t capacity_ = 128;
    size_t idempotency_capacity_ = 512;
    std::deque<TransitionJournalEntry> entries_;
    std::deque<IdempotencyRecord> idempotency_;
};

} // namespace pgmp::pvp
