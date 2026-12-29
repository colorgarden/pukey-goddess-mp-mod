#pragma once

#include "duel_codec.hpp"
#include "duel_types.hpp"

#include <cstdint>
#include <vector>

namespace pgmp::pvp::detail {

void put_u32_vec(std::vector<uint8_t>& out, const std::vector<uint32_t>& values);
bool get_u32_vec(Reader& r, std::vector<uint32_t>& values);
void put_seat(std::vector<uint8_t>& out, const SeatState& seat);
bool get_seat(Reader& r, SeatState& seat);

} // namespace pgmp::pvp::detail
