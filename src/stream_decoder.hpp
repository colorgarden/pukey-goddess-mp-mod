#pragma once

#include "protocol.hpp"

#include <cstddef>
#include <cstdint>
#include <vector>

namespace pgmp {

class StreamDecoder {
public:
    static constexpr size_t DEFAULT_MAX_BUFFER_BYTES = 256u * 1024u;

    explicit StreamDecoder(size_t max_buffer_bytes = DEFAULT_MAX_BUFFER_BYTES);

    void feed(const uint8_t* data, size_t len);
    bool next(DecodedPacket& out, uint64_t* crc_errors = nullptr);
    void clear();

    size_t buffered_bytes() const { return buf_.size() - head_; }
    size_t max_buffer_bytes() const { return max_buffer_bytes_; }
    void set_max_buffer_bytes(size_t max_buffer_bytes);

private:
    void compact();
    void resync_partial();
    bool find_magic(size_t start, size_t& pos) const;

    std::vector<uint8_t> buf_;
    size_t head_ = 0;
    size_t max_buffer_bytes_;
};

} // namespace pgmp
