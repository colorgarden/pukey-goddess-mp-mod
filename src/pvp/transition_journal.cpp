#include "transition_journal.hpp"

#include <utility>

namespace pgmp::pvp {

TransitionJournal::TransitionJournal(size_t capacity, size_t idempotency_capacity)
    : capacity_(capacity == 0 ? 1 : capacity),
      idempotency_capacity_(idempotency_capacity == 0 ? 1 : idempotency_capacity) {}

void TransitionJournal::clear() {
    entries_.clear();
    idempotency_.clear();
}

void TransitionJournal::record(const TransitionJournalEntry& entry) {
    entries_.push_back(entry);
    while (entries_.size() > capacity_) {
        entries_.pop_front();
    }
}

const TransitionJournalEntry* TransitionJournal::find_by_revision(uint64_t revision) const {
    for (auto it = entries_.rbegin(); it != entries_.rend(); ++it) {
        if (it->revision == revision) {
            return &*it;
        }
    }
    return nullptr;
}

const TransitionJournalEntry* TransitionJournal::latest() const {
    return entries_.empty() ? nullptr : &entries_.back();
}

void TransitionJournal::remember_idempotency(SeatId seat,
                                             uint64_t key,
                                             const TransitionResult& result) {
    for (IdempotencyRecord& record : idempotency_) {
        if (record.seat == seat && record.key == key) {
            record.result = result;
            return;
        }
    }
    IdempotencyRecord record;
    record.seat = seat;
    record.key = key;
    record.result = result;
    idempotency_.push_back(std::move(record));
    while (idempotency_.size() > idempotency_capacity_) {
        idempotency_.pop_front();
    }
}

bool TransitionJournal::lookup_idempotency(SeatId seat,
                                           uint64_t key,
                                           TransitionResult& out) const {
    for (auto it = idempotency_.rbegin(); it != idempotency_.rend(); ++it) {
        if (it->seat == seat && it->key == key) {
            out = it->result;
            return true;
        }
    }
    return false;
}

} // namespace pgmp::pvp
