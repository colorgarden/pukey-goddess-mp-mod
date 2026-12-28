#include "stream_decoder.hpp"

#include <cstring>

namespace pgmp {

namespace {

constexpr uint8_t kMagicBytes[4] = {0x50u, 0x47u, 0x4Du, 0x50u};

inline uint16_t read_u16_le(const uint8_t* p) {
    return static_cast<uint16_t>(static_cast<uint16_t>(p[0]) |
                                 (static_cast<uint16_t>(p[1]) << 8));
}

inline uint32_t read_u32_le(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) |
           (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}

constexpr size_t kCompactThreshold = 64u * 1024u;

} // namespace

StreamDecoder::StreamDecoder(size_t max_buffer_bytes)
    : max_buffer_bytes_(max_buffer_bytes) {}

void StreamDecoder::set_max_buffer_bytes(size_t max_buffer_bytes) {
    max_buffer_bytes_ = max_buffer_bytes;
    if (buffered_bytes() > max_buffer_bytes_) {
        const size_t drop = buffered_bytes() - max_buffer_bytes_;
        head_ += drop;
        if (head_ >= buf_.size()) {
            buf_.clear();
            head_ = 0;
        }
        compact();
    }
}

void StreamDecoder::compact() {
    if (head_ == 0) return;
    if (head_ >= buf_.size()) {
        buf_.clear();
        head_ = 0;
        return;
    }
    const size_t remaining = buf_.size() - head_;
    std::memmove(buf_.data(), buf_.data() + head_, remaining);
    buf_.resize(remaining);
    head_ = 0;
}

void StreamDecoder::feed(const uint8_t* data, size_t len) {
    if (data == nullptr || len == 0) return;

    if (head_ > 0 && (buf_.size() + len > max_buffer_bytes_ ||
                      head_ >= kCompactThreshold ||
                      head_ * 2u >= buf_.size())) {
        compact();
    }

    if (len >= max_buffer_bytes_) {
        buf_.assign(data + (len - max_buffer_bytes_), data + len);
        head_ = 0;
        return;
    }

    const size_t pending = buf_.size() - head_;
    if (pending + len > max_buffer_bytes_) {
        const size_t overflow = pending + len - max_buffer_bytes_;
        if (overflow >= pending) {
            buf_.clear();
            head_ = 0;
            const size_t skip = overflow - pending;
            buf_.insert(buf_.end(), data + skip, data + len);
        } else {
            head_ += overflow;
            compact();
            buf_.insert(buf_.end(), data, data + len);
        }
        return;
    }
    buf_.insert(buf_.end(), data, data + len);
}

bool StreamDecoder::find_magic(size_t start, size_t& pos) const {
    const size_t n = buf_.size();
    if (n < 4 || start > n - 4) return false;
    for (size_t i = start; i + 4 <= n; ++i) {
        if (std::memcmp(buf_.data() + i, kMagicBytes, 4) == 0) {
            pos = i;
            return true;
        }
    }
    return false;
}

void StreamDecoder::resync_partial() {
    const size_t avail = buf_.size() - head_;
    size_t keep = 0;
    const size_t max_keep = avail < 3 ? avail : 3;
    for (size_t k = max_keep; k > 0; --k) {
        if (std::memcmp(buf_.data() + buf_.size() - k, kMagicBytes, k) == 0) {
            keep = k;
            break;
        }
    }
    head_ = buf_.size() - keep;
    if (head_ >= buf_.size()) {
        buf_.clear();
        head_ = 0;
    }
}

bool StreamDecoder::next(DecodedPacket& out, uint64_t* crc_errors) {
    while (true) {
        const size_t avail = buf_.size() - head_;
        if (avail == 0) {
            buf_.clear();
            head_ = 0;
            return false;
        }

        if (avail < sizeof(FrameHeader)) {
            size_t pos = 0;
            if (find_magic(head_, pos)) {
                head_ = pos;
            } else {
                resync_partial();
            }
            return false;
        }

        const uint8_t* p = buf_.data() + head_;
        const uint32_t magic = read_u32_le(p);
        if (magic != PROTOCOL_MAGIC) {
            size_t pos = 0;
            if (find_magic(head_ + 1, pos)) {
                head_ = pos;
                continue;
            }
            resync_partial();
            return false;
        }

        const uint16_t version = read_u16_le(p + 4);
        const uint16_t msg_type = read_u16_le(p + 6);
        const uint32_t seq = read_u32_le(p + 8);
        const uint32_t payload_len = read_u32_le(p + 12);
        if (version != PROTOCOL_VERSION || payload_len > MAX_PAYLOAD_LEN) {
            head_ += 1;
            continue;
        }

        const size_t frame_size = sizeof(FrameHeader) + static_cast<size_t>(payload_len) + sizeof(uint32_t);
        if (avail < frame_size) {
            if (head_ >= kCompactThreshold || head_ * 2u >= buf_.size()) {
                compact();
            }
            return false;
        }

        const uint32_t expected_crc = compute_crc32(p, sizeof(FrameHeader) + payload_len);
        const uint32_t wire_crc = read_u32_le(p + sizeof(FrameHeader) + payload_len);
        if (expected_crc != wire_crc) {
            if (crc_errors) ++(*crc_errors);
            head_ += 1;
            continue;
        }

        out.type = static_cast<MsgType>(msg_type);
        out.seq = seq;
        out.payload.assign(p + sizeof(FrameHeader), p + sizeof(FrameHeader) + payload_len);
        head_ += frame_size;

        if (head_ >= buf_.size()) {
            buf_.clear();
            head_ = 0;
        } else if (head_ >= kCompactThreshold || head_ * 2u >= buf_.size()) {
            compact();
        }
        return true;
    }
}

void StreamDecoder::clear() {
    buf_.clear();
    head_ = 0;
}

} // namespace pgmp
