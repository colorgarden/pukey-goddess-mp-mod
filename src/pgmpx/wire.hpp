#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace pgmp::v3 {

// ============================================================================
// PGMP v3: Pukey Goddess Multiplayer Protocol (transport-neutral wire layer)
//
// Frame layout (little-endian):
//   [FrameHeader: 16 bytes]
//     uint32_t magic       = 0x504D4750 ("PGMP")
//     uint16_t version     = 3
//     uint16_t msg_type    = MsgTypeV3
//     uint32_t seq         = monotonic sequence number
//     uint32_t payload_len = byte length of payload (0..kMaxPayloadBytes)
//   [Payload: payload_len bytes]
//   [uint32_t crc32: 4 bytes] = IEEE CRC32 over (FrameHeader + Payload)
//
// A v2 frame shares the magic and header size but carries version = 2.
// StreamDecoderV3 reports a sticky DecodeError::VersionMismatch for it so
// legacy peers fail closed instead of resyncing or downgrading.
// ============================================================================

constexpr uint32_t kMagic = 0x504D4750u; // 'P','G','M','P'
constexpr uint16_t kProtocolVersion = 3u;
constexpr uint32_t kGameBuildSig = 0x58902052u; // UE 5.8 CL-58902052
constexpr uint32_t kMaxPayloadBytes = 65536u;
constexpr uint32_t kMaxStringBytes = 256u;
constexpr uint32_t kMaxVectorItems = 256u;
constexpr uint32_t kMaxSnapshotChunkBytes = 16384u;
constexpr uint32_t kMaxSnapshotTotalBytes = 512u * 1024u;

constexpr size_t kFrameHeaderBytes = 16u;
constexpr size_t kFrameTrailerBytes = 4u;
constexpr size_t kEnvelopeBytes = 20u;

enum class DecodeError : uint8_t {
    None = 0,
    NeedMoreData = 1,
    VersionMismatch = 2,
    CrcMismatch = 3,
    PayloadTooLarge = 4,
};

uint32_t crc32(const void* data, size_t len);

class Writer {
public:
    explicit Writer(size_t max_bytes = kMaxPayloadBytes) : max_bytes_(max_bytes) {}

    bool write_u8(uint8_t v);
    bool write_u16(uint16_t v);
    bool write_u32(uint32_t v);
    bool write_u64(uint64_t v);
    bool write_i32(int32_t v);
    bool write_i64(int64_t v);
    bool write_f32(float v);
    bool write_bool(bool v);
    bool write_string(const std::string& value);
    bool write_bytes(const void* data, size_t len);
    bool write_vector_size(uint32_t count);

    // Marks the writer failed; all later writes are rejected as no-ops.
    void invalidate() { ok_ = false; }
    bool ok() const { return ok_; }
    const std::vector<uint8_t>& bytes() const { return buf_; }
    size_t size() const { return buf_.size(); }
    std::vector<uint8_t> take();

private:
    bool append(const uint8_t* data, size_t len);

    std::vector<uint8_t> buf_;
    size_t max_bytes_;
    bool ok_ = true;
};

class Reader {
public:
    Reader(const uint8_t* data, size_t len);
    explicit Reader(const std::vector<uint8_t>& buf);

    bool read_u8(uint8_t& out);
    bool read_u16(uint16_t& out);
    bool read_u32(uint32_t& out);
    bool read_u64(uint64_t& out);
    bool read_i32(int32_t& out);
    bool read_i64(int64_t& out);
    bool read_f32(float& out);
    bool read_bool(bool& out);
    bool read_string(std::string& out);
    bool read_bytes(void* dst, size_t len);
    bool read_vector_size(uint32_t& out);

    size_t remaining() const { return len_ - pos_; }
    size_t offset() const { return pos_; }

private:
    bool can_read(size_t n) const { return n <= len_ - pos_; }

    const uint8_t* data_;
    size_t len_;
    size_t pos_ = 0;
};

struct FrameHeaderV3 {
    uint32_t magic = kMagic;
    uint16_t version = kProtocolVersion;
    uint16_t msg_type = 0;
    uint32_t seq = 0;
    uint32_t payload_len = 0;
};
static_assert(sizeof(FrameHeaderV3) == kFrameHeaderBytes, "FrameHeaderV3 must be 16 bytes");

struct Envelope {
    uint32_t match_id = 0;
    uint32_t epoch = 0;
    uint32_t revision = 0;
    uint32_t request_id = 0;
    uint32_t flags = 0;
};
static_assert(sizeof(Envelope) == kEnvelopeBytes, "Envelope must be 20 bytes");

void write_envelope(Writer& w, const Envelope& env);
bool read_envelope(Reader& r, Envelope& env);

bool encode_frame(uint16_t msg_type,
                  uint32_t seq,
                  const void* payload,
                  uint32_t len,
                  std::vector<uint8_t>& out);
bool encode_frame(uint16_t msg_type,
                  uint32_t seq,
                  const std::vector<uint8_t>& payload,
                  std::vector<uint8_t>& out);

struct DecodedFrameV3 {
    uint16_t msg_type = 0;
    uint32_t seq = 0;
    std::vector<uint8_t> payload;
};

class StreamDecoderV3 {
public:
    static constexpr size_t kDefaultMaxBufferedBytes =
        kFrameHeaderBytes + kMaxPayloadBytes + kFrameTrailerBytes + 64u;

    explicit StreamDecoderV3(size_t max_buffered_bytes = kDefaultMaxBufferedBytes);

    void feed(const uint8_t* data, size_t len);
    // Returns true and fills out for one valid v3 frame. On false inspect
    // last_error(): NeedMoreData is normal, any other value is a rejection.
    bool next(DecodedFrameV3& out);
    DecodeError last_error() const { return fatal_error_ != DecodeError::None ? fatal_error_ : last_error_; }
    void clear();

    size_t buffered_bytes() const { return buf_.size() - head_; }
    size_t max_buffered_bytes() const { return max_buffered_bytes_; }

private:
    void compact();
    void resync_partial();
    bool find_magic(size_t start, size_t& pos) const;

    std::vector<uint8_t> buf_;
    size_t head_ = 0;
    size_t max_buffered_bytes_;
    DecodeError last_error_ = DecodeError::None;
    DecodeError fatal_error_ = DecodeError::None;
};

} // namespace pgmp::v3
