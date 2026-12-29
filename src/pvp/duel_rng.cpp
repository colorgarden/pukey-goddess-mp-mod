#include "duel_rng.hpp"

#include "duel_codec.hpp"

namespace pgmp::pvp {

namespace {

uint64_t splitmix64_next(uint64_t& state) {
    state += 0x9E3779B97F4A7C15ull;
    uint64_t z = state;
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    return z ^ (z >> 31);
}

inline uint64_t rotl64(uint64_t value, int bits) {
    return (value << bits) | (value >> (64 - bits));
}

size_t stream_index(RngStreamId stream) {
    return static_cast<size_t>(stream);
}

bool valid_stream(RngStreamId stream) {
    return stream_index(stream) < kRngStreamCount;
}

} // namespace

DuelRng::DuelRng() {
    reseed(0u);
}

DuelRng::DuelRng(uint64_t seed) {
    reseed(seed);
}

void DuelRng::reseed(uint64_t seed) {
    for (size_t i = 0; i < kRngStreamCount; ++i) {
        Stream& stream = streams_[i];
        uint64_t sm = seed ^ (0x9E3779B97F4A7C15ull * static_cast<uint64_t>(i + 1u));
        for (uint64_t& word : stream.s) {
            word = splitmix64_next(sm);
        }
        if (stream.s[0] == 0u && stream.s[1] == 0u && stream.s[2] == 0u && stream.s[3] == 0u) {
            stream.s[0] = 0x9E3779B97F4A7C15ull;
        }
        stream.cursor = 0u;
    }
}

uint64_t DuelRng::next_u64(RngStreamId stream_id) {
    if (!valid_stream(stream_id)) {
        return 0u;
    }
    Stream& stream = streams_[stream_index(stream_id)];
    const uint64_t result = rotl64(stream.s[1] * 5u, 7) * 9u;
    const uint64_t t = stream.s[1] << 17;
    stream.s[2] ^= stream.s[0];
    stream.s[3] ^= stream.s[1];
    stream.s[1] ^= stream.s[2];
    stream.s[0] ^= stream.s[3];
    stream.s[2] ^= t;
    stream.s[3] = rotl64(stream.s[3], 45);
    ++stream.cursor;
    return result;
}

int64_t DuelRng::uniform_int(RngStreamId stream, int64_t lo, int64_t hi) {
    if (!valid_stream(stream) || hi <= lo) {
        return lo;
    }
    const uint64_t span = static_cast<uint64_t>(hi) - static_cast<uint64_t>(lo);
    if (span == ~uint64_t{0}) {
        return static_cast<int64_t>(next_u64(stream));
    }
    const uint64_t range = span + 1u;
    const uint64_t threshold = (0u - range) % range;
    for (;;) {
        const uint64_t draw = next_u64(stream);
        if (draw >= threshold) {
            return static_cast<int64_t>(static_cast<uint64_t>(lo) + (draw % range));
        }
    }
}

size_t DuelRng::weighted_index(RngStreamId stream, const std::vector<uint32_t>& weights) {
    uint64_t total = 0u;
    for (uint32_t weight : weights) {
        total += weight;
    }
    if (weights.empty() || total == 0u) {
        return weights.size();
    }
    const int64_t roll =
        uniform_int(stream, 0, static_cast<int64_t>(total - 1u));
    uint64_t acc = 0u;
    for (size_t i = 0; i < weights.size(); ++i) {
        acc += weights[i];
        if (static_cast<uint64_t>(roll) < acc) {
            return i;
        }
    }
    return weights.size();
}

uint64_t DuelRng::cursor(RngStreamId stream) const {
    if (!valid_stream(stream)) {
        return 0u;
    }
    return streams_[stream_index(stream)].cursor;
}

void DuelRng::serialize(std::vector<uint8_t>& out) const {
    for (const Stream& stream : streams_) {
        for (uint64_t word : stream.s) {
            detail::put_u64(out, word);
        }
        detail::put_u64(out, stream.cursor);
    }
}

bool DuelRng::deserialize(const uint8_t* data, size_t size, size_t* consumed) {
    if (data == nullptr || size < kSerializedBytes) {
        return false;
    }
    detail::Reader reader(data, size);
    DuelRng temp;
    for (Stream& stream : temp.streams_) {
        for (uint64_t& word : stream.s) {
            if (!reader.get_u64(word)) {
                return false;
            }
        }
        if (!reader.get_u64(stream.cursor)) {
            return false;
        }
        if (stream.s[0] == 0u && stream.s[1] == 0u && stream.s[2] == 0u &&
            stream.s[3] == 0u) {
            return false;
        }
    }
    if (!reader.ok) {
        return false;
    }
    if (consumed != nullptr) {
        *consumed = kSerializedBytes;
    }
    *this = temp;
    return true;
}

} // namespace pgmp::pvp
