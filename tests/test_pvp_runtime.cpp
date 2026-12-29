// allow: SIZE_OK — two-instance live loopback TCP PvpRuntime end-to-end suite
#include "../src/pvp/pvp_runtime.hpp"

#include "../src/pgmpx/messages.hpp"
#include "../src/pgmpx/session.hpp"
#include "../src/pvp/duel_catalog.hpp"
#include "../src/pvp/duel_hash.hpp"
#include "../src/pvp/duel_rules.hpp"
#include "../src/pvp/fair_profile.hpp"
#include "../src/pvp/session_recovery.hpp"
#include "lobby_world_fakes.hpp"
#include "test_support.hpp"

#include <cstdint>
#include <cstdio>
#include <exception>
#include <functional>
#include <string>
#include <vector>

using namespace pgmp::pvp;
using namespace pgmp::v3;

namespace {

struct PumpClock {
    uint64_t now = 1000;
};

uint64_t next_input_id() {
    static uint64_t counter = 0x6100000000000000ULL;
    return ++counter;
}

void require_pump(PvpRuntime& host,
                  PvpRuntime& client,
                  PumpClock& clock,
                  const std::function<bool()>& done,
                  int max_iters = 20000) {
    if (done()) {
        return;
    }
    for (int i = 0; i < max_iters; ++i) {
        clock.now += 10;
        host.tick_game_thread(clock.now);
        client.tick_game_thread(clock.now);
        if (done()) {
            return;
        }
    }
    PGMP_ASSERT(done());
}

void pump_sync(PvpRuntime& host,
               PvpRuntime& client,
               PumpClock& clock,
               uint64_t expected_revision) {
    require_pump(host, client, clock, [&]() {
        if (!host.authority() || !host.authority()->initialized()) return false;
        if (host.authority()->state().revision != expected_revision) return false;
        if (!client.mirror() || !client.mirror()->has_state()) return false;
        if (client.mirror()->revision() != expected_revision) return false;
        if (client.mirror()->state_hash() != host.authority()->client_view_hash()) {
            return false;
        }
        if (host.current_frame().revision != expected_revision) return false;
        if (client.current_frame().revision != expected_revision) return false;
        if (host.current_frame().paused || client.current_frame().paused) return false;
        if (host.native_stage_ue().state() != StageLifecycleState::Active) return false;
        if (client.native_stage_ue().state() != StageLifecycleState::Active) return false;
        return true;
    });
}

void inject_event(PvpRuntime& rt,
                  StageInputKind kind,
                  int32_t arg0 = 0,
                  int32_t arg1 = 0,
                  int32_t arg2 = 0) {
    const StageFrame frame = rt.current_frame();
    PGMP_ASSERT(frame.revision != 0);
    PGMP_ASSERT(!frame.paused);
    PGMP_ASSERT(rt.native_stage_ue().state() == StageLifecycleState::Active);
    StageInputEvent event;
    event.input_id = next_input_id();
    event.expected_revision = frame.revision;
    event.request_id = frame.prompt.request_id;
    event.kind = kind;
    event.arg0 = arg0;
    event.arg1 = arg1;
    event.arg2 = arg2;
    PGMP_ASSERT(rt.native_stage_ue().inject_input(event));
}

FairProfile make_test_profile(int32_t alcohol_max,
                              int32_t starting_coins,
                              int32_t fam_starting_coins,
                              std::vector<uint32_t> drinks,
                              std::vector<uint32_t> cards,
                              int32_t initial_hand_count,
                              int32_t base_hand_limit) {
    FairProfile profile = make_default_fair_profile();
    profile.alcohol_max = alcohol_max;
    profile.starting_coins = starting_coins;
    profile.fam_starting_coins = fam_starting_coins;
    profile.unlocked_drink_ids = std::move(drinks);
    profile.unlocked_card_ids = std::move(cards);
    profile.card_ranks.clear();
    profile.initial_hand_count = initial_hand_count;
    profile.base_hand_limit = base_hand_limit;
    return profile;
}

bool contains_u32(const std::vector<uint32_t>& values, uint32_t wanted) {
    for (uint32_t value : values) {
        if (value == wanted) return true;
    }
    return false;
}

} // namespace

void run_pvp_runtime_tests() {
    PvpRuntime host_rt;
    PvpRuntime client_rt;
    host_rt.set_role(true);
    client_rt.set_role(false);
    PGMP_ASSERT(host_rt.initialize(0));
    PGMP_ASSERT(client_rt.initialize(0));

    const std::string lobby_map = "/Game/Bacchus/Maps/Sandbox/MainGame/LV_Sandbox_MainGame";
    host_rt.configure_defaults("Hostess", "0.0.0.0", 25565);
    client_rt.configure_defaults("Drinker", "127.0.0.1", 25565);
    const FairProfile profile = make_test_profile(
        11, 999, 999, {50u}, {1u, 2u, 3u}, 5, 10);
    PGMP_ASSERT(validate_fair_profile(profile));
    PGMP_ASSERT(host_rt.room_model().set_mode(PvpMode::ModeA_Symmetric));
    PGMP_ASSERT(host_rt.room_model().set_profile(profile));

    uint16_t bound_port = 0;
    PGMP_ASSERT(host_rt.start_host_v3(0, "Hostess", &bound_port));
    PGMP_ASSERT(bound_port != 0);
    PGMP_ASSERT(!host_rt.is_v3_connected());
    PGMP_ASSERT(!host_rt.v3_status_text().empty());
    PGMP_ASSERT(client_rt.start_client_v3("127.0.0.1", bound_port, "Drinker"));
    PGMP_ASSERT(!client_rt.v3_status_text().empty());

    PumpClock clock;
    require_pump(host_rt, client_rt, clock, [&]() {
        return host_rt.is_v3_connected() && client_rt.is_v3_connected();
    });

    // 1) Client receives LobbyEnterV3, travels to LobbyReady, and is fenced.
    require_pump(host_rt, client_rt, clock, [&]() {
        if (!host_rt.world_link() || !client_rt.world_link()) return false;
        if (!host_rt.world_link()->in_idle_lobby()) return false;
        if (!client_rt.world_link()->in_idle_lobby()) return false;
        if (client_rt.world_link()->travel().state() != TravelState::Ready &&
            !client_rt.world_link()->in_idle_lobby()) {
            return false;
        }
        if (host_rt.host_recovery() &&
            host_rt.host_recovery()->phase() != RecoveryPhase::LobbyIdle) {
            return false;
        }
        if (client_rt.client_recovery() &&
            client_rt.client_recovery()->phase() != RecoveryPhase::LobbyIdle) {
            return false;
        }
        return true;
    });
    PGMP_ASSERT_EQ(client_rt.native_stage_ue().current_map_path(), lobby_map);
    PGMP_ASSERT(client_rt.should_block_native_interact());
    PGMP_ASSERT(!host_rt.should_block_native_interact());
    PGMP_ASSERT(client_rt.world_link()->travel_generation() >= 1u);

    // Presence exchange spawns the remote avatar proxy with the peer nameplate.
    require_pump(host_rt, client_rt, clock, [&]() {
        const ActiveProxyVisuals client_view =
            client_rt.native_stage_ue().active_proxy_visuals();
        const ActiveProxyVisuals host_view =
            host_rt.native_stage_ue().active_proxy_visuals();
        return client_view.active && host_view.active;
    });
    PGMP_ASSERT_EQ(client_rt.native_stage_ue().active_proxy_visuals().spec.display_name,
                   std::string("Hostess"));
    PGMP_ASSERT_EQ(host_rt.native_stage_ue().active_proxy_visuals().spec.display_name,
                   std::string("Drinker"));

    // 2) Host sends E invite -> Client accepts -> Host starts Mode A match.
    PGMP_ASSERT(host_rt.send_lobby_invite(clock.now));
    require_pump(host_rt, client_rt, clock, [&]() {
        return client_rt.has_pending_incoming_invite();
    });
    PGMP_ASSERT(client_rt.accept_lobby_invite(clock.now));
    require_pump(host_rt, client_rt, clock, [&]() {
        return host_rt.authority() && host_rt.authority()->initialized() &&
               client_rt.mirror() && client_rt.mirror()->has_state() &&
               client_rt.mirror()->state_hash() ==
                   host_rt.authority()->client_view_hash();
    });
    pump_sync(host_rt, client_rt, clock, host_rt.authority()->state().revision);

    PGMP_ASSERT_EQ(host_rt.room_model().lock_state(), RoomLockState::LockedByMatch);
    PGMP_ASSERT_EQ(client_rt.room_model().lock_state(), RoomLockState::LockedByMatch);
    PGMP_ASSERT(client_rt.should_block_native_interact());
    PGMP_ASSERT(host_rt.has_active_match());
    PGMP_ASSERT(client_rt.has_active_match());

    // Redacted snapshot: host private hand is face-down/card-masked on Client's mirror.
    {
        const DuelState& host_state = host_rt.authority()->state();
        const DuelState& mirror_state = client_rt.mirror()->state();
        PGMP_ASSERT(!host_state.seats[0].hand.empty());
        PGMP_ASSERT_EQ(mirror_state.seats[0].hand.size(), host_state.seats[0].hand.size());
        for (const CardInstance& card : host_state.seats[0].hand) {
            PGMP_ASSERT(!card.face_down);
        }
        for (const CardInstance& card : mirror_state.seats[0].hand) {
            PGMP_ASSERT(card.face_down);
            if (card.card_id != 101u && card.card_id != 201u) {
                PGMP_ASSERT_EQ(card.card_id, 1u);
                PGMP_ASSERT_EQ(card.rank, static_cast<uint8_t>(1));
            }
        }
        PGMP_ASSERT_EQ(mirror_state.seats[1].hand.size(), host_state.seats[1].hand.size());
        for (size_t i = 0; i < host_state.seats[1].hand.size(); ++i) {
            PGMP_ASSERT_EQ(mirror_state.seats[1].hand[i].instance_id,
                           host_state.seats[1].hand[i].instance_id);
            PGMP_ASSERT_EQ(mirror_state.seats[1].hand[i].card_id,
                           host_state.seats[1].hand[i].card_id);
            PGMP_ASSERT(!mirror_state.seats[1].hand[i].face_down);
        }
    }

    // 3) Drive Mode A over real TCP: client plays targeted HeavenOrHell (arg2=1),
    //    both finish round, bust -> MatchEnd -> LeaveMatch -> ReturnToLobby.
    DefaultEffectExecutor executor;
    bool played_heaven = false;
    bool secret_commit_checked = false;
    int32_t heaven_target = -1;

    for (int step = 0; step < 2000; ++step) {
        const DuelState snapshot = host_rt.authority()->state();
        if (snapshot.outcome != MatchOutcome::Ongoing ||
            snapshot.phase == DuelPhase::MatchEnd) {
            break;
        }
        pump_sync(host_rt, client_rt, clock, snapshot.revision);
        const DuelState& current = host_rt.authority()->state();
        if (current.outcome != MatchOutcome::Ongoing ||
            current.phase == DuelPhase::MatchEnd) {
            break;
        }
        if (!secret_commit_checked && current.phase == DuelPhase::GlassCommitSecond &&
            current.first_seat == SeatId::Host && current.glass_commit_seat0 >= 0) {
            const DuelState& mirror_state = client_rt.mirror()->state();
            PGMP_ASSERT_EQ(mirror_state.glass_commit_seat0, static_cast<int8_t>(-1));
            for (const GlassState& glass : mirror_state.board) {
                PGMP_ASSERT_EQ(glass.drink_id, 0u);
            }
            PGMP_ASSERT_EQ(client_rt.mirror()->state_hash(),
                           host_rt.authority()->client_view_hash());
            secret_commit_checked = true;
        }

        const PendingDecision pending = current.pending_decision;
        PGMP_ASSERT(pending.active);
        StageInputKind action = StageInputKind::EndCardPhase;
        int32_t arg0 = 0;
        int32_t arg1 = 0;
        int32_t arg2 = 0;

        if (pending.kind == 1u) {
            action = StageInputKind::DishAccept;
        } else if (pending.kind == 2u) {
            action = StageInputKind::EndCardPhase;
            if (pending.seat == SeatId::Client && !played_heaven &&
                current.first_seat == SeatId::Host) {
                const DuelState& mirror_state = client_rt.mirror()->state();
                uint32_t heaven_instance = 0;
                for (const CardInstance& card : mirror_state.seats[1].hand) {
                    if (card.card_id == 8u && !card.sealed) {
                        heaven_instance = card.instance_id;
                        break;
                    }
                }
                if (heaven_instance != 0) {
                    for (size_t slot = 0; slot < current.board.size(); ++slot) {
                        if (current.board[slot].drink_id == 0u ||
                            current.board[slot].destroyed) {
                            continue;
                        }
                        CardPlayRequest req;
                        req.actor = SeatId::Client;
                        req.instance_id = heaven_instance;
                        req.target_glass = static_cast<int8_t>(slot);
                        req.coin_choice = 1;
                        if (executor.can_play_card(current, req) == TrickDenyReason::None) {
                            action = StageInputKind::PlayCard;
                            arg0 = static_cast<int32_t>(heaven_instance);
                            arg1 = static_cast<int32_t>(slot);
                            arg2 = 1;
                            heaven_target = static_cast<int32_t>(slot);
                            played_heaven = true;
                            break;
                        }
                    }
                }
            }
        } else if (pending.kind == 3u) {
            action = StageInputKind::PickGlass;
            uint32_t chosen = pending.option_ids.empty() ? 0u : pending.option_ids.front();
            if (played_heaven && heaven_target >= 0) {
                for (uint32_t option : pending.option_ids) {
                    if (option == static_cast<uint32_t>(heaven_target)) {
                        chosen = option;
                        break;
                    }
                }
            }
            arg0 = static_cast<int32_t>(chosen);
        } else if (pending.kind == 4u) {
            const uint32_t proposed = current.active_rule_proposal_id;
            const bool dangerous =
                proposed == 1u || proposed == 2u || proposed == 8u ||
                proposed == 10u || proposed == 11u || proposed == 12u ||
                proposed == 13u || proposed == 16u;
            const RuleDef* rule = catalog::find_rule(proposed);
            const int32_t mult = current.coin_used_mult > 0 ? current.coin_used_mult : 1;
            const int32_t cost = rule != nullptr ? static_cast<int32_t>(rule->cost) * mult : 0;
            const int32_t coins =
                current.seats[static_cast<size_t>(pending.seat)].coins;
            if (dangerous && coins >= cost) {
                action = StageInputKind::RerollRule;
            } else {
                action = StageInputKind::AcceptRule;
            }
        }

        const uint64_t revision_before = current.revision;
        const MatchOutcome outcome_before = current.outcome;
        if (pending.seat == SeatId::Host) {
            inject_event(host_rt, action, arg0, arg1, arg2);
        } else {
            inject_event(client_rt, action, arg0, arg1, arg2);
        }
        require_pump(host_rt, client_rt, clock, [&]() {
            const DuelState& st = host_rt.authority()->state();
            return st.revision != revision_before || st.outcome != outcome_before;
        });
        if (action == StageInputKind::PlayCard && heaven_target >= 0) {
            pump_sync(host_rt, client_rt, clock, host_rt.authority()->state().revision);
            const DuelState& after = host_rt.authority()->state();
            PGMP_ASSERT_EQ(after.board[static_cast<size_t>(heaven_target)].drink_id, 40u);
            PGMP_ASSERT_EQ(after.board[static_cast<size_t>(heaven_target)].base_alcohol,
                           static_cast<int16_t>(9));
            PGMP_ASSERT_EQ(
                client_rt.mirror()->state().board[static_cast<size_t>(heaven_target)].drink_id,
                0u);
        }
    }

    PGMP_ASSERT(played_heaven);
    PGMP_ASSERT(secret_commit_checked);
    require_pump(host_rt, client_rt, clock, [&]() {
        if (!host_rt.authority() || !host_rt.authority()->initialized()) return false;
        const DuelState& st = host_rt.authority()->state();
        if (st.phase != DuelPhase::MatchEnd || st.outcome == MatchOutcome::Ongoing) {
            return false;
        }
        if (!client_rt.mirror() || !client_rt.mirror()->match_result_received()) {
            return false;
        }
        if (client_rt.mirror()->state_hash() != host_rt.authority()->client_view_hash()) {
            return false;
        }
        if (host_rt.current_frame().phase != StagePhase::MatchEnd) return false;
        if (client_rt.current_frame().phase != StagePhase::MatchEnd) return false;
        return true;
    });
    PGMP_ASSERT(host_rt.authority()->state().seats[0].drinker.busted ||
                host_rt.authority()->state().seats[1].drinker.busted);
    PGMP_ASSERT_EQ(client_rt.mirror()->match_result().winner_seat == WinnerSeatV3::Draw,
                   host_rt.authority()->state().outcome == MatchOutcome::Draw);

    // LeaveMatch at MatchEnd: Host emits ReturnToLobbyV3; both return to idle lobby.
    inject_event(host_rt, StageInputKind::LeaveMatch, 0, 0, 0);
    require_pump(host_rt, client_rt, clock, [&]() {
        return host_rt.room_model().is_editable() &&
               client_rt.room_model().is_editable() && !host_rt.has_active_match() &&
               !client_rt.has_active_match() && host_rt.world_link() &&
               client_rt.world_link() && host_rt.world_link()->in_idle_lobby() &&
               client_rt.world_link()->in_idle_lobby() &&
               client_rt.mirror() && !client_rt.mirror()->has_state() &&
               host_rt.host_recovery() &&
               host_rt.host_recovery()->phase() == RecoveryPhase::LobbyIdle &&
               client_rt.client_recovery() &&
               client_rt.client_recovery()->phase() == RecoveryPhase::LobbyIdle;
    });
    PGMP_ASSERT(!host_rt.has_active_match());
    PGMP_ASSERT(!client_rt.has_active_match());
    PGMP_ASSERT(client_rt.should_block_native_interact());

    // 4) Mode B over real TCP: CastPaidFamRule -> Host rerolls -> coins non-refundable.
    PGMP_ASSERT(host_rt.room_model().set_mode(PvpMode::ModeB_ClientFam));
    require_pump(host_rt, client_rt, clock, [&]() {
        return client_rt.room_model().mode() == PvpMode::ModeB_ClientFam &&
               client_rt.room_model().settings_revision() ==
                   host_rt.room_model().settings_revision() &&
               client_rt.room_model().profile_hash() ==
                   host_rt.room_model().profile_hash();
    });
    require_pump(host_rt, client_rt, clock, [&]() {
        return host_rt.world_link()->in_idle_lobby() &&
               client_rt.world_link()->in_idle_lobby();
    });

    PGMP_ASSERT(host_rt.send_lobby_invite(clock.now));
    require_pump(host_rt, client_rt, clock, [&]() {
        return client_rt.has_pending_incoming_invite();
    });
    PGMP_ASSERT(client_rt.accept_lobby_invite(clock.now));
    require_pump(host_rt, client_rt, clock, [&]() {
        return host_rt.authority() && host_rt.authority()->initialized() &&
               client_rt.mirror() && client_rt.mirror()->has_state() &&
               client_rt.mirror()->state().mode == PvpMode::ModeB_ClientFam &&
               client_rt.mirror()->state_hash() ==
                   host_rt.authority()->client_view_hash();
    });
    pump_sync(host_rt, client_rt, clock, host_rt.authority()->state().revision);

    const int32_t fam_coins_before = host_rt.authority()->state().seats[1].coins;
    const uint64_t cast_rev_before = host_rt.authority()->state().revision;
    inject_event(client_rt, StageInputKind::CastPaidFamRule, 3, 0, 0);
    require_pump(host_rt, client_rt, clock, [&]() {
        if (!client_rt.mirror() || !client_rt.mirror()->has_state()) return false;
        const DuelState& st = host_rt.authority()->state();
        return st.revision != cast_rev_before &&
               st.seats[1].coins == fam_coins_before - 50 &&
               contains_u32(st.queued_rule_proposals, 3u) &&
               client_rt.mirror()->state_hash() ==
                   host_rt.authority()->client_view_hash() &&
               client_rt.mirror()->state().seats[1].coins == fam_coins_before - 50;
    });
    pump_sync(host_rt, client_rt, clock, host_rt.authority()->state().revision);

    bool host_rerolled = false;
    for (int step = 0; step < 1000; ++step) {
        const DuelState snapshot = host_rt.authority()->state();
        PGMP_ASSERT_EQ(snapshot.outcome, MatchOutcome::Ongoing);
        pump_sync(host_rt, client_rt, clock, snapshot.revision);
        const DuelState& current = host_rt.authority()->state();
        const PendingDecision pending = current.pending_decision;
        PGMP_ASSERT(pending.active);
        if (pending.kind == 4u) {
            PGMP_ASSERT_EQ(pending.seat, SeatId::Host);
            const uint32_t old_proposal = current.active_rule_proposal_id;
            const int32_t host_coins_before = current.seats[0].coins;
            const int32_t client_coins_before = current.seats[1].coins;
            const uint64_t revision_before = current.revision;
            inject_event(host_rt, StageInputKind::RerollRule, 0, 0, 0);
            require_pump(host_rt, client_rt, clock, [&]() {
                const DuelState& st = host_rt.authority()->state();
                return st.revision != revision_before &&
                       st.active_rule_proposal_id != old_proposal &&
                       st.seats[0].coins < host_coins_before &&
                       st.seats[1].coins == client_coins_before &&
                       st.seats[1].coins == fam_coins_before - 50 &&
                       client_rt.mirror()->state_hash() ==
                           host_rt.authority()->client_view_hash() &&
                       client_rt.mirror()->state().seats[1].coins == fam_coins_before - 50;
            });
            host_rerolled = true;
            break;
        }
        StageInputKind action = StageInputKind::EndCardPhase;
        int32_t arg0 = 0;
        if (pending.kind == 1u) {
            action = StageInputKind::DishAccept;
        } else if (pending.kind == 2u) {
            action = StageInputKind::EndCardPhase;
        } else if (pending.kind == 3u) {
            action = StageInputKind::PickGlass;
            arg0 = pending.option_ids.empty() ? 0
                                              : static_cast<int32_t>(pending.option_ids.front());
        } else {
            PGMP_ASSERT(false);
        }
        const uint64_t revision_before = current.revision;
        if (pending.seat == SeatId::Host) {
            inject_event(host_rt, action, arg0, 0, 0);
        } else {
            inject_event(client_rt, action, arg0, 0, 0);
        }
        require_pump(host_rt, client_rt, clock, [&]() {
            return host_rt.authority()->state().revision != revision_before;
        });
    }
    PGMP_ASSERT(host_rerolled);
    pump_sync(host_rt, client_rt, clock, host_rt.authority()->state().revision);

    // 5) Mid-match TCP drop -> Host pauses -> Client reconnects over NEW TCP socket
    //    using the real token received in HelloAckV3 -> snapshot + StateAck -> Resume.
    PGMP_ASSERT(client_rt.client_recovery() != nullptr);
    PGMP_ASSERT(client_rt.client_recovery()->has_resume_token());
    PGMP_ASSERT_EQ(client_rt.client_recovery()->resume_token(),
                   host_rt.host_recovery()->client_resume_token());

    const uint64_t hash_before = host_rt.authority()->state_hash();
    const uint64_t client_view_before = host_rt.authority()->client_view_hash();
    const uint64_t revision_before_drop = host_rt.authority()->state().revision;
    const uint32_t decision_before_drop =
        host_rt.authority()->state().pending_decision.decision_id;
    const int32_t client_coins_before_drop = host_rt.authority()->state().seats[1].coins;
    PGMP_ASSERT_EQ(host_rt.host_recovery()->phase(), RecoveryPhase::MatchActive);

    PGMP_ASSERT(client_rt.start_client_v3("127.0.0.1", bound_port, "Drinker"));
    clock.now += 10;
    host_rt.tick_game_thread(clock.now);
    PGMP_ASSERT_EQ(host_rt.host_recovery()->phase(), RecoveryPhase::PausedForReconnect);
    PGMP_ASSERT(host_rt.authority()->paused());
    PGMP_ASSERT(host_rt.current_frame().paused);

    require_pump(host_rt, client_rt, clock, [&]() {
        if (!host_rt.is_v3_connected() || !client_rt.is_v3_connected()) return false;
        if (!host_rt.host_recovery() || !client_rt.client_recovery()) return false;
        if (host_rt.host_recovery()->phase() != RecoveryPhase::MatchActive) return false;
        if (client_rt.client_recovery()->phase() != RecoveryPhase::MatchActive) return false;
        if (!host_rt.authority() || !host_rt.authority()->initialized()) return false;
        if (host_rt.authority()->paused()) return false;
        if (!client_rt.mirror() || !client_rt.mirror()->has_state()) return false;
        if (client_rt.mirror()->paused()) return false;
        if (client_rt.mirror()->revision() != revision_before_drop) return false;
        if (client_rt.mirror()->state_hash() != host_rt.authority()->client_view_hash()) {
            return false;
        }
        if (host_rt.current_frame().paused || client_rt.current_frame().paused) return false;
        return true;
    });
    PGMP_ASSERT_EQ(host_rt.authority()->state().revision, revision_before_drop);
    PGMP_ASSERT_EQ(host_rt.authority()->state_hash(), hash_before);
    PGMP_ASSERT_EQ(host_rt.authority()->client_view_hash(), client_view_before);
    PGMP_ASSERT_EQ(host_rt.authority()->state().pending_decision.decision_id,
                   decision_before_drop);
    PGMP_ASSERT_EQ(host_rt.authority()->state().seats[1].coins, client_coins_before_drop);
    PGMP_ASSERT_EQ(client_rt.mirror()->state_hash(),
                   host_rt.authority()->client_view_hash());
    PGMP_ASSERT(!client_rt.mirror()->paused());
    PGMP_ASSERT_EQ(client_rt.client_recovery()->resume_token(),
                   host_rt.host_recovery()->client_resume_token());

    PGMP_ASSERT(host_rt.request_resync());
    PGMP_ASSERT(client_rt.request_resync());
    require_pump(host_rt, client_rt, clock, [&]() {
        return client_rt.mirror() && host_rt.authority() &&
               client_rt.mirror()->revision() == host_rt.authority()->state().revision &&
               client_rt.mirror()->state_hash() == host_rt.authority()->client_view_hash();
    });

    host_rt.stop_v3();
    client_rt.stop_v3();
    PGMP_ASSERT(!host_rt.is_v3_connected());
    PGMP_ASSERT(!client_rt.is_v3_connected());
    PGMP_ASSERT(!host_rt.is_v3_active());
    PGMP_ASSERT(!client_rt.is_v3_active());
    PGMP_ASSERT(!client_rt.should_block_native_interact());

    {
        PvpRuntime req_host;
        PvpRuntime req_client;
        req_host.set_role(true);
        req_client.set_role(false);
        PGMP_ASSERT(req_host.initialize(0));
        PGMP_ASSERT(req_client.initialize(0));
        PGMP_ASSERT(!req_host.is_v3_active());
        PGMP_ASSERT(!req_host.request_resync());
        PGMP_ASSERT(!req_client.request_resync());

        req_host.request_start_host(0, "ReqHost");
        PumpClock req_clock;
        req_clock.now += 10;
        req_host.tick_game_thread(req_clock.now);
        PGMP_ASSERT(req_host.is_v3_active());
        PGMP_ASSERT(req_host.v3_status_text().find(u8"房主") != std::string::npos);
        PGMP_ASSERT(req_host.v3_status_text().find(u8"监听中") != std::string::npos);

        req_host.request_stop();
        req_clock.now += 10;
        req_host.tick_game_thread(req_clock.now);
        PGMP_ASSERT(!req_host.is_v3_active());

        uint16_t req_port = 0;
        PGMP_ASSERT(req_host.start_host_v3(0, "ReqHost", &req_port));
        req_client.request_start_client("127.0.0.1", req_port, "ReqClient");
        req_clock.now += 10;
        req_client.tick_game_thread(req_clock.now);
        require_pump(req_host, req_client, req_clock, [&]() {
            return req_host.is_v3_connected() && req_client.is_v3_connected();
        });
        PGMP_ASSERT_EQ(req_host.v3_peer_name(), std::string("ReqClient"));
        PGMP_ASSERT_EQ(req_client.v3_peer_name(), std::string("ReqHost"));

        req_client.request_stop();
        req_clock.now += 10;
        req_client.tick_game_thread(req_clock.now);
        PGMP_ASSERT(!req_client.is_v3_active());
        req_host.request_stop();
        req_clock.now += 10;
        req_host.tick_game_thread(req_clock.now);
        PGMP_ASSERT(!req_host.is_v3_active());
    }
    std::printf("[PASS] pvp runtime live loopback tests\n");
}

#ifdef PGMP_PVP_RUNTIME_TEST_MAIN
int main() {
    try {
        run_pvp_runtime_tests();
        return 0;
    } catch (const std::exception& exc) {
        std::fprintf(stderr, "pvp_runtime: FAIL: %s\n", exc.what());
        return 1;
    }
}
#endif
