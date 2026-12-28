#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace pgmp {

// ============================================================================
// PGMP v2: Pukey Goddess Multiplayer Protocol
//
// Wire framing (little-endian):
//   [FrameHeader: 16 bytes]
//     uint32_t magic       = 0x504D4750 ("PGMP")
//     uint16_t version     = 2
//     uint16_t msg_type    = MsgType
//     uint32_t seq         = monotonic sequence number
//     uint32_t payload_len = byte length of payload (0..65536)
//   [Payload: payload_len bytes]
//   [uint32_t crc32: 4 bytes] = IEEE CRC32 over (FrameHeader + Payload)
// ============================================================================

constexpr uint32_t PROTOCOL_MAGIC = 0x504D4750u; // 'P','G','M','P'
constexpr uint16_t PROTOCOL_VERSION = 2u;
constexpr uint32_t MAX_PAYLOAD_LEN = 65536u;
constexpr uint16_t DEFAULT_PORT = 27420u;
constexpr uint32_t GAME_BUILD_SIGNATURE = 0x58902052u; // UE 5.8 CL-58902052
constexpr uint32_t PE_TIMESTAMP_EXPECTED = 0x8ED99CFFu;

enum class Role : uint8_t {
    Offline = 0,
    Host    = 1,
    Client  = 2,
};

enum class PlayerSlot : uint8_t {
    Host   = 0,
    Client = 1,
};

enum class DisconnectReason : uint32_t {
    Normal            = 0,
    ProtocolMismatch  = 1,
    BuildMismatch     = 2,
    Timeout           = 3,
    Kicked            = 4,
    PeerClosed        = 5,
};

enum class MsgType : uint16_t {
    Hello        = 0x0001,
    HelloAck     = 0x0002,
    Ping         = 0x0003,
    Pong         = 0x0004,

    MatchStart   = 0x0010,
    DeckSync     = 0x0011,
    BoardSync    = 0x0012,
    CoinFlip     = 0x0013,
    GlassSelect  = 0x0014,
    DrinkPlayed  = 0x0015,
    TrickUsed    = 0x0016,
    FamSkillSync = 0x0017,
    StatusSync   = 0x0018,
    Chat         = 0x0019,
    Disconnect   = 0x001A,
    FullStateSnapshot = 0x001B,
    ResyncRequest     = 0x001C,

    DeckMutation      = 0x0020,
    CardInventorySync = 0x0021,
    TrickCanceled     = 0x0022,
    CardStateSync     = 0x0023,
    CoinSync          = 0x0024,
    RuleStateSync     = 0x0025,
    AlcoholFullSync   = 0x0026,
    SoulSync          = 0x0027,
};

#pragma pack(push, 1)

struct FrameHeader {
    uint32_t magic;
    uint16_t version;
    uint16_t msg_type;
    uint32_t seq;
    uint32_t payload_len;
};
static_assert(sizeof(FrameHeader) == 16, "FrameHeader must be 16 bytes");

struct MsgHello {
    uint16_t protocol_version;
    uint8_t  role;
    uint8_t  reserved;
    uint32_t game_build;
    char     player_name[32];
};
static_assert(sizeof(MsgHello) == 40, "MsgHello size mismatch");

struct MsgHelloAck {
    uint8_t  accepted;
    uint8_t  peer_role;
    uint16_t reserved;
    uint32_t session_seed;
    char     peer_name[32];
};
static_assert(sizeof(MsgHelloAck) == 40, "MsgHelloAck size mismatch");

struct MsgPingPong {
    uint64_t timestamp_ms;
};
static_assert(sizeof(MsgPingPong) == 8, "MsgPingPong size mismatch");

struct MsgMatchStart {
    uint32_t match_id;
    uint32_t session_seed;
    int32_t  round_num;
    int32_t  host_alc_max;
    int32_t  client_alc_max;
    uint8_t  host_goes_first;
    uint8_t  reserved[3];
};
static_assert(sizeof(MsgMatchStart) == 24, "MsgMatchStart size mismatch");

constexpr uint32_t MAX_SYNC_GLASSES = 8;

struct GlassSlotEntry {
    int32_t drink_id;
    int32_t alcohol;
    float   multiplier;
    uint8_t flags; // bit0: opened_to_player, bit1: known_to_player, bit2: known_to_bartender
    uint8_t reserved[3];
};
static_assert(sizeof(GlassSlotEntry) == 16, "GlassSlotEntry size mismatch");

struct MsgBoardSync {
    int32_t        turn;
    int32_t        phase;
    uint8_t        glass_count;
    uint8_t        reason; // 0=shuffle, 1=trick_mutation, 2=manual_resync
    uint8_t        reserved[2];
    GlassSlotEntry glasses[MAX_SYNC_GLASSES];
};
static_assert(sizeof(MsgBoardSync) == 12 + 16 * MAX_SYNC_GLASSES, "MsgBoardSync size mismatch");

struct MsgCoinFlip {
    int32_t turn;
    uint8_t host_won_coin; // 1 = Host selects glass first; 0 = Client selects glass first
    uint8_t reserved[3];
};
static_assert(sizeof(MsgCoinFlip) == 8, "MsgCoinFlip size mismatch");

struct MsgGlassSelect {
    int32_t turn;
    int32_t glass_index; // 0=Left, 1=Center, 2=Right
    int32_t drink_id;
    int32_t seq_in_turn; // 0 = first pick, 1 = second pick
};
static_assert(sizeof(MsgGlassSelect) == 16, "MsgGlassSelect size mismatch");

struct MsgDrinkPlayed {
    int32_t turn;
    int32_t drink_id;
};
static_assert(sizeof(MsgDrinkPlayed) == 8, "MsgDrinkPlayed size mismatch");

struct MsgTrickUsed {
    int32_t turn;
    int32_t skill_item_id;
    int32_t target_glass_index;
};
static_assert(sizeof(MsgTrickUsed) == 12, "MsgTrickUsed size mismatch");

struct MsgFamSkillSync {
    int32_t turn;
    int32_t fam_skill_id;
};
static_assert(sizeof(MsgFamSkillSync) == 8, "MsgFamSkillSync size mismatch");

struct MsgStatusSync {
    int32_t turn;
    int32_t sender_alcohol;
    int32_t sender_alcohol_max;
    int32_t sender_tp;
    int32_t opp_alcohol;
    int32_t opp_alcohol_max;
    uint8_t sender_busted;
    uint8_t opp_busted;
    uint8_t reserved[2];
};
static_assert(sizeof(MsgStatusSync) == 28, "MsgStatusSync size mismatch");

struct MsgChat {
    char text[128];
};
static_assert(sizeof(MsgChat) == 128, "MsgChat size mismatch");

struct MsgDisconnect {
    uint32_t reason;
};
static_assert(sizeof(MsgDisconnect) == 4, "MsgDisconnect size mismatch");

#pragma pack(pop)

// ----------------------------------------------------------------------------
// v2 message payloads
// ----------------------------------------------------------------------------

struct MsgResyncRequest {
    uint32_t match_id = 0;
    uint32_t current_revision = 0;
    uint32_t reason = 0;
};

struct MsgDeckSync {
    int32_t turn = 0;
    std::vector<int32_t> deck_drink_ids;
    std::vector<int32_t> discard_drink_ids;
};

struct MsgDeckMutation {
    int32_t turn = 0;
    int32_t drink_id = 0;
    uint8_t is_bless = 0; // 0 = ban, 1 = bless
    uint8_t reserved[3] = {0, 0, 0};
};

struct MsgCardInventorySync {
    int32_t turn = 0;
    std::vector<int32_t> equipped_skill_ids;
    std::vector<int32_t> equipped_ranks;
    std::vector<int32_t> drink_hand_ids;
};

struct MsgTrickCanceled {
    int32_t turn = 0;
    int32_t skill_item_id = 0;
    uint32_t reason = 0;
};

struct MsgCardStateSync {
    int32_t turn = 0;
    std::vector<int32_t> sealed_skill_ids;
    std::vector<int32_t> face_down_skill_ids;
};

struct MsgCoinSync {
    uint8_t slot = 0; // PlayerSlot
    uint8_t fair_pvp_baseline = 0;
    uint8_t reserved[2] = {0, 0};
    int64_t balance = 0;
    int64_t delta = 0;
    uint32_t reason = 0;
    float coin_gain_mult = 1.0f;
    float coin_used_mult = 1.0f;
    float fam_coin_gain_mult = 1.0f;
};

struct MsgRuleStateSync {
    int32_t turn = 0;
    int32_t gauge = 0;
    int32_t gauge_max = 0;
    int32_t primary_id = 0;
    int32_t partner_id = 0;
    int32_t last_suggested_id = 0;
    int32_t last_suggested_partner_id = 0;
    int32_t reroll_cost_paid = 0;
    uint8_t is_reroll = 0;
    uint8_t reserved[3] = {0, 0, 0};
    std::vector<int32_t> active_skill_ids;
};

struct DrinkerState {
    uint8_t busted = 0;
    uint8_t alcohol_state = 0;
    uint8_t reserved[2] = {0, 0};
    int32_t alcohol_current = 0;
    int32_t alcohol_previous = 0;
    int32_t alcohol_max = 0;
    float alcohol_percent = 0.0f;
    int32_t level = 0;
    int32_t total_tp = 0;
    int32_t total_alcohol_consumed = 0;
    int32_t last_drink_power = 0;
    int32_t lp = 0;
    int32_t max_lp = 0;
};

struct MsgAlcoholFullSync {
    int32_t turn = 0;
    uint8_t slot = 0; // PlayerSlot
    uint8_t cool_off_override = 0;
    uint8_t is_recover_coin_flip = 0;
    uint8_t is_reverse_glass_select = 0;
    uint8_t is_finished_1st_cheer = 0;
    uint8_t reserved[3] = {0, 0, 0};
    DrinkerState drinker;
};

constexpr uint32_t SOUL_RAW_STATE_BYTES = 0x68u;

struct SoulModifierTotalsState {
    int32_t alcohol_max_bonus = 0;
    int32_t free_change_count_bonus = 0;
    int32_t hand_limit_bonus = 0;
    int32_t required_alcohol_offset = 0;
    float coin_gained_multiplier = 1.0f;
    uint8_t raw_passive_bytes[SOUL_RAW_STATE_BYTES] = {};
    uint8_t raw_round_bytes[SOUL_RAW_STATE_BYTES] = {};
    std::vector<int32_t> acquired_soul_ids;
    std::vector<int32_t> acquired_soul_counts;
    uint8_t is_reset = 0;
    uint8_t fair_pvp_baseline = 0;
    uint8_t reserved[2] = {0, 0};
};

struct MsgSoulSync {
    uint8_t slot = 0; // PlayerSlot
    uint8_t reserved[3] = {0, 0, 0};
    SoulModifierTotalsState state;
};

// ----------------------------------------------------------------------------
// Explicit little-endian ByteWriter / ByteReader
// ----------------------------------------------------------------------------

class ByteWriter {
public:
    void write_u8(uint8_t v) { buf_.push_back(v); }

    void write_u16(uint16_t v) {
        buf_.push_back(static_cast<uint8_t>(v & 0xFFu));
        buf_.push_back(static_cast<uint8_t>((v >> 8) & 0xFFu));
    }

    void write_u32(uint32_t v) {
        buf_.push_back(static_cast<uint8_t>(v & 0xFFu));
        buf_.push_back(static_cast<uint8_t>((v >> 8) & 0xFFu));
        buf_.push_back(static_cast<uint8_t>((v >> 16) & 0xFFu));
        buf_.push_back(static_cast<uint8_t>((v >> 24) & 0xFFu));
    }

    void write_i32(int32_t v) {
        uint32_t u = 0;
        std::memcpy(&u, &v, sizeof(u));
        write_u32(u);
    }

    void write_u64(uint64_t v) {
        for (int i = 0; i < 8; ++i) {
            buf_.push_back(static_cast<uint8_t>((v >> (i * 8)) & 0xFFu));
        }
    }

    void write_i64(int64_t v) {
        uint64_t u = 0;
        std::memcpy(&u, &v, sizeof(u));
        write_u64(u);
    }

    void write_f32(float v) {
        uint32_t u = 0;
        std::memcpy(&u, &v, sizeof(u));
        write_u32(u);
    }

    void write_bool(bool v) { write_u8(v ? 1u : 0u); }

    void write_bytes(const void* data, size_t len) {
        if (len == 0 || data == nullptr) return;
        const auto* bytes = static_cast<const uint8_t*>(data);
        buf_.insert(buf_.end(), bytes, bytes + len);
    }

    const std::vector<uint8_t>& bytes() const { return buf_; }
    std::vector<uint8_t> take() { return std::move(buf_); }
    size_t size() const { return buf_.size(); }

private:
    std::vector<uint8_t> buf_;
};

class ByteReader {
public:
    ByteReader(const uint8_t* data, size_t len)
        : data_(data), len_(len), pos_(0) {}

    explicit ByteReader(const std::vector<uint8_t>& buf)
        : data_(buf.data()), len_(buf.size()), pos_(0) {}

    bool read_u8(uint8_t& out) {
        if (!can_read(1)) return false;
        out = data_[pos_++];
        return true;
    }

    bool read_u16(uint16_t& out) {
        if (!can_read(2)) return false;
        out = static_cast<uint16_t>(data_[pos_]) |
              static_cast<uint16_t>(static_cast<uint16_t>(data_[pos_ + 1]) << 8);
        pos_ += 2;
        return true;
    }

    bool read_u32(uint32_t& out) {
        if (!can_read(4)) return false;
        out = static_cast<uint32_t>(data_[pos_]) |
              (static_cast<uint32_t>(data_[pos_ + 1]) << 8) |
              (static_cast<uint32_t>(data_[pos_ + 2]) << 16) |
              (static_cast<uint32_t>(data_[pos_ + 3]) << 24);
        pos_ += 4;
        return true;
    }

    bool read_i32(int32_t& out) {
        uint32_t u = 0;
        if (!read_u32(u)) return false;
        std::memcpy(&out, &u, sizeof(out));
        return true;
    }

    bool read_u64(uint64_t& out) {
        if (!can_read(8)) return false;
        uint64_t v = 0;
        for (int i = 0; i < 8; ++i) {
            v |= static_cast<uint64_t>(data_[pos_ + static_cast<size_t>(i)]) << (i * 8);
        }
        pos_ += 8;
        out = v;
        return true;
    }

    bool read_i64(int64_t& out) {
        uint64_t u = 0;
        if (!read_u64(u)) return false;
        std::memcpy(&out, &u, sizeof(out));
        return true;
    }

    bool read_f32(float& out) {
        uint32_t u = 0;
        if (!read_u32(u)) return false;
        std::memcpy(&out, &u, sizeof(out));
        return true;
    }

    bool read_bool(bool& out) {
        uint8_t b = 0;
        if (!read_u8(b)) return false;
        if (b > 1u) return false;
        out = (b != 0);
        return true;
    }

    bool read_bytes(void* dst, size_t len) {
        if (len == 0) return true;
        if (dst == nullptr || !can_read(len)) return false;
        std::memcpy(dst, data_ + pos_, len);
        pos_ += len;
        return true;
    }

    size_t remaining() const { return len_ - pos_; }
    size_t offset() const { return pos_; }

private:
    bool can_read(size_t n) const { return n <= len_ - pos_; }

    const uint8_t* data_;
    size_t len_;
    size_t pos_;
};

// ----------------------------------------------------------------------------
// Thread-safe CRC32 (IEEE 802.3 polynomial 0xEDB88320)
// ----------------------------------------------------------------------------

inline uint32_t compute_crc32(const void* data, size_t len) {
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

struct DecodedPacket {
    MsgType              type{};
    uint32_t             seq = 0;
    std::vector<uint8_t> payload;
};

inline void encode_frame(MsgType type, uint32_t seq, const void* payload, uint32_t len, std::vector<uint8_t>& out) {
    ByteWriter w;
    w.write_u32(PROTOCOL_MAGIC);
    w.write_u16(PROTOCOL_VERSION);
    w.write_u16(static_cast<uint16_t>(type));
    w.write_u32(seq);
    w.write_u32(len);
    if (len > 0 && payload != nullptr) {
        w.write_bytes(payload, len);
    }
    const uint32_t crc = compute_crc32(w.bytes().data(), w.size());
    w.write_u32(crc);
    out = w.take();
}

template <typename T>
inline void encode_struct(MsgType type, uint32_t seq, const T& obj, std::vector<uint8_t>& out) {
    encode_frame(type, seq, &obj, static_cast<uint32_t>(sizeof(T)), out);
}

inline void copy_fixed_str(char* dst, size_t dst_size, const std::string& src) {
    if (dst_size == 0) return;
    std::memset(dst, 0, dst_size);
    const size_t n = src.size() < (dst_size - 1) ? src.size() : (dst_size - 1);
    std::memcpy(dst, src.data(), n);
}

// ----------------------------------------------------------------------------
// Per-message payload codecs (implemented in protocol.cpp)
// ----------------------------------------------------------------------------

std::vector<uint8_t> encode_payload(const MsgHello& msg);
bool decode_payload(const uint8_t* data, size_t len, MsgHello& out);

std::vector<uint8_t> encode_payload(const MsgHelloAck& msg);
bool decode_payload(const uint8_t* data, size_t len, MsgHelloAck& out);

std::vector<uint8_t> encode_payload(const MsgPingPong& msg);
bool decode_payload(const uint8_t* data, size_t len, MsgPingPong& out);

std::vector<uint8_t> encode_payload(const MsgDisconnect& msg);
bool decode_payload(const uint8_t* data, size_t len, MsgDisconnect& out);

std::vector<uint8_t> encode_payload(const MsgChat& msg);
bool decode_payload(const uint8_t* data, size_t len, MsgChat& out);

std::vector<uint8_t> encode_payload(const MsgMatchStart& msg);
bool decode_payload(const uint8_t* data, size_t len, MsgMatchStart& out);

std::vector<uint8_t> encode_payload(const MsgResyncRequest& msg);
bool decode_payload(const uint8_t* data, size_t len, MsgResyncRequest& out);

std::vector<uint8_t> encode_payload(const MsgDeckSync& msg);
bool decode_payload(const uint8_t* data, size_t len, MsgDeckSync& out);

std::vector<uint8_t> encode_payload(const MsgBoardSync& msg);
bool decode_payload(const uint8_t* data, size_t len, MsgBoardSync& out);

std::vector<uint8_t> encode_payload(const MsgCoinFlip& msg);
bool decode_payload(const uint8_t* data, size_t len, MsgCoinFlip& out);

std::vector<uint8_t> encode_payload(const MsgGlassSelect& msg);
bool decode_payload(const uint8_t* data, size_t len, MsgGlassSelect& out);

std::vector<uint8_t> encode_payload(const MsgDrinkPlayed& msg);
bool decode_payload(const uint8_t* data, size_t len, MsgDrinkPlayed& out);

std::vector<uint8_t> encode_payload(const MsgTrickUsed& msg);
bool decode_payload(const uint8_t* data, size_t len, MsgTrickUsed& out);

std::vector<uint8_t> encode_payload(const MsgTrickCanceled& msg);
bool decode_payload(const uint8_t* data, size_t len, MsgTrickCanceled& out);

std::vector<uint8_t> encode_payload(const MsgFamSkillSync& msg);
bool decode_payload(const uint8_t* data, size_t len, MsgFamSkillSync& out);

std::vector<uint8_t> encode_payload(const MsgStatusSync& msg);
bool decode_payload(const uint8_t* data, size_t len, MsgStatusSync& out);

std::vector<uint8_t> encode_payload(const MsgDeckMutation& msg);
bool decode_payload(const uint8_t* data, size_t len, MsgDeckMutation& out);

std::vector<uint8_t> encode_payload(const MsgCardInventorySync& msg);
bool decode_payload(const uint8_t* data, size_t len, MsgCardInventorySync& out);

std::vector<uint8_t> encode_payload(const MsgCardStateSync& msg);
bool decode_payload(const uint8_t* data, size_t len, MsgCardStateSync& out);

std::vector<uint8_t> encode_payload(const MsgCoinSync& msg);
bool decode_payload(const uint8_t* data, size_t len, MsgCoinSync& out);

std::vector<uint8_t> encode_payload(const MsgRuleStateSync& msg);
bool decode_payload(const uint8_t* data, size_t len, MsgRuleStateSync& out);

std::vector<uint8_t> encode_payload(const MsgAlcoholFullSync& msg);
bool decode_payload(const uint8_t* data, size_t len, MsgAlcoholFullSync& out);

std::vector<uint8_t> encode_payload(const MsgSoulSync& msg);
bool decode_payload(const uint8_t* data, size_t len, MsgSoulSync& out);

template <typename T>
inline void encode_message(MsgType type, uint32_t seq, const T& msg, std::vector<uint8_t>& out) {
    const std::vector<uint8_t> payload = encode_payload(msg);
    encode_frame(type, seq, payload.data(), static_cast<uint32_t>(payload.size()), out);
}

template <typename T>
inline bool decode_message(const DecodedPacket& pkt, MsgType expected, T& out) {
    if (pkt.type != expected) return false;
    return decode_payload(pkt.payload.data(), pkt.payload.size(), out);
}

} // namespace pgmp

#include "stream_decoder.hpp"
