#include "duel_hash.hpp"

#include <vector>

namespace pgmp::pvp {

uint64_t compute_duel_hash(const DuelState& state) {
    std::vector<uint8_t> bytes;
    serialize_state(state, bytes);
    uint64_t hash = 14695981039346656037ull;
    for (uint8_t byte : bytes) {
        hash ^= static_cast<uint64_t>(byte);
        hash *= 1099511628211ull;
    }
    return hash;
}

} // namespace pgmp::pvp
