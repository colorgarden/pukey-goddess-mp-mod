#pragma once

#include "duel_state.hpp"

#include <cstdint>

namespace pgmp::pvp {

// FNV-1a 64-bit over canonical serialize_state bytes.
uint64_t compute_duel_hash(const DuelState& state);

} // namespace pgmp::pvp
