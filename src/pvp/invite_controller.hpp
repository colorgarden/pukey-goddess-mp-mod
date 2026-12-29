#pragma once

#include "../pgmpx/messages.hpp"

#include <cstdint>

namespace pgmp::pvp {

enum class InviteState : uint8_t {
    Idle = 0,
    OutgoingPending,
    IncomingPending,
    Accepted,
    Cancelled,
};

enum class InviteError : uint8_t {
    None = 0,
    NotInLobby,
    PeerNotReady,
    OfferAlreadyActive,
    NoActiveOffer,
    InviteIdMismatch,
    SettingsDrift,
    ProfileDrift,
    TimedOut,
};

enum class InviteCancelReason : uint8_t {
    None = 0,
    Timeout,
    SettingsChanged,
    Disconnected,
    PhaseLeft,
    Rejected,
};

struct InviteContext {
    uint32_t settings_revision = 0;
    uint32_t profile_hash = 0;
    bool local_lobby_ready = true;
    bool remote_lobby_ready = true;
    uint32_t timeout_ms = static_cast<uint32_t>(10000);
    uint64_t now_ms = 0;
};

struct InviteResult {
    bool ok = false;
    InviteError error = InviteError::None;
};

class InviteController {
public:
    static constexpr uint64_t kDefaultTimeoutMs = 10000;

    InviteState state() const { return state_; }
    bool is_pending() const {
        return state_ == InviteState::OutgoingPending || state_ == InviteState::IncomingPending;
    }
    bool is_outgoing() const { return state_ == InviteState::OutgoingPending; }
    bool is_incoming() const { return state_ == InviteState::IncomingPending; }
    uint32_t active_invite_id() const { return active_invite_id_; }
    uint32_t last_invite_id() const { return last_invite_id_; }
    uint32_t settings_revision() const { return settings_revision_; }
    uint32_t profile_hash() const { return profile_hash_; }
    uint64_t deadline_ms() const { return deadline_ms_; }
    uint64_t timeout_ms() const { return timeout_ms_; }
    InviteCancelReason last_cancel_reason() const { return last_cancel_reason_; }
    const pgmp::v3::InviteOfferV3& last_offer() const { return last_offer_; }
    const pgmp::v3::InviteResponseV3& last_response() const { return last_response_; }

    InviteResult send_offer(const InviteContext& ctx, pgmp::v3::InviteOfferV3& out);
    InviteResult on_offer_received(const pgmp::v3::InviteOfferV3& offer, const InviteContext& ctx);
    InviteResult accept_incoming(const InviteContext& ctx, pgmp::v3::InviteResponseV3& out);
    InviteResult reject_incoming(const InviteContext& ctx,
                                 pgmp::v3::InviteResponseV3& out,
                                 pgmp::v3::InviteRejectReasonV3 reason =
                                     pgmp::v3::InviteRejectReasonV3::Declined);
    InviteResult on_response_received(const pgmp::v3::InviteResponseV3& resp,
                                      const InviteContext& ctx);

    InviteResult cancel_on_settings_change();
    InviteResult cancel_on_disconnect();
    InviteResult cancel_on_phase_leave();

    // Returns true when a pending offer expired on this call.
    bool tick(uint64_t now_ms);

    // Terminal states return to Idle so a new offer can be sent.
    bool reset_to_idle();

    pgmp::v3::InviteCancelV3 make_cancel_message(uint32_t reason) const;

private:
    InviteResult cancel_internal(InviteCancelReason reason);
    uint64_t effective_timeout(uint32_t requested_ms) const;

    InviteState state_ = InviteState::Idle;
    uint32_t active_invite_id_ = 0;
    uint32_t last_invite_id_ = 0;
    uint32_t next_invite_id_ = 0;
    uint32_t settings_revision_ = 0;
    uint32_t profile_hash_ = 0;
    uint32_t timeout_ms_ = static_cast<uint32_t>(kDefaultTimeoutMs);
    uint64_t deadline_ms_ = 0;
    InviteCancelReason last_cancel_reason_ = InviteCancelReason::None;
    pgmp::v3::InviteOfferV3 last_offer_{};
    pgmp::v3::InviteResponseV3 last_response_{};
};

} // namespace pgmp::pvp
