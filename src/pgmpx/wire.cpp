#include "wire.hpp"

#include <cstring>
#include <mutex>

namespace pgmp::v3 {

namespace {

constexpr uint8_t kMagicBytes[4] = {0x50u, 0x47u, 0x4Du, 0x50u};
constexpr size_t kCompactThreshold = 64u * 1024u;

uint16_t read_u16_le(const uint8_t* p) {
    return static_cast<uint16_t>(static_cast<uint16_t>(p[0]) |
                                 (static_cast<uint16_t>(p[1]) << 8));
}

uint32_t read_u32_le(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) |
           (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}

} // namespace

uint32_t crc32(const void* data, size_t len) {
    static std::once_flag init_flag;
    static std::array<uint32_t, 256> table{};
    std::call_once(init_flag, []() {
        for (uint32_t i = 0; i < 256; ++i) {
            uint32_t c = i;
            for (int k = 0; k < 8; ++k) {
                c = (c & 1u) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
            }
            table[i] = c;
        }
    });
    const auto* bytes = static_cast<const uint8_t*>(data);
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < len; ++i) {
        crc = table[(crc ^ bytes[i]) & 0xFFu] ^ (crc >> 8);
    }
    return crc ^ 0xFFFFFFFFu;
}

// ----------------------------------------------------------------------------
// Writer
// ----------------------------------------------------------------------------

bool Writer::append(const uint8_t* data, size_t len) {
    if (!ok_) return false;
    if (len == 0) return true;
    if (data == nullptr || len > max_bytes_ - buf_.size()) {
        ok_ = false;
        return false;
    }
    buf_.insert(buf_.end(), data, data + len);
    return true;
}

bool Writer::write_u8(uint8_t v) {
    return append(&v, 1);
}

bool Writer::write_u16(uint16_t v) {
    uint8_t b[2] = {static_cast<uint8_t>(v & 0xFFu),
                    static_cast<uint8_t>((v >> 8) & 0xFFu)};
    return append(b, sizeof(b));
}

bool Writer::write_u32(uint32_t v) {
    uint8_t b[4] = {static_cast<uint8_t>(v & 0xFFu),
                    static_cast<uint8_t>((v >> 8) & 0xFFu),
                    static_cast<uint8_t>((v >> 16) & 0xFFu),
                    static_cast<uint8_t>((v >> 24) & 0xFFu)};
    return append(b, sizeof(b));
}

bool Writer::write_u64(uint64_t v) {
    uint8_t b[8];
    for (int i = 0; i < 8; ++i) {
        b[i] = static_cast<uint8_t>((v >> (i * 8)) & 0xFFu);
    }
    return append(b, sizeof(b));
}

bool Writer::write_i32(int32_t v) {
    uint32_t u = 0;
    std::memcpy(&u, &v, sizeof(u));
    return write_u32(u);
}

bool Writer::write_i64(int64_t v) {
    uint64_t u = 0;
    std::memcpy(&u, &v, sizeof(u));
    return write_u64(u);
}

bool Writer::write_f32(float v) {
    uint32_t u = 0;
    std::memcpy(&u, &v, sizeof(u));
    return write_u32(u);
}

bool Writer::write_bool(bool v) {
    return write_u8(v ? 1u : 0u);
}

bool Writer::write_string(const std::string& value) {
    if (!ok_) return false;
    if (value.size() > kMaxStringBytes) {
        ok_ = false;
        return false;
    }
    return write_u32(static_cast<uint32_t>(value.size())) &&
           write_bytes(value.data(), value.size());
}

bool Writer::write_bytes(const void* data, size_t len) {
    return append(static_cast<const uint8_t*>(data), len);
}

bool Writer::write_vector_size(uint32_t count) {
    if (count > kMaxVectorItems) {
        ok_ = false;
        return false;
    }
    return write_u32(count);
}

std::vector<uint8_t> Writer::take() {
    std::vector<uint8_t> out = std::move(buf_);
    buf_.clear();
    return out;
}

// ----------------------------------------------------------------------------
// Reader
// ----------------------------------------------------------------------------

Reader::Reader(const uint8_t* data, size_t len) : data_(data), len_(len) {}

Reader::Reader(const std::vector<uint8_t>& buf) : data_(buf.data()), len_(buf.size()) {}

bool Reader::read_u8(uint8_t& out) {
    if (!can_read(1)) return false;
    out = data_[pos_++];
    return true;
}

bool Reader::read_u16(uint16_t& out) {
    if (!can_read(2)) return false;
    out = read_u16_le(data_ + pos_);
    pos_ += 2;
    return true;
}

bool Reader::read_u32(uint32_t& out) {
    if (!can_read(4)) return false;
    out = read_u32_le(data_ + pos_);
    pos_ += 4;
    return true;
}

bool Reader::read_u64(uint64_t& out) {
    if (!can_read(8)) return false;
    uint64_t v = 0;
    for (int i = 0; i < 8; ++i) {
        v |= static_cast<uint64_t>(data_[pos_ + static_cast<size_t>(i)]) << (i * 8);
    }
    pos_ += 8;
    out = v;
    return true;
}

bool Reader::read_i32(int32_t& out) {
    uint32_t u = 0;
    if (!read_u32(u)) return false;
    std::memcpy(&out, &u, sizeof(out));
    return true;
}

bool Reader::read_i64(int64_t& out) {
    uint64_t u = 0;
    if (!read_u64(u)) return false;
    std::memcpy(&out, &u, sizeof(out));
    return true;
}

bool Reader::read_f32(float& out) {
    uint32_t u = 0;
    if (!read_u32(u)) return false;
    std::memcpy(&out, &u, sizeof(out));
    return true;
}

bool Reader::read_bool(bool& out) {
    uint8_t b = 0;
    if (!read_u8(b)) return false;
    if (b > 1u) return false;
    out = (b != 0);
    return true;
}

bool Reader::read_string(std::string& out) {
    uint32_t len = 0;
    if (!read_u32(len)) return false;
    if (len > kMaxStringBytes || len > remaining()) return false;
    std::string value;
    if (len > 0) {
        value.assign(reinterpret_cast<const char*>(data_ + pos_), len);
        pos_ += len;
    }
    out = std::move(value);
    return true;
}

bool Reader::read_bytes(void* dst, size_t len) {
    if (len == 0) return true;
    if (dst == nullptr || !can_read(len)) return false;
    std::memcpy(dst, data_ + pos_, len);
    pos_ += len;
    return true;
}

bool Reader::read_vector_size(uint32_t& out) {
    uint32_t count = 0;
    if (!read_u32(count)) return false;
    if (count > kMaxVectorItems) return false;
    out = count;
    return true;
}

// ----------------------------------------------------------------------------
// Envelope and frames
// ----------------------------------------------------------------------------

void write_envelope(Writer& w, const Envelope& env) {
    w.write_u32(env.match_id);
    w.write_u32(env.epoch);
    w.write_u32(env.revision);
    w.write_u32(env.request_id);
    w.write_u32(env.flags);
}

bool read_envelope(Reader& r, Envelope& env) {
    Envelope tmp{};
    if (!r.read_u32(tmp.match_id)) return false;
    if (!r.read_u32(tmp.epoch)) return false;
    if (!r.read_u32(tmp.revision)) return false;
    if (!r.read_u32(tmp.request_id)) return false;
    if (!r.read_u32(tmp.flags)) return false;
    env = tmp;
    return true;
}

bool encode_frame(uint16_t msg_type,
                  uint32_t seq,
                  const void* payload,
                  uint32_t len,
                  std::vector<uint8_t>& out) {
    if (len > kMaxPayloadBytes) return false;
    if (len > 0 && payload == nullptr) return false;

    Writer w(kFrameHeaderBytes + kMaxPayloadBytes + kFrameTrailerBytes);
    w.write_u32(kMagic);
    w.write_u16(kProtocolVersion);
    w.write_u16(msg_type);
    w.write_u32(seq);
    w.write_u32(len);
    if (len > 0) w.write_bytes(payload, len);
    if (!w.ok()) return false;

    const uint32_t checksum = crc32(w.bytes().data(), w.size());
    w.write_u32(checksum);
    out = w.take();
    return true;
}

bool encode_frame(uint16_t msg_type,
                  uint32_t seq,
                  const std::vector<uint8_t>& payload,
                  std::vector<uint8_t>& out) {
    return encode_frame(msg_type, seq, payload.data(),
                        static_cast<uint32_t>(payload.size()), out);
}

// ----------------------------------------------------------------------------
// StreamDecoderV3
// ----------------------------------------------------------------------------

StreamDecoderV3::StreamDecoderV3(size_t max_buffered_bytes)
    : max_buffered_bytes_(max_buffered_bytes) {}

void StreamDecoderV3::clear() {
    buf_.clear();
    head_ = 0;
    last_error_ = DecodeError::None;
    fatal_error_ = DecodeError::None;
}

void StreamDecoderV3::compact() {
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

void StreamDecoderV3::feed(const uint8_t* data, size_t len) {
    if (data == nullptr || len == 0) return;
    if (fatal_error_ != DecodeError::None) return;

    if (head_ > 0 && (buf_.size() + len > max_buffered_bytes_ ||
                      head_ >= kCompactThreshold ||
                      head_ * 2u >= buf_.size())) {
        compact();
    }

    if (len >= max_buffered_bytes_) {
        buf_.assign(data + (len - max_buffered_bytes_), data + len);
        head_ = 0;
        return;
    }

    const size_t pending = buf_.size() - head_;
    if (pending + len > max_buffered_bytes_) {
        const size_t overflow = pending + len - max_buffered_bytes_;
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

bool StreamDecoderV3::find_magic(size_t start, size_t& pos) const {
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

void StreamDecoderV3::resync_partial() {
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

bool StreamDecoderV3::next(DecodedFrameV3& out) {
    if (fatal_error_ != DecodeError::None) {
        last_error_ = fatal_error_;
        return false;
    }

    while (true) {
        const size_t avail = buf_.size() - head_;
        if (avail == 0) {
            buf_.clear();
            head_ = 0;
            last_error_ = DecodeError::NeedMoreData;
            return false;
        }

        if (avail < 4) {
            resync_partial();
            last_error_ = DecodeError::NeedMoreData;
            return false;
        }

        const uint8_t* p = buf_.data() + head_;
        if (read_u32_le(p) != kMagic) {
            size_t pos = 0;
            if (find_magic(head_ + 1, pos)) {
                head_ = pos;
                continue;
            }
            resync_partial();
            last_error_ = DecodeError::NeedMoreData;
            return false;
        }

        if (avail < 6) {
            last_error_ = DecodeError::NeedMoreData;
            return false;
        }

        const uint16_t version = read_u16_le(p + 4);
        if (version != kProtocolVersion) {
            // Fail closed: latch the first v2/unknown-version frame.
            const size_t drop = avail >= kFrameHeaderBytes ? kFrameHeaderBytes : 6u;
            head_ += drop;
            if (head_ >= buf_.size()) {
                buf_.clear();
                head_ = 0;
            } else {
                compact();
            }
            fatal_error_ = DecodeError::VersionMismatch;
            last_error_ = DecodeError::VersionMismatch;
            return false;
        }

        if (avail < kFrameHeaderBytes) {
            last_error_ = DecodeError::NeedMoreData;
            return false;
        }

        const uint16_t msg_type = read_u16_le(p + 6);
        const uint32_t seq = read_u32_le(p + 8);
        const uint32_t payload_len = read_u32_le(p + 12);
        if (payload_len > kMaxPayloadBytes) {
            head_ += kFrameHeaderBytes;
            if (head_ >= buf_.size()) {
                buf_.clear();
                head_ = 0;
            }
            last_error_ = DecodeError::PayloadTooLarge;
            return false;
        }

        const size_t frame_size =
            kFrameHeaderBytes + static_cast<size_t>(payload_len) + kFrameTrailerBytes;
        if (avail < frame_size) {
            if (head_ >= kCompactThreshold || head_ * 2u >= buf_.size()) {
                compact();
            }
            last_error_ = DecodeError::NeedMoreData;
            return false;
        }

        p = buf_.data() + head_;
        const uint32_t expected_crc =
            read_u32_le(p + kFrameHeaderBytes + payload_len);
        const uint32_t actual_crc =
            crc32(p, kFrameHeaderBytes + payload_len);
        if (expected_crc != actual_crc) {
            head_ += frame_size;
            if (head_ >= buf_.size()) {
                buf_.clear();
                head_ = 0;
            } else if (head_ >= kCompactThreshold || head_ * 2u >= buf_.size()) {
                compact();
            }
            last_error_ = DecodeError::CrcMismatch;
            return false;
        }

        out.msg_type = msg_type;
        out.seq = seq;
        out.payload.assign(p + kFrameHeaderBytes, p + kFrameHeaderBytes + payload_len);
        head_ += frame_size;
        if (head_ >= buf_.size()) {
            buf_.clear();
            head_ = 0;
        } else if (head_ >= kCompactThreshold || head_ * 2u >= buf_.size()) {
            compact();
        }
        last_error_ = DecodeError::None;
        return true;
    }
}

} // namespace pgmp::v3
