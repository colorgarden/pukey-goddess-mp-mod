// allow: SIZE_OK — single room settings UI plus its headless summary model
#include "room_ui.hpp"

#include "duel_catalog.hpp"
#include "room_presets.hpp"

#include <algorithm>
#include <cstdio>
#include <string>
#include <vector>

#if defined(PGMP_ENABLE_IMGUI_ROOM_UI) || defined(_WIN32)
#define PGMP_ROOM_UI_HAS_IMGUI 1
#include "imgui.h"
#else
#define PGMP_ROOM_UI_HAS_IMGUI 0
#endif

namespace pgmp::pvp {

namespace {

std::string join_ids(const std::vector<uint32_t>& ids) {
    if (ids.empty()) {
        return "-";
    }
    std::string out;
    for (size_t i = 0; i < ids.size(); ++i) {
        if (i != 0) {
            out += ", ";
        }
        out += std::to_string(ids[i]);
    }
    return out;
}

std::string join_ranks(const std::vector<CardRank>& ranks) {
    if (ranks.empty()) {
        return "-";
    }
    std::string out;
    for (size_t i = 0; i < ranks.size(); ++i) {
        if (i != 0) {
            out += ", ";
        }
        out += std::to_string(ranks[i].card_id);
        out += ":";
        out += std::to_string(ranks[i].rank);
    }
    return out;
}

void append_player_lines(std::vector<std::string>& lines, const std::string& owner,
                         const FairProfile& profile) {
    lines.push_back("[" + owner + u8"] 起始金币: " + std::to_string(profile.starting_coins));
    lines.push_back("[" + owner + u8"] 玩家等级: " + std::to_string(profile.player_level) +
                    " (XP " + std::to_string(profile.player_xp) + ")");
    lines.push_back("[" + owner + u8"] 酒量上限: " + std::to_string(profile.alcohol_max));
    lines.push_back("[" + owner + u8"] 手牌上限: " + std::to_string(profile.base_hand_limit));
    lines.push_back("[" + owner + u8"] 初始手牌: " +
                    std::to_string(profile.initial_hand_count));
    lines.push_back("[" + owner + u8"] 解锁饮品: " + join_ids(profile.unlocked_drink_ids));
    lines.push_back("[" + owner + u8"] 解锁卡牌: " + join_ids(profile.unlocked_card_ids));
    lines.push_back("[" + owner + u8"] 卡牌等级: " + join_ranks(profile.card_ranks));
}

std::string hex_hash(uint32_t hash) {
    char buf[16]{};
    std::snprintf(buf, sizeof(buf), "%08X", hash);
    return std::string(buf);
}

#if PGMP_ROOM_UI_HAS_IMGUI

bool contains_id(const std::vector<uint32_t>& ids, uint32_t id) {
    return std::binary_search(ids.begin(), ids.end(), id);
}

void set_id_present(std::vector<uint32_t>& ids, uint32_t id, bool present) {
    auto it = std::lower_bound(ids.begin(), ids.end(), id);
    const bool found = it != ids.end() && *it == id;
    if (present && !found) {
        ids.insert(it, id);
    } else if (!present && found) {
        ids.erase(it);
    }
}

uint8_t card_rank_of(const std::vector<CardRank>& ranks, uint32_t card_id) {
    for (const CardRank& entry : ranks) {
        if (entry.card_id == card_id) {
            return entry.rank;
        }
    }
    return 1;
}

void set_card_rank(std::vector<CardRank>& ranks, uint32_t card_id, uint8_t rank) {
    auto it = std::lower_bound(ranks.begin(), ranks.end(), card_id,
                               [](const CardRank& entry, uint32_t id) {
                                   return entry.card_id < id;
                               });
    if (it != ranks.end() && it->card_id == card_id) {
        it->rank = rank;
    } else {
        ranks.insert(it, CardRank{card_id, rank});
    }
}

void erase_card_rank(std::vector<CardRank>& ranks, uint32_t card_id) {
    ranks.erase(std::remove_if(ranks.begin(), ranks.end(),
                               [card_id](const CardRank& entry) {
                                   return entry.card_id == card_id;
                               }),
                ranks.end());
}

void edit_profile_widgets(FairProfile& profile, bool& changed) {
    bool fair_enabled = profile.enabled;
    if (ImGui::Checkbox(u8"启用 FairPvP（按以下自定义数值统一开局）", &fair_enabled)) {
        profile.enabled = fair_enabled;
        changed = true;
    }
    ImGui::TextDisabled(u8"提示：滑块可拖动，也可按住 Ctrl 点击直接输入数字");

    int starting_coins = profile.starting_coins;
    if (ImGui::SliderInt(u8"玩家起始金币 (0-999)", &starting_coins,
                         kFairStartingCoinsMin, kFairStartingCoinsMax)) {
        profile.starting_coins = starting_coins;
        changed = true;
    }
    int fam_coins = profile.fam_starting_coins;
    if (ImGui::SliderInt(u8"梵金币池 (0-999)", &fam_coins,
                         kFairFamStartingCoinsMin, kFairFamStartingCoinsMax)) {
        profile.fam_starting_coins = fam_coins;
        changed = true;
    }
    int level = static_cast<int>(profile.player_level);
    if (ImGui::SliderInt(u8"玩家等级 (1-20)", &level,
                         static_cast<int>(kFairPlayerLevelMin),
                         static_cast<int>(kFairPlayerLevelMax))) {
        profile.player_level = static_cast<uint32_t>(level);
        changed = true;
    }
    int alcohol_max = profile.alcohol_max;
    if (ImGui::SliderInt(u8"酒量上限 (5-99)", &alcohol_max,
                         kFairAlcoholMaxMin, kFairAlcoholMaxMax)) {
        profile.alcohol_max = alcohol_max;
        changed = true;
    }
    int base_hand = profile.base_hand_limit;
    if (ImGui::SliderInt(u8"手牌上限 (1-10)", &base_hand,
                         kFairBaseHandLimitMin, kFairBaseHandLimitMax)) {
        profile.base_hand_limit = base_hand;
        if (profile.initial_hand_count > base_hand) {
            profile.initial_hand_count = base_hand;
        }
        changed = true;
    }
    int initial_hand = profile.initial_hand_count;
    if (ImGui::SliderInt(u8"初始手牌 (0-手牌上限)", &initial_hand,
                         kFairInitialHandCountMin, profile.base_hand_limit)) {
        profile.initial_hand_count = initial_hand;
        changed = true;
    }

    if (ImGui::CollapsingHeader(u8"可解锁饮品 (12)")) {
        const DrinkDef* drinks = catalog::drinks();
        for (size_t i = 0; i < catalog::drink_count(); ++i) {
            const DrinkDef& drink = drinks[i];
            bool selected = contains_id(profile.unlocked_drink_ids, drink.id);
            const std::string label =
                std::string(drink.name_zh) + " (" + std::to_string(drink.id) + ")";
            if (i % 2 == 1) {
                ImGui::SameLine(220.0f);
            }
            if (ImGui::Checkbox(label.c_str(), &selected)) {
                set_id_present(profile.unlocked_drink_ids, drink.id, selected);
                changed = true;
            }
        }
    }

    if (ImGui::CollapsingHeader(u8"激活卡牌 (10) 与等级 (1-4)")) {
        const char* rank_names[] = {"1", "2", "3", "4"};
        const CardDef* cards = catalog::cards();
        for (size_t i = 0; i < catalog::card_count(); ++i) {
            const CardDef& card = cards[i];
            if (card.is_status || card.pool == CardPool::Status) {
                continue;
            }
            const std::string label =
                std::string(card.name_zh) + " (" + std::to_string(card.id) + ")";
            ImGui::PushID(static_cast<int>(card.id));
            bool selected = contains_id(profile.unlocked_card_ids, card.id);
            if (ImGui::Checkbox(label.c_str(), &selected)) {
                set_id_present(profile.unlocked_card_ids, card.id, selected);
                if (selected) {
                    set_card_rank(profile.card_ranks, card.id, 1);
                } else {
                    erase_card_rank(profile.card_ranks, card.id);
                }
                changed = true;
            }
            if (selected) {
                ImGui::SameLine(220.0f);
                int rank_index = static_cast<int>(card_rank_of(profile.card_ranks, card.id)) - 1;
                ImGui::SetNextItemWidth(76.0f);
                if (ImGui::Combo(u8"等级", &rank_index, rank_names, 4)) {
                    set_card_rank(profile.card_ranks, card.id,
                                  static_cast<uint8_t>(rank_index + 1));
                    changed = true;
                }
            }
            ImGui::PopID();
        }
    }
}

void render_custom_presets_section(RoomModel& model, RoomPresetStore* presets,
                                   std::string* err, bool* invalidated_invite,
                                   bool& changed) {
    if (presets == nullptr) {
        return;
    }
    if (!ImGui::CollapsingHeader(u8"自定义规则预设（保存/加载）",
                                 ImGuiTreeNodeFlags_DefaultOpen)) {
        return;
    }
    ImGui::TextDisabled(u8"保存当前「对局模式 + FairPvP 全部参数」，下次可一键加载");
    ImGui::SetNextItemWidth(260.0f);
    ImGui::InputText(u8"预设名称", presets->name_input, sizeof(presets->name_input));
    ImGui::SameLine();
    if (ImGui::Button(u8"保存当前为预设")) {
        std::string save_err;
        if (presets->save(presets->name_input, model.mode(), model.profile(), &save_err)) {
            presets->ui_status = std::string(u8"已保存预设: ") + presets->name_input;
            presets->ui_status_error = false;
        } else {
            presets->ui_status = std::string(u8"保存失败: ") +
                                 (save_err.empty() ? std::string(u8"未知错误") : save_err);
            presets->ui_status_error = true;
        }
    }
    if (!presets->ui_status.empty()) {
        ImGui::TextColored(
            presets->ui_status_error ? ImVec4(1.0f, 0.45f, 0.45f, 1.0f)
                                     : ImVec4(0.55f, 0.90f, 0.65f, 1.0f),
            "%s", presets->ui_status.c_str());
    }

    const std::vector<CustomRoomPreset>& list = presets->presets();
    if (list.empty()) {
        ImGui::TextDisabled(u8"暂无自定义预设（输入名称后点击「保存当前为预设」）");
        return;
    }
    int load_index = -1;
    int delete_index = -1;
    for (size_t i = 0; i < list.size(); ++i) {
        const CustomRoomPreset& preset = list[i];
        ImGui::PushID(static_cast<int>(i));
        if (ImGui::SmallButton(u8"加载")) {
            load_index = static_cast<int>(i);
        }
        ImGui::SameLine();
        ImGui::TextUnformatted(preset.name.c_str());
        ImGui::SameLine();
        ImGui::TextDisabled("(%s)",
                            preset.mode == PvpMode::ModeB_ClientFam ? u8"模式B" : u8"模式A");
        ImGui::SameLine();
        if (ImGui::SmallButton(u8"删除")) {
            delete_index = static_cast<int>(i);
        }
        ImGui::PopID();
    }

    if (load_index >= 0 && static_cast<size_t>(load_index) < list.size()) {
        const CustomRoomPreset selected = list[static_cast<size_t>(load_index)];
        std::string load_err;
        if (model.apply_room_preset(selected.mode, selected.profile, &load_err,
                                    invalidated_invite)) {
            changed = true;
            presets->ui_status = std::string(u8"已加载预设: ") + selected.name;
            presets->ui_status_error = false;
        } else {
            if (err != nullptr) {
                *err = load_err;
            }
            presets->ui_status = std::string(u8"加载失败: ") +
                                 (load_err.empty() ? std::string(u8"未知错误") : load_err);
            presets->ui_status_error = true;
        }
    }
    if (delete_index >= 0 && static_cast<size_t>(delete_index) < list.size()) {
        const std::string removed = list[static_cast<size_t>(delete_index)].name;
        std::string delete_err;
        if (presets->erase(removed, &delete_err)) {
            presets->ui_status = std::string(u8"已删除预设: ") + removed;
            presets->ui_status_error = false;
        } else {
            presets->ui_status = std::string(u8"删除失败: ") +
                                 (delete_err.empty() ? std::string(u8"未知错误") : delete_err);
            presets->ui_status_error = true;
        }
    }
}

#endif // PGMP_ROOM_UI_HAS_IMGUI

} // namespace

const char* room_mode_label(PvpMode mode) {
    return mode == PvpMode::ModeB_ClientFam ? u8"Mode B 主机玩家 vs 客机梵"
                                            : u8"Mode A 对称 PvP";
}

const char* room_lock_label(RoomLockState state) {
    switch (state) {
    case RoomLockState::Editable:
        return u8"可编辑";
    case RoomLockState::LockedByInvite:
        return u8"邀请锁定";
    case RoomLockState::LockedByMatch:
        return u8"对局锁定";
    }
    return u8"未知";
}

std::vector<std::string> build_room_summary_lines(const RoomModel& model, bool is_host) {
    const RoomConfig& config = model.config();
    const FairProfile& profile = config.profile;
    std::vector<std::string> lines;
    lines.push_back(is_host ? u8"视角: 房主 (可编辑)" : u8"视角: 客机 (只读)");
    lines.push_back(std::string(u8"对局模式: ") + room_mode_label(config.mode));
    lines.push_back(std::string(u8"FairPvP: ") + (profile.enabled ? u8"已启用" : u8"已关闭"));
    lines.push_back(std::string(u8"锁状态: ") + room_lock_label(model.lock_state()));
    lines.push_back(std::string(u8"设置版本: ") + std::to_string(config.settings_revision) +
                    u8" | 配置哈希: " + hex_hash(config.profile_hash));

    if (model.lock_state() == RoomLockState::LockedByInvite) {
        lines.push_back(u8"锁定横幅: 邀请等待中，房间设置已锁定");
    } else if (model.lock_state() == RoomLockState::LockedByMatch) {
        lines.push_back(u8"锁定横幅: 对局进行中，房间设置已锁定");
    }
    if (!is_host) {
        lines.push_back(u8"只读: 客机仅查看房主下发的设置，不可编辑");
    }

    if (config.mode == PvpMode::ModeA_Symmetric) {
        append_player_lines(lines, u8"房主", profile);
        append_player_lines(lines, u8"客机", profile);
    } else {
        append_player_lines(lines, u8"房主/玩家", profile);
        const std::string prefix = u8"[客机/梵] ";
        lines.push_back(prefix + u8"起始金币: N/A（梵侧）");
        lines.push_back(prefix + u8"玩家等级: N/A（梵侧）");
        lines.push_back(prefix + u8"酒量上限: " + std::to_string(profile.alcohol_max));
        lines.push_back(prefix + u8"手牌上限: N/A（梵侧）");
        lines.push_back(prefix + u8"初始手牌: N/A（梵侧）");
        lines.push_back(prefix + u8"解锁饮品: N/A（梵侧）");
        lines.push_back(prefix + u8"解锁卡牌: N/A（梵侧）");
        lines.push_back(prefix + u8"卡牌等级: N/A（梵侧）");
        lines.push_back(prefix + u8"梵金币池: " + std::to_string(profile.fam_starting_coins));
    }
    return lines;
}

bool render_room_settings_ui(RoomModel& model, bool is_host, std::string* err,
                             bool* invalidated_invite, RoomPresetStore* presets) {
    if (invalidated_invite != nullptr) {
        *invalidated_invite = false;
    }
#if PGMP_ROOM_UI_HAS_IMGUI
    if (!is_host) {
        const std::vector<std::string> lines = build_room_summary_lines(model, false);
        for (const std::string& line : lines) {
            ImGui::TextUnformatted(line.c_str());
        }
        return false;
    }

    const RoomLockState lock = model.lock_state();
    const bool can_edit =
        lock == RoomLockState::Editable ||
        (lock == RoomLockState::LockedByInvite && invalidated_invite != nullptr);
    if (lock != RoomLockState::Editable) {
        ImGui::TextColored(ImVec4(1.0f, 0.72f, 0.30f, 1.0f), "%s", room_lock_label(lock));
        if (lock == RoomLockState::LockedByInvite) {
            ImGui::TextUnformatted(can_edit ? u8"邀请进行中：修改设置将取消当前邀请"
                                            : u8"邀请进行中：房间设置已锁定");
        } else {
            ImGui::TextUnformatted(u8"对局进行中：房间设置已锁定");
        }
    }

    bool changed = false;
    if (!can_edit) {
        ImGui::BeginDisabled();
    }
    if (ImGui::Button(u8"默认预设")) {
        if (model.apply_preset(make_default_fair_profile(), err, invalidated_invite)) {
            changed = true;
        }
    }
    ImGui::SameLine();
    if (ImGui::Button(u8"经典预设")) {
        if (model.apply_preset(make_classic_preset(), err, invalidated_invite)) {
            changed = true;
        }
    }
    ImGui::SameLine();
    if (ImGui::Button(u8"全解锁预设")) {
        if (model.apply_preset(make_full_unlock_preset(), err, invalidated_invite)) {
            changed = true;
        }
    }

    int mode_index = model.mode() == PvpMode::ModeB_ClientFam ? 1 : 0;
    const char* modes[] = {u8"Mode A 对称 PvP", u8"Mode B 主机玩家 vs 客机梵"};
    if (ImGui::Combo(u8"对局模式", &mode_index, modes, 2)) {
        const PvpMode next_mode =
            mode_index == 1 ? PvpMode::ModeB_ClientFam : PvpMode::ModeA_Symmetric;
        if (model.set_mode(next_mode, err, invalidated_invite)) {
            changed = true;
        }
    }

    FairProfile draft = model.profile();
    bool profile_changed = false;
    edit_profile_widgets(draft, profile_changed);
    if (profile_changed && model.set_profile(draft, err, invalidated_invite)) {
        changed = true;
    }
    ImGui::Separator();
    render_custom_presets_section(model, presets, err, invalidated_invite, changed);
    if (!can_edit) {
        ImGui::EndDisabled();
    }

    ImGui::Separator();
    if (ImGui::CollapsingHeader(u8"当前房间配置只读摘要")) {
        const std::vector<std::string> lines = build_room_summary_lines(model, true);
        for (const std::string& line : lines) {
            ImGui::TextUnformatted(line.c_str());
        }
    }
    return changed;
#else
    (void)model;
    (void)is_host;
    (void)err;
    (void)presets;
    return false;
#endif
}

} // namespace pgmp::pvp
