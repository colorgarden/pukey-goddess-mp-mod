#pragma once

#include "duel_types.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace pgmp::pvp {

class DuelRng {
public:
    DuelRng();
    explicit DuelRng(uint64_t seed);

    void reseed(uint64_t seed);
    uint64_t next_u64(RngStreamId stream);
    int64_t uniform_int(RngStreamId stream, int64_t lo, int64_t hi);
    size_t weighted_index(RngStreamId stream, const std::vector<uint32_t>& weights);
    uint64_t cursor(RngStreamId stream) const;

    void serialize(std::vector<uint8_t>& out) const;
    bool deserialize(const uint8_t* data, size_t size, size_t* consumed = nullptr);

    static constexpr size_t kSerializedBytes = kRngStreamCount * 5u * sizeof(uint64_t);

private:
    struct Stream {
        std::array<uint64_t, 4> s{};
        uint64_t cursor = 0;
    };

    std::array<Stream, kRngStreamCount> streams_{};
};

} // namespace pgmp::pvp
