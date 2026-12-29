#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace pgmp::pvp::detail {

inline void put_u8(std::vector<uint8_t>& out, uint8_t value) {
    out.push_back(value);
}

inline void put_u16(std::vector<uint8_t>& out, uint16_t value) {
    out.push_back(static_cast<uint8_t>(value & 0xFFu));
    out.push_back(static_cast<uint8_t>((value >> 8) & 0xFFu));
}

inline void put_u32(std::vector<uint8_t>& out, uint32_t value) {
    for (int shift = 0; shift < 32; shift += 8) {
        out.push_back(static_cast<uint8_t>((value >> shift) & 0xFFu));
    }
}

inline void put_u64(std::vector<uint8_t>& out, uint64_t value) {
    for (int shift = 0; shift < 64; shift += 8) {
        out.push_back(static_cast<uint8_t>((value >> shift) & 0xFFu));
    }
}

inline void put_i8(std::vector<uint8_t>& out, int8_t value) {
    put_u8(out, static_cast<uint8_t>(value));
}

inline void put_i16(std::vector<uint8_t>& out, int16_t value) {
    put_u16(out, static_cast<uint16_t>(value));
}

inline void put_i32(std::vector<uint8_t>& out, int32_t value) {
    put_u32(out, static_cast<uint32_t>(value));
}

inline void put_i64(std::vector<uint8_t>& out, int64_t value) {
    put_u64(out, static_cast<uint64_t>(value));
}

inline void put_bool(std::vector<uint8_t>& out, bool value) {
    put_u8(out, value ? 1u : 0u);
}

inline void put_str(std::vector<uint8_t>& out, const std::string& value) {
    put_u32(out, static_cast<uint32_t>(value.size()));
    out.insert(out.end(), value.begin(), value.end());
}

struct Reader {
    const uint8_t* p = nullptr;
    const uint8_t* end = nullptr;
    bool ok = true;

    Reader(const uint8_t* data, size_t size)
        : p(data), end(data == nullptr ? nullptr : data + size) {}

    size_t remaining() const {
        return p == nullptr || p > end ? 0u : static_cast<size_t>(end - p);
    }

    bool skip(size_t count) {
        if (!ok || remaining() < count) {
            ok = false;
            return false;
        }
        p += count;
        return true;
    }

    bool get_u8(uint8_t& value) {
        if (!ok || remaining() < 1) {
            ok = false;
            return false;
        }
        value = *p++;
        return true;
    }

    bool get_u16(uint16_t& value) {
        uint32_t wide = 0;
        if (!get_u32_low(wide, 2)) {
            return false;
        }
        value = static_cast<uint16_t>(wide);
        return true;
    }

    bool get_u32(uint32_t& value) {
        return get_u32_low(value, 4);
    }

    bool get_u32_low(uint32_t& value, int bytes) {
        if (!ok || remaining() < static_cast<size_t>(bytes)) {
            ok = false;
            return false;
        }
        uint32_t result = 0;
        for (int i = 0; i < bytes; ++i) {
            result |= static_cast<uint32_t>(p[i]) << (8 * i);
        }
        p += bytes;
        value = result;
        return true;
    }

    bool get_u64(uint64_t& value) {
        if (!ok || remaining() < 8) {
            ok = false;
            return false;
        }
        uint64_t result = 0;
        for (int i = 0; i < 8; ++i) {
            result |= static_cast<uint64_t>(p[i]) << (8 * i);
        }
        p += 8;
        value = result;
        return true;
    }

    bool get_i8(int8_t& value) {
        uint8_t raw = 0;
        if (!get_u8(raw)) {
            return false;
        }
        value = static_cast<int8_t>(raw);
        return true;
    }

    bool get_i16(int16_t& value) {
        uint16_t raw = 0;
        if (!get_u16(raw)) {
            return false;
        }
        value = static_cast<int16_t>(raw);
        return true;
    }

    bool get_i32(int32_t& value) {
        uint32_t raw = 0;
        if (!get_u32(raw)) {
            return false;
        }
        value = static_cast<int32_t>(raw);
        return true;
    }

    bool get_i64(int64_t& value) {
        uint64_t raw = 0;
        if (!get_u64(raw)) {
            return false;
        }
        value = static_cast<int64_t>(raw);
        return true;
    }

    bool get_bool(bool& value) {
        uint8_t raw = 0;
        if (!get_u8(raw) || raw > 1) {
            ok = false;
            return false;
        }
        value = raw != 0;
        return true;
    }

    bool get_str(std::string& value) {
        uint32_t length = 0;
        if (!get_u32(length) || length > 4096u || remaining() < length) {
            ok = false;
            return false;
        }
        value.assign(reinterpret_cast<const char*>(p), length);
        p += length;
        return true;
    }
};

} // namespace pgmp::pvp::detail
