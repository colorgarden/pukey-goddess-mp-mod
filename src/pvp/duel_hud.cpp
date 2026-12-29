// allow: SIZE_OK — single headless HUD model plus its ImGui widget renderer
#include "duel_hud.hpp"

#include "duel_cards.hpp"
#include "duel_catalog.hpp"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <string>
#include <vector>

#if defined(PGMP_ENABLE_IMGUI_DUEL_HUD) || defined(_WIN32)
#define PGMP_DUEL_HUD_HAS_IMGUI 1
#include "imgui.h"
#else
#define PGMP_DUEL_HUD_HAS_IMGUI 0
#endif

namespace pgmp::pvp {

namespace {

constexpr int32_t kHeavenOrHellCardId = 8;

bool is_mode_b_client(const StageFrame& frame, SeatId viewer) {
    return frame.mode == StageMode::ModeB_ClientFam && viewer == SeatId::Client;
}

std::string card_name(int32_t card_id) {
    const CardDef* def = catalog::find_card(static_cast<uint32_t>(card_id));
    if (def != nullptr) {
        return std::string(def->name_zh);
    }
    return std::string(u8"卡牌#") + std::to_string(card_id);
}

std::string drink_name(int32_t drink_id) {
    const DrinkDef* def = catalog::find_drink(static_cast<uint32_t>(drink_id));
    if (def != nullptr) {
        return std::string(def->name_zh);
    }
    return drink_id == 0 ? std::string(u8"空杯")
                         : std::string(u8"饮品#") + std::to_string(drink_id);
}

std::string rule_name(int32_t rule_id) {
    const RuleDef* def = catalog::find_rule(static_cast<uint32_t>(rule_id));
    if (def != nullptr) {
        return std::string(def->name_zh);
    }
    return std::string(u8"规则#") + std::to_string(rule_id);
}

std::string phase_label(StagePhase phase, bool mode_b_client) {
    switch (phase) {
    case StagePhase::LobbyIdle:
        return u8"大厅待机";
    case StagePhase::RoundPrepare:
        return u8"回合准备";
    case StagePhase::CoinFlip:
        return u8"掷硬币";
    case StagePhase::DishDecision:
        return u8"酒单决定";
    case StagePhase::CardPhaseHost:
        return mode_b_client ? std::string(u8"梵侧等待阶段") : std::string(u8"房主出牌阶段");
    case StagePhase::CardPhaseClient:
        return mode_b_client ? std::string(u8"梵侧等待阶段") : std::string(u8"客机出牌阶段");
    case StagePhase::GlassCommitFirst:
        return u8"先手保密选杯";
    case StagePhase::GlassCommitSecond:
        return u8"后手保密选杯";
    case StagePhase::GlassReveal:
        return u8"同时揭杯";
    case StagePhase::DrinkResolve:
        return u8"饮酒结算";
    case StagePhase::FamRuleProposal:
        return u8"梵规则提议";
    case StagePhase::RoundEnd:
        return u8"回合结束";
    case StagePhase::MatchEnd:
        return u8"对局结束";
    case StagePhase::Paused:
        return u8"已暂停";
    }
    return u8"未知阶段";
}

std::string mode_label(StageMode mode) {
    return mode == StageMode::ModeB_ClientFam ? std::string(u8"Mode B 主机玩家 vs 客机梵")
                                              : std::string(u8"Mode A 对称 PvP");
}

std::string seat_label(StageSeatView seat) {
    return seat == StageSeatView::Client ? std::string(u8"客机") : std::string(u8"房主");
}

void append_seat_line(std::vector<std::string>& lines,
                      const char* prefix,
                      const SeatHudView& hud,
                      bool include_hand_count) {
    std::string line = std::string(prefix) + u8"(" +
                       (hud.name.empty() ? std::string(u8"玩家") : hud.name) + u8"): " +
                       u8"酒量 " + std::to_string(hud.alcohol_current) + u8"/" +
                       std::to_string(hud.alcohol_max) + u8" | 金币 " +
                       std::to_string(hud.coins) + u8" | 酒杯计数 " +
                       std::to_string(hud.cup_counter);
    if (include_hand_count) {
        line += u8" | 手牌 " + std::to_string(hud.hand_count) + u8" 张";
    }
    if (hud.busted) {
        line += hud.overkill ? u8" | 过量击倒" : u8" | 酒量爆表";
    }
    lines.push_back(line);
}

std::string played_feed(const DuelState& state, SeatId seat) {
    std::string out;
    const std::vector<uint32_t>& played =
        state.seats[static_cast<size_t>(seat)].played_cards_this_round;
    for (size_t i = 0; i < played.size(); ++i) {
        if (i != 0) {
            out += u8", ";
        }
        out += card_name(static_cast<int32_t>(played[i]));
    }
    return out.empty() ? std::string(u8"(无)") : out;
}

std::string join_rule_ids(const std::vector<RuleView>& rules) {
    if (rules.empty()) {
        return u8"(无)";
    }
    std::string out;
    for (size_t i = 0; i < rules.size(); ++i) {
        if (i != 0) {
            out += u8", ";
        }
        out += u8"[" + std::to_string(rules[i].rule_id) + u8"] " +
               rule_name(rules[i].rule_id);
    }
    return out;
}

std::string prompt_kind_label(DecisionKind kind) {
    switch (kind) {
    case DecisionKind::DishReroll:
        return u8"酒单决定";
    case DecisionKind::CardPlay:
        return u8"出牌阶段";
    case DecisionKind::GlassPick:
        return u8"选杯";
    case DecisionKind::RuleDecision:
        return u8"规则决定";
    case DecisionKind::PaidFamRule:
        return u8"梵侧付费规则";
    case DecisionKind::None:
        return u8"等待";
    }
    return u8"等待";
}

int32_t paid_rule_cost(const DuelState* state, const RuleDef& rule) {
    const int32_t mult =
        (state != nullptr && state->coin_used_mult > 0) ? state->coin_used_mult : 1;
    return static_cast<int32_t>(rule.cost) * mult;
}

} // namespace

std::vector<std::string> build_invite_prompt_lines(bool has_pending_incoming_invite,
                                                   bool in_idle_lobby) {
    std::vector<std::string> lines;
    if (!in_idle_lobby) {
        return lines;
    }
    if (has_pending_incoming_invite) {
        lines.push_back(u8"=== 收到对战邀请 ===");
        lines.push_back(u8"按 E 或 Enter 接受邀请，按 X 拒绝邀请");
    } else {
        lines.push_back(u8"邀请提示: 瞄准对方按 E 发送对战邀请");
    }
    return lines;
}

std::vector<std::string> build_duel_hud_lines(const StageFrame& frame,
                                              const DuelState* state,
                                              SeatId viewer) {
    const bool mode_b_client = is_mode_b_client(frame, viewer);
    const SeatId remote_seat = other_seat(viewer);
    std::vector<std::string> lines;

    if (frame.paused) {
        lines.push_back(u8"=== 对局已暂停 ===");
        lines.push_back(std::string(u8"暂停原因: ") +
                        (frame.pause_reason.empty() ? std::string(u8"连接中断")
                                                    : frame.pause_reason));
        lines.push_back(u8"重连中: 等待对手重新连接，暂停期间无法提交操作");
    }

    lines.push_back(std::string(u8"=== 阶段: ") +
                    phase_label(frame.phase, mode_b_client) + u8" ===");
    lines.push_back(std::string(u8"模式: ") + mode_label(frame.mode) + u8" | 视角: " +
                    seat_label(frame.viewer_seat) + u8" | 回合: " +
                    std::to_string(frame.turn) + u8" | 版本: " +
                    std::to_string(frame.revision));

    if (!frame.result_summary.empty() || frame.phase == StagePhase::MatchEnd) {
        const std::string summary =
            frame.result_summary.empty() ? std::string(u8"对局结束") : frame.result_summary;
        lines.push_back(std::string(u8"=== 对局结果: ") + summary + u8" ===");
    }

    append_seat_line(lines, u8"我方", frame.local_seat_hud, true);
    append_seat_line(lines, u8"对手", frame.remote_seat_hud, true);

    if (state != nullptr) {
        const char* feed_label = mode_b_client ? u8"公开卡牌记录" : u8"公开出牌记录";
        lines.push_back(std::string(u8"对手") + feed_label + u8": " +
                        played_feed(*state, remote_seat));
        lines.push_back(std::string(u8"我方") + feed_label + u8": " +
                        played_feed(*state, viewer));
    } else {
        lines.push_back(mode_b_client ? u8"对手公开卡牌记录: (无)"
                                      : u8"对手公开出牌记录: (无)");
    }
    lines.push_back(std::string(u8"生效规则: ") + join_rule_ids(frame.active_rules));
    lines.push_back(std::string(u8"下回合待生效规则: ") + join_rule_ids(frame.pending_rules));

    lines.push_back(u8"桌面酒杯:");
    for (const GlassView& glass : frame.board_glasses) {
        if (!glass.visible_to_viewer) {
            continue;
        }
        std::string line = u8"  酒杯#" + std::to_string(glass.slot_index + 1) + u8": " +
                           drink_name(glass.drink_id) + u8" 倍率 x" +
                           std::to_string(static_cast<int>(glass.multiplier));
        if (glass.opened) {
            line += u8" 已查验";
        }
        if (glass.selected_by_local) {
            line += u8" 我方已选";
        }
        if (glass.selected_by_remote) {
            line += u8" 对手已选";
        }
        lines.push_back(line);
    }

    if (!mode_b_client) {
        lines.push_back(std::string(u8"我方手牌 (") +
                        std::to_string(frame.local_hand.size()) + u8" 张):");
        if (frame.local_hand.empty()) {
            lines.push_back(u8"  (无手牌)");
        }
        for (const CardView& card : frame.local_hand) {
            std::string line = u8"  " + card_name(card.card_id) + u8" (等级 " +
                               std::to_string(card.rank) + u8", 酒量需求 " +
                               std::to_string(card.required_alcohol) + u8")";
            line += card.playable ? u8" 可出牌" : u8" 不可出牌";
            if (card.sealed) {
                line += u8" [封印]";
            }
            if (card.is_status) {
                line += u8" [状态]";
            }
            lines.push_back(line);
        }
    }

    if (frame.prompt.kind != DecisionKind::None || frame.prompt.for_local_seat) {
        if (frame.prompt.for_local_seat) {
            lines.push_back(u8"当前行动: 轮到我方");
            if (frame.prompt.kind == DecisionKind::GlassPick) {
                lines.push_back(u8"请选择酒杯:");
            } else if (frame.prompt.kind == DecisionKind::DishReroll) {
                lines.push_back(u8"请接受酒单或重掷酒单");
            } else if (frame.prompt.kind == DecisionKind::CardPlay && !mode_b_client) {
                lines.push_back(u8"请出牌或结束出牌阶段");
            } else if (frame.prompt.kind == DecisionKind::RuleDecision) {
                lines.push_back(u8"请接受规则或重掷规则");
            }
        } else if (mode_b_client && frame.prompt.kind == DecisionKind::CardPlay) {
            lines.push_back(u8"等待对手行动");
        } else {
            lines.push_back(std::string(u8"等待对手行动: ") +
                            prompt_kind_label(frame.prompt.kind));
        }
    }

    if (mode_b_client) {
        // Mode B Client (Fam): glass pick surface and paid Fam-rule casting list.
        if (frame.phase == StagePhase::GlassCommitFirst ||
            frame.phase == StagePhase::GlassCommitSecond ||
            frame.prompt.kind == DecisionKind::GlassPick) {
            lines.push_back(u8"梵侧选杯（保密承诺）:");
            std::vector<int32_t> options = frame.prompt.option_ids;
            if (frame.prompt.kind != DecisionKind::GlassPick || options.empty()) {
                options.clear();
                for (const GlassView& glass : frame.board_glasses) {
                    if (glass.visible_to_viewer) {
                        options.push_back(glass.slot_index);
                    }
                }
            }
            for (int32_t slot : options) {
                const GlassView* glass =
                    slot >= 0 && static_cast<size_t>(slot) < frame.board_glasses.size()
                        ? &frame.board_glasses[static_cast<size_t>(slot)]
                        : nullptr;
                std::string line = u8"  选杯 酒杯#" + std::to_string(slot + 1);
                if (glass != nullptr) {
                    line += u8" " + drink_name(glass->drink_id) + u8" 倍率 x" +
                            std::to_string(static_cast<int>(glass->multiplier));
                }
                lines.push_back(line);
            }
        }
        lines.push_back(std::string(u8"梵侧付费规则施放 (金币 ") +
                        std::to_string(frame.local_seat_hud.coins) + u8"):");
        const RuleDef* rules = catalog::rules();
        const size_t rule_count = catalog::rule_count();
        for (size_t i = 0; i < rule_count; ++i) {
            const RuleDef& rule = rules[i];
            const int32_t cost = paid_rule_cost(state, rule);
            std::string line = u8"  施放 [" + std::to_string(rule.id) + u8"] " +
                               std::string(rule.name_zh) + u8" 费用 " +
                               std::to_string(cost);
            line += frame.local_seat_hud.coins >= cost ? u8" 可施放" : u8" 金币不足";
            lines.push_back(line);
        }
    } else {
        lines.push_back(u8"我方行动可用: 酒单接受/重掷、出牌/结束出牌、选杯、规则接受/重掷");
    }

    if (frame.phase == StagePhase::LobbyIdle) {
        const std::vector<std::string> invite = build_invite_prompt_lines(false, true);
        lines.insert(lines.end(), invite.begin(), invite.end());
    }
    return lines;
}

#if PGMP_DUEL_HUD_HAS_IMGUI

namespace {

uint64_t next_ui_input_id() {
    static std::atomic<uint64_t> counter{0x5000000000000000ULL};
    return counter.fetch_add(1, std::memory_order_relaxed);
}

void emit_input(std::vector<StageInputEvent>& out_inputs,
                const StageFrame& frame,
                StageInputKind kind,
                int32_t arg0,
                int32_t arg1 = 0,
                int32_t arg2 = 0) {
    StageInputEvent event;
    event.input_id = next_ui_input_id();
    event.expected_revision = frame.revision;
    event.request_id = frame.prompt.request_id;
    event.kind = kind;
    event.arg0 = arg0;
    event.arg1 = arg1;
    event.arg2 = arg2;
    out_inputs.push_back(event);
}

} // namespace

#endif // PGMP_DUEL_HUD_HAS_IMGUI

bool render_duel_hud_imgui(const StageFrame& frame,
                           const DuelState* state,
                           SeatId viewer,
                           std::vector<StageInputEvent>& out_inputs) {
#if PGMP_DUEL_HUD_HAS_IMGUI
    const bool mode_b_client = is_mode_b_client(frame, viewer);
    if (!ImGui::Begin(u8"PvP 对局", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::End();
        return true;
    }

    if (frame.paused) {
        ImGui::TextColored(ImVec4(1.0f, 0.72f, 0.30f, 1.0f), "%s", u8"对局已暂停（等待重连）");
        ImGui::TextUnformatted(frame.pause_reason.empty() ? u8"连接中断"
                                                          : frame.pause_reason.c_str());
        ImGui::TextUnformatted(u8"重连中: 暂停期间无法提交操作");
        ImGui::Separator();
        const std::vector<std::string> lines = build_duel_hud_lines(frame, state, viewer);
        for (const std::string& line : lines) {
            ImGui::TextUnformatted(line.c_str());
        }
        ImGui::End();
        return true;
    }

    ImGui::TextColored(ImVec4(0.85f, 0.92f, 1.0f, 1.0f), "%s",
                       (std::string(u8"阶段: ") + phase_label(frame.phase, mode_b_client)).c_str());
    ImGui::TextUnformatted((std::string(u8"模式: ") + mode_label(frame.mode)).c_str());
    if (!frame.result_summary.empty() || frame.phase == StagePhase::MatchEnd) {
        const std::string summary =
            frame.result_summary.empty() ? std::string(u8"对局结束") : frame.result_summary;
        ImGui::TextColored(ImVec4(1.0f, 0.85f, 0.35f, 1.0f), "%s",
                           (std::string(u8"对局结果: ") + summary).c_str());
        if (ImGui::Button(u8"返回大厅 / 离开对局")) {
            emit_input(out_inputs, frame, StageInputKind::LeaveMatch, 0);
        }
    }

    if (frame.phase == StagePhase::LobbyIdle) {
        const std::vector<std::string> invite = build_invite_prompt_lines(false, true);
        for (const std::string& line : invite) {
            ImGui::TextUnformatted(line.c_str());
        }
    }

    ImGui::Separator();
    ImGui::Text(u8"我方(%s): 酒量 %d/%d | 金币 %d | 酒杯计数 %d | 手牌 %d",
                frame.local_seat_hud.name.c_str(),
                frame.local_seat_hud.alcohol_current,
                frame.local_seat_hud.alcohol_max,
                frame.local_seat_hud.coins,
                frame.local_seat_hud.cup_counter,
                frame.local_seat_hud.hand_count);
    ImGui::Text(u8"对手(%s): 酒量 %d/%d | 金币 %d | 酒杯计数 %d | 手牌 %d 张",
                frame.remote_seat_hud.name.c_str(),
                frame.remote_seat_hud.alcohol_current,
                frame.remote_seat_hud.alcohol_max,
                frame.remote_seat_hud.coins,
                frame.remote_seat_hud.cup_counter,
                frame.remote_seat_hud.hand_count);
    if (state != nullptr) {
        ImGui::Text(u8"对手公开出牌: %s", played_feed(*state, other_seat(viewer)).c_str());
    }

    ImGui::Separator();
    ImGui::TextUnformatted(u8"桌面酒杯:");
    for (const GlassView& glass : frame.board_glasses) {
        if (!glass.visible_to_viewer) {
            continue;
        }
        std::string label = u8"酒杯#" + std::to_string(glass.slot_index + 1) + u8": " +
                            drink_name(glass.drink_id);
        if (glass.selected_by_local) {
            label += u8" (我方)";
        }
        if (glass.selected_by_remote) {
            label += u8" (对手)";
        }
        ImGui::TextUnformatted(label.c_str());
    }

    const bool local_prompt =
        frame.prompt.kind != DecisionKind::None && frame.prompt.for_local_seat;
    if (frame.prompt.kind != DecisionKind::None && !frame.prompt.for_local_seat) {
        ImGui::TextUnformatted(u8"等待对手行动...");
    }

    if (mode_b_client) {
        // Mode B Client (Fam): glass pick + paid Fam-rule casting only.
        const bool glass_turn = frame.prompt.kind == DecisionKind::GlassPick &&
                                frame.prompt.for_local_seat;
        if (glass_turn) {
            ImGui::Separator();
            ImGui::TextUnformatted(u8"梵侧选杯（保密承诺）:");
            for (int32_t slot : frame.prompt.option_ids) {
                const std::string label =
                    std::string(u8"选杯 酒杯#") + std::to_string(slot + 1);
                if (ImGui::Button(label.c_str())) {
                    emit_input(out_inputs, frame, StageInputKind::PickGlass, slot);
                }
            }
        }
        ImGui::Separator();
        ImGui::TextUnformatted(u8"梵侧付费规则施放:");
        const RuleDef* rules = catalog::rules();
        for (size_t i = 0; i < catalog::rule_count(); ++i) {
            const RuleDef& rule = rules[i];
            const int32_t cost = paid_rule_cost(state, rule);
            const bool affordable = frame.local_seat_hud.coins >= cost;
            ImGui::PushID(static_cast<int>(rule.id));
            if (!affordable) {
                ImGui::BeginDisabled();
            }
            const std::string label = std::string(u8"施放 ") + rule.name_zh + u8" (" +
                                      std::to_string(cost) + u8" 金币)";
            if (ImGui::Button(label.c_str())) {
                emit_input(out_inputs, frame, StageInputKind::CastPaidFamRule,
                           static_cast<int32_t>(rule.id));
            }
            if (!affordable) {
                ImGui::EndDisabled();
            }
            ImGui::PopID();
        }
    } else {
        if (local_prompt && frame.prompt.kind == DecisionKind::DishReroll) {
            if (ImGui::Button(u8"接受酒单")) {
                emit_input(out_inputs, frame, StageInputKind::DishAccept, 0);
            }
            ImGui::SameLine();
            if (ImGui::Button(u8"重掷酒单")) {
                emit_input(out_inputs, frame, StageInputKind::DishReroll, 0);
            }
        }
        if (local_prompt && frame.prompt.kind == DecisionKind::GlassPick) {
            for (int32_t slot : frame.prompt.option_ids) {
                const std::string label =
                    std::string(u8"选杯 酒杯#") + std::to_string(slot + 1);
                if (ImGui::Button(label.c_str())) {
                    emit_input(out_inputs, frame, StageInputKind::PickGlass, slot);
                }
            }
        }
        if (local_prompt && frame.prompt.kind == DecisionKind::RuleDecision) {
            if (ImGui::Button(u8"接受规则")) {
                emit_input(out_inputs, frame, StageInputKind::AcceptRule, 0);
            }
            ImGui::SameLine();
            if (ImGui::Button(u8"重掷规则")) {
                emit_input(out_inputs, frame, StageInputKind::RerollRule, 0);
            }
        }

        ImGui::Separator();
        ImGui::TextUnformatted(u8"我方手牌:");
        int target_slot = -1;
        ImGui::InputInt(u8"目标酒杯 (-1 无)", &target_slot);
        target_slot = std::max(-1, std::min(2, target_slot));
        const bool card_turn = frame.prompt.kind == DecisionKind::CardPlay &&
                               frame.prompt.for_local_seat;
        static int32_t coin_choice = 0;
        for (size_t i = 0; i < frame.local_hand.size(); ++i) {
            const CardView& card = frame.local_hand[i];
            uint32_t instance_id = static_cast<uint32_t>(card.card_id);
            if (state != nullptr &&
                i < state->seats[static_cast<size_t>(viewer)].hand.size()) {
                instance_id =
                    state->seats[static_cast<size_t>(viewer)].hand[i].instance_id;
            }
            ImGui::PushID(static_cast<int>(i));
            ImGui::Text(u8"%s 等级%d 酒量需求%d %s", card_name(card.card_id).c_str(),
                        card.rank, card.required_alcohol, card.playable ? u8"可出牌" : u8"不可出牌");
            if (card.card_id == kHeavenOrHellCardId) {
                ImGui::TextUnformatted(u8"天堂地狱硬币选择:");
                if (ImGui::RadioButton(u8"天堂: 水(-3)", coin_choice == 0)) {
                    coin_choice = 0;
                }
                ImGui::SameLine();
                if (ImGui::RadioButton(u8"地狱: 地狱生命之水(+9)", coin_choice == 1)) {
                    coin_choice = 1;
                }
            }
            bool playable = card.playable;
            if (state != nullptr) {
                CardPlayRequest req;
                req.actor = viewer;
                req.instance_id = instance_id;
                req.target_glass = static_cast<int8_t>(target_slot);
                req.coin_choice = static_cast<uint8_t>(
                    card.card_id == kHeavenOrHellCardId ? coin_choice : 0);
                playable = card_exec::can_play_card(*state, req) == TrickDenyReason::None;
            }
            const bool enabled = card_turn && playable;
            if (!enabled) {
                ImGui::BeginDisabled();
            }
            if (ImGui::Button(u8"出牌")) {
                emit_input(out_inputs, frame, StageInputKind::PlayCard,
                           static_cast<int32_t>(instance_id), target_slot,
                           card.card_id == kHeavenOrHellCardId ? coin_choice : 0);
            }
            if (!enabled) {
                ImGui::EndDisabled();
            }
            ImGui::PopID();
        }
        if (card_turn) {
            if (ImGui::Button(u8"结束出牌阶段")) {
                emit_input(out_inputs, frame, StageInputKind::EndCardPhase, 0);
            }
        }
    }

    ImGui::End();
    return true;
#else
    (void)frame;
    (void)state;
    (void)viewer;
    (void)out_inputs;
    return false;
#endif
}

} // namespace pgmp::pvp
