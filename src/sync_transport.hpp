#pragma once

#include "protocol.hpp"

#include <cstdint>
#include <vector>

namespace pgmp {

class ISyncTransport {
public:
    virtual ~ISyncTransport() = default;

    virtual bool send_raw(MsgType type, const void* payload, uint32_t len) = 0;
    virtual bool is_connected() const = 0;
    virtual Role role() const = 0;
    virtual uint32_t session_seed() const = 0;

    template <typename T>
    bool send_struct(MsgType type, const T& obj) {
        return send_raw(type, &obj, static_cast<uint32_t>(sizeof(T)));
    }

    template <typename T>
    bool send_message(MsgType type, const T& obj) {
        const std::vector<uint8_t> payload = encode_payload(obj);
        return send_raw(type, payload.data(), static_cast<uint32_t>(payload.size()));
    }
};

} // namespace pgmp
