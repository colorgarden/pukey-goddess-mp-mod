// allow: SIZE_OK — one domain module owning 14 hook detours and their capture/apply handlers.
#include "sync_cards.hpp"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <thread>

namespace pgmp {

namespace {

constexpr int32_t kMaxArrayElements = 4096;

bool plausible_pointer(const void* ptr) {
    if (!ptr) return false;
    const uintptr_t addr = reinterpret_cast<uintptr_t>(ptr);
    return addr >= 0x10000u && (addr & 7u) == 0;
}

bool array_of_pointers_ok(const ue::TArray<void*>& arr) {
    return arr.Data != nullptr && arr.Num > 0 && arr.Num <= kMaxArrayElements;
}

} // namespace

SyncCards* SyncCards::s_active_instance_ = nullptr;

SyncCards::SyncCards(ISyncTransport* transport) : transport_(transport) {}

SyncCards::~SyncCards() {
    if (s_active_instance_ == this) {
        s_active_instance_ = nullptr;
    }
}

SyncCards& SyncCards::instance() {
    static SyncCards inst;
    return inst;
}

SyncCards* SyncCards::active_instance() {
    return s_active_instance_;
}

void SyncCards::set_transport(ISyncTransport* transport) {
    transport_.store(transport);
}

void SyncCards::reset() {
    local_select_seq_.store(0);
    std::lock_guard<std::mutex> lk(state_mtx_);
    remote_glass_picks_.clear();
    sealed_skill_ids_.clear();
    face_down_skill_ids_.clear();
    banned_drink_ids_.clear();
    blessed_drink_ids_.clear();
    active_trick_ids_.clear();
    last_discard_ids_.clear();
}

bool SyncCards::valid_object(const void* ptr) {
    if (!plausible_pointer(ptr)) return false;
    GameContext& ctx = GameContext::instance();
    if (ctx.test_mode()) return true;
    const uintptr_t base = ctx.module_base();
    return base != 0 && ue::is_valid_uobject(base, ptr);
}

int32_t SyncCards::drink_id_of(void* drink_asset) {
    if (!valid_object(drink_asset)) return 0;
    return ue::read_mem<int32_t>(drink_asset, ue::off::DrinkData_DrinkID);
}

int32_t SyncCards::skill_id_of(void* skill_item) {
    if (!valid_object(skill_item)) return 0;
    void* asset = ue::read_mem<void*>(skill_item, ue::off::SkillItem_DataAsset);
    if (valid_object(asset)) {
        const int32_t asset_id = ue::read_mem<int32_t>(asset, ue::off::SkillData_SkillItemID);
        if (asset_id != 0) return asset_id;
    }
    return ue::read_mem<int32_t>(skill_item, ue::off::SkillData_SkillItemID);
}

int32_t SyncCards::glass_slot_index(void* glass_handler, void* glass) {
    if (!valid_object(glass_handler) || !glass) return -1;
    GameContext& ctx = GameContext::instance();
    if (!ctx.test_mode() && ctx.module_base() != 0) {
        using FnGetDisplayIndex = int32_t (*)(void*, void*);
        auto fn = reinterpret_cast<FnGetDisplayIndex>(
            ctx.module_base() + ue::rva::GlassHandler_GetDispIdx);
        const int32_t idx = fn(glass_handler, glass);
        if (idx >= 0) return idx;
    }
    auto glasses = ue::read_mem<ue::TArray<void*>>(glass_handler, ue::off::GPH_GlassesOnBoard);
    if (!array_of_pointers_ok(glasses)) return -1;
    const int32_t count = glasses.Num < kMaxArrayElements ? glasses.Num : kMaxArrayElements;
    for (int32_t i = 0; i < count; ++i) {
        if (glasses.Data[i] == glass) return i;
    }
    return -1;
}

bool SyncCards::remove_drink_from_hand(void* main_game_sub, int32_t drink_id) {
    if (!valid_object(main_game_sub) || drink_id == 0) return false;
    auto hand = ue::read_mem<ue::TArray<void*>>(main_game_sub, ue::off::MGS_PlayerDrinkHand);
    if (!array_of_pointers_ok(hand)) return false;
    const int32_t count = hand.Num < kMaxArrayElements ? hand.Num : kMaxArrayElements;
    for (int32_t i = 0; i < count; ++i) {
        if (drink_id_of(hand.Data[i]) != drink_id) continue;
        for (int32_t j = i + 1; j < hand.Num; ++j) {
            hand.Data[j - 1] = hand.Data[j];
        }
        hand.Data[hand.Num - 1] = nullptr;
        hand.Num -= 1;
        ue::write_mem<ue::TArray<void*>>(main_game_sub, ue::off::MGS_PlayerDrinkHand, hand);
        return true;
    }
    return false;
}

void SyncCards::set_card_flag_locked(int32_t skill_id, bool is_sealed, bool is_face_down) {
    auto apply_flag = [skill_id](std::vector<int32_t>& ids, bool enabled) {
        auto it = std::find(ids.begin(), ids.end(), skill_id);
        if (enabled && it == ids.end()) {
            ids.push_back(skill_id);
        } else if (!enabled && it != ids.end()) {
            ids.erase(it);
        }
    };
    apply_flag(sealed_skill_ids_, is_sealed);
    apply_flag(face_down_skill_ids_, is_face_down);
}

void SyncCards::set_drink_mutation_locked(int32_t drink_id, bool is_bless) {
    std::vector<int32_t>& target = is_bless ? blessed_drink_ids_ : banned_drink_ids_;
    std::vector<int32_t>& opposite = is_bless ? banned_drink_ids_ : blessed_drink_ids_;
    if (std::find(target.begin(), target.end(), drink_id) == target.end()) {
        target.push_back(drink_id);
    }
    opposite.erase(std::remove(opposite.begin(), opposite.end(), drink_id), opposite.end());
}

MsgDeckSync SyncCards::capture_deck_state(void* main_game_sub) const {
    MsgDeckSync msg{};
    if (!valid_object(main_game_sub)) return msg;
    GameContext& ctx = GameContext::instance();
    msg.turn = ue::read_mem<int32_t>(main_game_sub, ue::off::MGS_CurrentTurn);
    auto deck = ue::read_mem<ue::TArray<void*>>(main_game_sub, ue::off::MGS_DrinkDeck);
    if (array_of_pointers_ok(deck)) {
        const int32_t count = deck.Num < kMaxArrayElements ? deck.Num : kMaxArrayElements;
        for (int32_t i = 0; i < count; ++i) {
            void* asset = deck.Data[i];
            const int32_t id = drink_id_of(asset);
            if (id != 0) ctx.cache_drink(id, asset);
            msg.deck_drink_ids.push_back(id);
        }
    }
    std::lock_guard<std::mutex> lk(state_mtx_);
    msg.discard_drink_ids = last_discard_ids_;
    return msg;
}

bool SyncCards::apply_deck_sync(void* main_game_sub, const MsgDeckSync& msg) {
    RemoteApplyGuard guard;
    if (!valid_object(main_game_sub)) return false;
    auto deck = ue::read_mem<ue::TArray<void*>>(main_game_sub, ue::off::MGS_DrinkDeck);
    if (!array_of_pointers_ok(deck)) return false;
    GameContext& ctx = GameContext::instance();
    const size_t existing = static_cast<size_t>(deck.Num);
    const size_t count = msg.deck_drink_ids.size() < existing ? msg.deck_drink_ids.size()
                                                               : existing;
    size_t matched = 0;
    for (size_t i = 0; i < count; ++i) {
        const int32_t id = msg.deck_drink_ids[i];
        if (id == 0) continue;
        void* asset = ctx.find_drink(id);
        if (!valid_object(asset)) continue;
        deck.Data[i] = asset;
        ++matched;
    }
    {
        std::lock_guard<std::mutex> lk(state_mtx_);
        last_discard_ids_ = msg.discard_drink_ids;
    }
    return matched > 0;
}

MsgBoardSync SyncCards::capture_board_state(void* glass_handler, uint8_t reason) const {
    MsgBoardSync msg{};
    msg.reason = reason;
    GameContext& ctx = GameContext::instance();
    void* main_game_sub = ctx.main_game_sub();
    if (valid_object(main_game_sub)) {
        msg.turn = ue::read_mem<int32_t>(main_game_sub, ue::off::MGS_CurrentTurn);
        msg.phase = ue::read_mem<int32_t>(main_game_sub, ue::off::MGS_CurrentPhase);
    }
    if (!valid_object(glass_handler)) return msg;
    auto glasses = ue::read_mem<ue::TArray<void*>>(glass_handler, ue::off::GPH_GlassesOnBoard);
    if (!array_of_pointers_ok(glasses)) return msg;
    const int32_t count = glasses.Num < static_cast<int32_t>(MAX_SYNC_GLASSES)
                              ? glasses.Num
                              : static_cast<int32_t>(MAX_SYNC_GLASSES);
    msg.glass_count = static_cast<uint8_t>(count);
    for (int32_t i = 0; i < count; ++i) {
        GlassSlotEntry slot{};
        void* glass = glasses.Data[i];
        if (valid_object(glass)) {
            void* drink_asset = ue::read_mem<void*>(glass, ue::off::Glass_DrinkData);
            const auto effect = ue::read_mem<ue::FBCS_GlassEffectToDrink>(
                glass, ue::off::Glass_EffectToDrink);
            slot.multiplier = effect.Multiplier;
            if (valid_object(drink_asset)) {
                slot.drink_id = ue::read_mem<int32_t>(drink_asset, ue::off::DrinkData_DrinkID);
                slot.alcohol = ue::read_mem<int32_t>(drink_asset, ue::off::DrinkData_Alcohol);
                if (slot.drink_id != 0) ctx.cache_drink(slot.drink_id, drink_asset);
            }
            uint8_t flags = 0;
            if (ue::read_mem<uint8_t>(glass, ue::off::Glass_bIsOpenedToPlayer) != 0) flags |= 1u;
            if (ue::read_mem<uint8_t>(glass, ue::off::Glass_bIsKnownToPlayer) != 0) flags |= 2u;
            if (ue::read_mem<uint8_t>(glass, ue::off::Glass_bIsKnownToBartender) != 0) {
                flags |= 4u;
            }
            slot.flags = flags;
        }
        std::memcpy(&msg.glasses[static_cast<size_t>(i)], &slot, sizeof(slot));
    }
    return msg;
}

bool SyncCards::apply_board_sync(void* glass_handler, const MsgBoardSync& msg) {
    RemoteApplyGuard guard;
    if (!valid_object(glass_handler)) return false;
    auto glasses = ue::read_mem<ue::TArray<void*>>(glass_handler, ue::off::GPH_GlassesOnBoard);
    if (!array_of_pointers_ok(glasses)) return false;
    int32_t count = glasses.Num < static_cast<int32_t>(MAX_SYNC_GLASSES)
                        ? glasses.Num
                        : static_cast<int32_t>(MAX_SYNC_GLASSES);
    if (static_cast<int32_t>(msg.glass_count) < count) {
        count = static_cast<int32_t>(msg.glass_count);
    }
    if (count <= 0) return false;
    GameContext& ctx = GameContext::instance();
    int32_t touched = 0;
    for (int32_t i = 0; i < count; ++i) {
        void* glass = glasses.Data[i];
        if (!valid_object(glass)) continue;
        GlassSlotEntry slot{};
        std::memcpy(&slot, &msg.glasses[static_cast<size_t>(i)], sizeof(slot));
        if (slot.drink_id != 0) {
            void* drink_asset = ctx.find_drink(slot.drink_id);
            if (valid_object(drink_asset)) {
                ue::write_mem<void*>(glass, ue::off::Glass_DrinkData, drink_asset);
            }
        }
        ue::write_mem<ue::FBCS_GlassEffectToDrink>(
            glass, ue::off::Glass_EffectToDrink, ue::FBCS_GlassEffectToDrink{slot.multiplier});
        const uint8_t opened = (slot.flags & 1u) != 0 ? 1u : 0u;
        const uint8_t known_player = (slot.flags & 2u) != 0 ? 1u : 0u;
        const uint8_t known_bartender = (slot.flags & 4u) != 0 ? 1u : 0u;
        ue::write_mem<uint8_t>(glass, ue::off::Glass_bIsOpenedToPlayer, opened);
        ue::write_mem<uint8_t>(glass, ue::off::Glass_bIsKnownToPlayer, known_player);
        ue::write_mem<uint8_t>(glass, ue::off::Glass_bIsKnownToBartender, known_bartender);
        ++touched;
    }
    return touched > 0;
}

MsgCardInventorySync SyncCards::capture_inventory_state(void* main_game_sub,
                                                        void* progress_sub) const {
    MsgCardInventorySync msg{};
    GameContext& ctx = GameContext::instance();
    if (valid_object(main_game_sub)) {
        msg.turn = ue::read_mem<int32_t>(main_game_sub, ue::off::MGS_CurrentTurn);
        auto hand = ue::read_mem<ue::TArray<void*>>(main_game_sub, ue::off::MGS_PlayerDrinkHand);
        if (array_of_pointers_ok(hand)) {
            const int32_t count = hand.Num < kMaxArrayElements ? hand.Num : kMaxArrayElements;
            for (int32_t i = 0; i < count; ++i) {
                void* asset = hand.Data[i];
                const int32_t id = drink_id_of(asset);
                if (id != 0) ctx.cache_drink(id, asset);
                msg.drink_hand_ids.push_back(id);
            }
        }
    }
    if (valid_object(progress_sub)) {
        auto skills =
            ue::read_mem<ue::TArray<void*>>(progress_sub, ue::off::Progress_CurrentSkillItems);
        if (array_of_pointers_ok(skills)) {
            const int32_t count = skills.Num < kMaxArrayElements ? skills.Num : kMaxArrayElements;
            for (int32_t i = 0; i < count; ++i) {
                void* item = skills.Data[i];
                const int32_t id = skill_id_of(item);
                if (id != 0) ctx.cache_skill(id, item);
                msg.equipped_skill_ids.push_back(id);
            }
        }
        auto ranks =
            ue::read_mem<ue::TArray<int32_t>>(progress_sub, ue::off::Progress_SkillItemRanks);
        if (ranks.Data != nullptr && ranks.Num > 0 && ranks.Num <= kMaxArrayElements) {
            const int32_t count = ranks.Num < kMaxArrayElements ? ranks.Num : kMaxArrayElements;
            msg.equipped_ranks.assign(ranks.Data, ranks.Data + count);
        }
    }
    return msg;
}

bool SyncCards::apply_card_inventory_sync(void* main_game_sub, void* progress_sub,
                                          const MsgCardInventorySync& msg) {
    RemoteApplyGuard guard;
    GameContext& ctx = GameContext::instance();
    bool wrote = false;
    if (valid_object(progress_sub)) {
        auto skills =
            ue::read_mem<ue::TArray<void*>>(progress_sub, ue::off::Progress_CurrentSkillItems);
        if (array_of_pointers_ok(skills)) {
            const size_t existing = static_cast<size_t>(skills.Num);
            const size_t count = msg.equipped_skill_ids.size() < existing
                                     ? msg.equipped_skill_ids.size()
                                     : existing;
            for (size_t i = 0; i < count; ++i) {
                void* item = ctx.find_skill(msg.equipped_skill_ids[i]);
                if (!valid_object(item)) continue;
                skills.Data[i] = item;
                wrote = true;
            }
        }
        auto ranks =
            ue::read_mem<ue::TArray<int32_t>>(progress_sub, ue::off::Progress_SkillItemRanks);
        if (ranks.Data != nullptr && ranks.Num > 0 && ranks.Num <= kMaxArrayElements) {
            const size_t existing = static_cast<size_t>(ranks.Num);
            const size_t count = msg.equipped_ranks.size() < existing
                                     ? msg.equipped_ranks.size()
                                     : existing;
            for (size_t i = 0; i < count; ++i) {
                ranks.Data[i] = msg.equipped_ranks[i];
                wrote = true;
            }
        }
    }
    if (valid_object(main_game_sub)) {
        auto hand = ue::read_mem<ue::TArray<void*>>(main_game_sub, ue::off::MGS_PlayerDrinkHand);
        if (array_of_pointers_ok(hand)) {
            const size_t existing = static_cast<size_t>(hand.Num);
            const size_t count =
                msg.drink_hand_ids.size() < existing ? msg.drink_hand_ids.size() : existing;
            for (size_t i = 0; i < count; ++i) {
                void* asset = ctx.find_drink(msg.drink_hand_ids[i]);
                if (!valid_object(asset)) continue;
                hand.Data[i] = asset;
                wrote = true;
            }
        }
    }
    return wrote;
}

MsgCardStateSync SyncCards::capture_card_state() const {
    MsgCardStateSync msg{};
    void* main_game_sub = GameContext::instance().main_game_sub();
    if (valid_object(main_game_sub)) {
        msg.turn = ue::read_mem<int32_t>(main_game_sub, ue::off::MGS_CurrentTurn);
    }
    std::lock_guard<std::mutex> lk(state_mtx_);
    msg.sealed_skill_ids = sealed_skill_ids_;
    msg.face_down_skill_ids = face_down_skill_ids_;
    return msg;
}

bool SyncCards::apply_card_state_sync(void* main_game_sub, void* progress_sub,
                                      const MsgCardStateSync& msg) {
    (void)main_game_sub;
    (void)progress_sub;
    RemoteApplyGuard guard;
    std::lock_guard<std::mutex> lk(state_mtx_);
    sealed_skill_ids_ = msg.sealed_skill_ids;
    face_down_skill_ids_ = msg.face_down_skill_ids;
    return true;
}

bool SyncCards::apply_card_state_sync(const MsgCardStateSync& msg) {
    return apply_card_state_sync(nullptr, nullptr, msg);
}

bool SyncCards::apply_deck_mutation(void* main_game_sub, const MsgDeckMutation& msg) {
    RemoteApplyGuard guard;
    if (msg.drink_id == 0) return false;
    {
        std::lock_guard<std::mutex> lk(state_mtx_);
        set_drink_mutation_locked(msg.drink_id, msg.is_bless != 0);
    }
    HookRegistry* registry = registry_.load();
    if (registry && registry->installed() && valid_object(main_game_sub)) {
        if (msg.is_bless != 0) {
            auto fn = registry->original<FnDrinkById>(HookId::MainGame_BlessDrinkByID);
            if (fn) fn(main_game_sub, msg.drink_id);
        } else {
            auto fn = registry->original<FnDrinkById>(HookId::MainGame_BanDrinkByID);
            if (fn) fn(main_game_sub, msg.drink_id);
        }
    }
    return true;
}

bool SyncCards::apply_trick_used(void* main_game_sub, const MsgTrickUsed& msg) {
    RemoteApplyGuard guard;
    if (msg.skill_item_id == 0) return false;
    {
        std::lock_guard<std::mutex> lk(state_mtx_);
        if (std::find(active_trick_ids_.begin(), active_trick_ids_.end(), msg.skill_item_id) ==
            active_trick_ids_.end()) {
            active_trick_ids_.push_back(msg.skill_item_id);
        }
    }
    HookRegistry* registry = registry_.load();
    if (registry && registry->installed() && valid_object(main_game_sub)) {
        auto fn = registry->original<FnNotifyTrickUsed>(HookId::MainGame_NotifyTrickUsed);
        void* skill_item = GameContext::instance().find_skill(msg.skill_item_id);
        if (fn && valid_object(skill_item)) {
            fn(main_game_sub, skill_item);
        }
    }
    return true;
}

bool SyncCards::apply_trick_canceled(void* main_game_sub, const MsgTrickCanceled& msg) {
    RemoteApplyGuard guard;
    {
        std::lock_guard<std::mutex> lk(state_mtx_);
        active_trick_ids_.erase(
            std::remove(active_trick_ids_.begin(), active_trick_ids_.end(), msg.skill_item_id),
            active_trick_ids_.end());
    }
    HookRegistry* registry = registry_.load();
    if (registry && registry->installed() && valid_object(main_game_sub)) {
        auto fn = registry->original<FnCancelTrick>(HookId::MainGame_CancelTrick);
        if (fn) fn(main_game_sub, msg.skill_item_id, msg.reason);
    }
    return true;
}

void SyncCards::enqueue_remote_glass_pick(const MsgGlassSelect& msg) {
    std::lock_guard<std::mutex> lk(state_mtx_);
    remote_glass_picks_.push_back(msg);
}

void* SyncCards::consume_remote_glass_pick(void* glass_handler, void* bartender, int timeout_ms,
                                           std::function<bool()> pump_fn) {
    auto now = []() { return std::chrono::steady_clock::now(); };
    const auto deadline = now() + std::chrono::milliseconds(timeout_ms < 0 ? 0 : timeout_ms);
    MsgGlassSelect pick{};
    bool got_pick = false;
    auto try_pop = [&]() -> bool {
        std::lock_guard<std::mutex> lk(state_mtx_);
        if (remote_glass_picks_.empty()) return false;
        pick = remote_glass_picks_.front();
        remote_glass_picks_.pop_front();
        return true;
    };

    while (!got_pick) {
        if (try_pop()) {
            got_pick = true;
            break;
        }
        if (now() >= deadline) return nullptr;
        if (pump_fn) {
            const bool keep_waiting = pump_fn();
            if (try_pop()) {
                got_pick = true;
                break;
            }
            if (!keep_waiting) return nullptr;
        } else {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    }

    if (!valid_object(glass_handler)) return nullptr;
    auto glasses = ue::read_mem<ue::TArray<void*>>(glass_handler, ue::off::GPH_GlassesOnBoard);
    if (!array_of_pointers_ok(glasses)) return nullptr;
    const int32_t count = glasses.Num < kMaxArrayElements ? glasses.Num : kMaxArrayElements;
    auto acceptable = [bartender](void* candidate) {
        if (!valid_object(candidate)) return false;
        void* selected_by = ue::read_mem<void*>(candidate, ue::off::Glass_SelectedBy);
        return selected_by == nullptr || selected_by == bartender;
    };
    if (pick.glass_index >= 0 && pick.glass_index < count) {
        void* candidate = glasses.Data[pick.glass_index];
        if (acceptable(candidate)) return candidate;
    }
    if (pick.drink_id != 0) {
        for (int32_t i = 0; i < count; ++i) {
            void* candidate = glasses.Data[i];
            if (!acceptable(candidate)) continue;
            void* drink_asset = ue::read_mem<void*>(candidate, ue::off::Glass_DrinkData);
            if (valid_object(drink_asset) &&
                ue::read_mem<int32_t>(drink_asset, ue::off::DrinkData_DrinkID) == pick.drink_id) {
                return candidate;
            }
        }
    }
    return nullptr;
}

bool SyncCards::handle_packet(const DecodedPacket& pkt, CanonicalMatchState& state) {
    GameContext& ctx = GameContext::instance();
    switch (pkt.type) {
        case MsgType::DeckSync: {
            MsgDeckSync msg{};
            if (!decode_message(pkt, MsgType::DeckSync, msg)) return false;
            state.deck.turn = msg.turn;
            state.deck.deck_drink_ids = msg.deck_drink_ids;
            state.deck.discard_drink_ids = msg.discard_drink_ids;
            {
                std::lock_guard<std::mutex> lk(state_mtx_);
                last_discard_ids_ = msg.discard_drink_ids;
            }
            ctx.enqueue_game_thread([this, msg]() {
                apply_deck_sync(GameContext::instance().main_game_sub(), msg);
            });
            return true;
        }
        case MsgType::BoardSync: {
            MsgBoardSync msg{};
            if (!decode_message(pkt, MsgType::BoardSync, msg)) return false;
            state.board.turn = msg.turn;
            state.board.phase = msg.phase;
            state.board.glass_count = msg.glass_count;
            state.board.reason = msg.reason;
            for (size_t i = 0; i < state.board.glasses.size(); ++i) {
                state.board.glasses[i] = msg.glasses[i];
            }
            ctx.enqueue_game_thread([this, msg]() {
                GameContext& live = GameContext::instance();
                void* glass_handler = live.glass_handler();
                if (!valid_object(glass_handler)) {
                    void* main_game_sub = live.main_game_sub();
                    if (valid_object(main_game_sub)) {
                        glass_handler = ue::read_mem<void*>(main_game_sub,
                                                             ue::off::MGS_GlassHandler);
                    }
                }
                apply_board_sync(glass_handler, msg);
            });
            return true;
        }
        case MsgType::CoinFlip: {
            MsgCoinFlip msg{};
            if (!decode_message(pkt, MsgType::CoinFlip, msg)) return false;
            state.coin_flip_host_won = msg.host_won_coin != 0 ? 1u : 0u;
            state.host_goes_first = msg.host_won_coin != 0 ? 1u : 0u;
            ISyncTransport* transport = transport_.load();
            const Role role = transport ? transport->role() : Role::Host;
            const bool host_won = msg.host_won_coin != 0;
            const uint8_t local_won = (role == Role::Client) ? (host_won ? 0u : 1u)
                                                              : (host_won ? 1u : 0u);
            ctx.enqueue_game_thread([local_won]() {
                RemoteApplyGuard guard;
                void* main_game_sub = GameContext::instance().main_game_sub();
                if (valid_object(main_game_sub)) {
                    ue::write_mem<uint8_t>(main_game_sub, ue::off::MGS_bWonCoinFlip, local_won);
                }
            });
            return true;
        }
        case MsgType::GlassSelect: {
            MsgGlassSelect msg{};
            if (!decode_message(pkt, MsgType::GlassSelect, msg)) return false;
            enqueue_remote_glass_pick(msg);
            return true;
        }
        case MsgType::DrinkPlayed: {
            MsgDrinkPlayed msg{};
            if (!decode_message(pkt, MsgType::DrinkPlayed, msg)) return false;
            auto& hand_ids = state.inventory.drink_hand_ids;
            auto it = std::find(hand_ids.begin(), hand_ids.end(), msg.drink_id);
            if (it != hand_ids.end()) hand_ids.erase(it);
            ctx.enqueue_game_thread([msg]() {
                RemoteApplyGuard guard;
                void* main_game_sub = GameContext::instance().main_game_sub();
                if (valid_object(main_game_sub)) {
                    remove_drink_from_hand(main_game_sub, msg.drink_id);
                }
            });
            return true;
        }
        case MsgType::DeckMutation: {
            MsgDeckMutation msg{};
            if (!decode_message(pkt, MsgType::DeckMutation, msg)) return false;
            state.deck.turn = msg.turn;
            if (msg.drink_id != 0) {
                auto& deck_ids = state.deck.deck_drink_ids;
                if (msg.is_bless != 0) {
                    if (std::find(deck_ids.begin(), deck_ids.end(), msg.drink_id) ==
                        deck_ids.end()) {
                        deck_ids.push_back(msg.drink_id);
                    }
                } else {
                    deck_ids.erase(std::remove(deck_ids.begin(), deck_ids.end(), msg.drink_id),
                                   deck_ids.end());
                }
            }
            ctx.enqueue_game_thread([this, msg]() {
                apply_deck_mutation(GameContext::instance().main_game_sub(), msg);
            });
            return true;
        }
        case MsgType::CardInventorySync: {
            MsgCardInventorySync msg{};
            if (!decode_message(pkt, MsgType::CardInventorySync, msg)) return false;
            state.inventory.turn = msg.turn;
            state.inventory.equipped_skill_ids = msg.equipped_skill_ids;
            state.inventory.equipped_ranks = msg.equipped_ranks;
            state.inventory.drink_hand_ids = msg.drink_hand_ids;
            ctx.enqueue_game_thread([this, msg]() {
                GameContext& live = GameContext::instance();
                apply_card_inventory_sync(live.main_game_sub(), live.progress_sub(), msg);
            });
            return true;
        }
        case MsgType::TrickUsed: {
            MsgTrickUsed msg{};
            if (!decode_message(pkt, MsgType::TrickUsed, msg)) return false;
            ctx.enqueue_game_thread([this, msg]() {
                apply_trick_used(GameContext::instance().main_game_sub(), msg);
            });
            return true;
        }
        case MsgType::TrickCanceled: {
            MsgTrickCanceled msg{};
            if (!decode_message(pkt, MsgType::TrickCanceled, msg)) return false;
            ctx.enqueue_game_thread([this, msg]() {
                apply_trick_canceled(GameContext::instance().main_game_sub(), msg);
            });
            return true;
        }
        case MsgType::CardStateSync: {
            MsgCardStateSync msg{};
            if (!decode_message(pkt, MsgType::CardStateSync, msg)) return false;
            state.inventory.turn = msg.turn;
            state.inventory.sealed_skill_ids = msg.sealed_skill_ids;
            state.inventory.face_down_skill_ids = msg.face_down_skill_ids;
            ctx.enqueue_game_thread([this, msg]() {
                GameContext& live = GameContext::instance();
                apply_card_state_sync(live.main_game_sub(), live.progress_sub(), msg);
            });
            return true;
        }
        default:
            return false;
    }
}

bool SyncCards::on_local_deck_setup(void* main_game_sub) {
    if (is_remote_apply_active()) return false;
    local_select_seq_.store(0);
    {
        std::lock_guard<std::mutex> lk(state_mtx_);
        last_discard_ids_.clear();
    }
    ISyncTransport* transport = transport_.load();
    if (!transport || !transport->is_connected()) return false;
    void* mgs = valid_object(main_game_sub) ? main_game_sub
                                            : GameContext::instance().main_game_sub();
    MsgDeckSync msg = capture_deck_state(mgs);
    return transport->send_message(MsgType::DeckSync, msg);
}

bool SyncCards::on_local_shuffle(void* glass_handler) {
    if (is_remote_apply_active()) return false;
    local_select_seq_.store(0);
    ISyncTransport* transport = transport_.load();
    if (!transport || !transport->is_connected()) return false;
    MsgBoardSync board = capture_board_state(glass_handler, 0);
    const bool sent = transport->send_message(MsgType::BoardSync, board);
    if (transport->role() == Role::Host) {
        void* main_game_sub = GameContext::instance().main_game_sub();
        const uint32_t host_won =
            (transport->session_seed() + static_cast<uint32_t>(board.turn)) & 1u;
        if (valid_object(main_game_sub)) {
            ue::write_mem<uint8_t>(main_game_sub, ue::off::MGS_bWonCoinFlip,
                                   static_cast<uint8_t>(host_won));
        }
        MsgCoinFlip coin{};
        coin.turn = board.turn;
        coin.host_won_coin = static_cast<uint8_t>(host_won);
        transport->send_message(MsgType::CoinFlip, coin);
    }
    return sent;
}

bool SyncCards::on_local_glass_selected(void* glass, void* selector) {
    if (is_remote_apply_active()) return false;
    ISyncTransport* transport = transport_.load();
    if (!transport || !transport->is_connected() || !valid_object(glass)) return false;
    GameContext& ctx = GameContext::instance();
    void* main_game_sub = ctx.main_game_sub();
    if (!valid_object(main_game_sub)) return false;
    void* local_player = ue::read_mem<void*>(main_game_sub, ue::off::MGS_Player);
    if (!selector || selector != local_player) return false;
    void* glass_handler = ue::read_mem<void*>(main_game_sub, ue::off::MGS_GlassHandler);
    if (!valid_object(glass_handler)) glass_handler = ctx.glass_handler();
    MsgGlassSelect msg{};
    msg.turn = ue::read_mem<int32_t>(main_game_sub, ue::off::MGS_CurrentTurn);
    msg.glass_index = glass_slot_index(glass_handler, glass);
    void* drink_asset = ue::read_mem<void*>(glass, ue::off::Glass_DrinkData);
    if (valid_object(drink_asset)) {
        msg.drink_id = ue::read_mem<int32_t>(drink_asset, ue::off::DrinkData_DrinkID);
    }
    msg.seq_in_turn = local_select_seq_.fetch_add(1);
    return transport->send_message(MsgType::GlassSelect, msg);
}

bool SyncCards::on_local_drink_added_to_hand(void* main_game_sub, void* drink) {
    if (is_remote_apply_active()) return false;
    GameContext& ctx = GameContext::instance();
    if (valid_object(drink)) {
        const int32_t id = drink_id_of(drink);
        if (id != 0) ctx.cache_drink(id, drink);
    }
    ISyncTransport* transport = transport_.load();
    if (!transport || !transport->is_connected()) return false;
    void* mgs = valid_object(main_game_sub) ? main_game_sub : ctx.main_game_sub();
    MsgCardInventorySync inv = capture_inventory_state(mgs, ctx.progress_sub());
    return transport->send_message(MsgType::CardInventorySync, inv);
}

bool SyncCards::on_local_drink_played(void* main_game_sub, int32_t drink_id) {
    if (is_remote_apply_active()) return false;
    ISyncTransport* transport = transport_.load();
    if (!transport || !transport->is_connected() || drink_id == 0) return false;
    void* mgs = valid_object(main_game_sub) ? main_game_sub
                                            : GameContext::instance().main_game_sub();
    MsgDrinkPlayed msg{};
    if (valid_object(mgs)) msg.turn = ue::read_mem<int32_t>(mgs, ue::off::MGS_CurrentTurn);
    msg.drink_id = drink_id;
    return transport->send_message(MsgType::DrinkPlayed, msg);
}

bool SyncCards::on_local_drink_ban_or_bless(void* main_game_sub, int32_t drink_id,
                                            bool is_bless) {
    if (is_remote_apply_active()) return false;
    if (drink_id == 0) return false;
    {
        std::lock_guard<std::mutex> lk(state_mtx_);
        set_drink_mutation_locked(drink_id, is_bless);
    }
    ISyncTransport* transport = transport_.load();
    if (!transport || !transport->is_connected()) return false;
    void* mgs = valid_object(main_game_sub) ? main_game_sub
                                            : GameContext::instance().main_game_sub();
    MsgDeckMutation msg{};
    if (valid_object(mgs)) msg.turn = ue::read_mem<int32_t>(mgs, ue::off::MGS_CurrentTurn);
    msg.drink_id = drink_id;
    msg.is_bless = is_bless ? 1u : 0u;
    return transport->send_message(MsgType::DeckMutation, msg);
}

bool SyncCards::on_local_skill_inventory_changed(void* main_game_sub, void* progress_sub) {
    if (is_remote_apply_active()) return false;
    ISyncTransport* transport = transport_.load();
    if (!transport || !transport->is_connected()) return false;
    GameContext& ctx = GameContext::instance();
    void* mgs = valid_object(main_game_sub) ? main_game_sub : ctx.main_game_sub();
    void* prog = valid_object(progress_sub) ? progress_sub : ctx.progress_sub();
    MsgCardInventorySync inv = capture_inventory_state(mgs, prog);
    return transport->send_message(MsgType::CardInventorySync, inv);
}

bool SyncCards::on_local_trick_used(void* main_game_sub, void* skill_item,
                                    int32_t target_glass_index) {
    if (is_remote_apply_active()) return false;
    const int32_t skill_id = skill_id_of(skill_item);
    if (skill_id == 0) return false;
    {
        std::lock_guard<std::mutex> lk(state_mtx_);
        if (std::find(active_trick_ids_.begin(), active_trick_ids_.end(), skill_id) ==
            active_trick_ids_.end()) {
            active_trick_ids_.push_back(skill_id);
        }
    }
    ISyncTransport* transport = transport_.load();
    if (!transport || !transport->is_connected()) return false;
    void* mgs = valid_object(main_game_sub) ? main_game_sub
                                            : GameContext::instance().main_game_sub();
    MsgTrickUsed msg{};
    if (valid_object(mgs)) msg.turn = ue::read_mem<int32_t>(mgs, ue::off::MGS_CurrentTurn);
    msg.skill_item_id = skill_id;
    msg.target_glass_index = target_glass_index;
    return transport->send_message(MsgType::TrickUsed, msg);
}

bool SyncCards::on_local_trick_canceled(void* main_game_sub, int32_t skill_id,
                                        uint32_t reason) {
    if (is_remote_apply_active()) return false;
    {
        std::lock_guard<std::mutex> lk(state_mtx_);
        active_trick_ids_.erase(
            std::remove(active_trick_ids_.begin(), active_trick_ids_.end(), skill_id),
            active_trick_ids_.end());
    }
    ISyncTransport* transport = transport_.load();
    if (!transport || !transport->is_connected()) return false;
    void* mgs = valid_object(main_game_sub) ? main_game_sub
                                            : GameContext::instance().main_game_sub();
    MsgTrickCanceled msg{};
    if (valid_object(mgs)) msg.turn = ue::read_mem<int32_t>(mgs, ue::off::MGS_CurrentTurn);
    msg.skill_item_id = skill_id;
    msg.reason = reason;
    return transport->send_message(MsgType::TrickCanceled, msg);
}

bool SyncCards::on_local_card_flags_changed(void* main_game_sub, int32_t skill_id,
                                            bool is_sealed, bool is_face_down) {
    if (is_remote_apply_active()) return false;
    if (skill_id == 0) return false;
    {
        std::lock_guard<std::mutex> lk(state_mtx_);
        set_card_flag_locked(skill_id, is_sealed, is_face_down);
    }
    ISyncTransport* transport = transport_.load();
    if (!transport || !transport->is_connected()) return false;
    void* mgs = valid_object(main_game_sub) ? main_game_sub
                                            : GameContext::instance().main_game_sub();
    MsgCardStateSync msg{};
    if (valid_object(mgs)) msg.turn = ue::read_mem<int32_t>(mgs, ue::off::MGS_CurrentTurn);
    {
        std::lock_guard<std::mutex> lk(state_mtx_);
        msg.sealed_skill_ids = sealed_skill_ids_;
        msg.face_down_skill_ids = face_down_skill_ids_;
    }
    return transport->send_message(MsgType::CardStateSync, msg);
}

bool SyncCards::is_drink_banned(int32_t drink_id) const {
    std::lock_guard<std::mutex> lk(state_mtx_);
    return std::find(banned_drink_ids_.begin(), banned_drink_ids_.end(), drink_id) !=
           banned_drink_ids_.end();
}

bool SyncCards::is_drink_blessed(int32_t drink_id) const {
    std::lock_guard<std::mutex> lk(state_mtx_);
    return std::find(blessed_drink_ids_.begin(), blessed_drink_ids_.end(), drink_id) !=
           blessed_drink_ids_.end();
}

bool SyncCards::is_skill_sealed(int32_t skill_id) const {
    std::lock_guard<std::mutex> lk(state_mtx_);
    return std::find(sealed_skill_ids_.begin(), sealed_skill_ids_.end(), skill_id) !=
           sealed_skill_ids_.end();
}

bool SyncCards::is_skill_face_down(int32_t skill_id) const {
    std::lock_guard<std::mutex> lk(state_mtx_);
    return std::find(face_down_skill_ids_.begin(), face_down_skill_ids_.end(), skill_id) !=
           face_down_skill_ids_.end();
}

bool SyncCards::is_trick_active(int32_t skill_id) const {
    std::lock_guard<std::mutex> lk(state_mtx_);
    return std::find(active_trick_ids_.begin(), active_trick_ids_.end(), skill_id) !=
           active_trick_ids_.end();
}

std::vector<int32_t> SyncCards::active_trick_ids() const {
    std::lock_guard<std::mutex> lk(state_mtx_);
    return active_trick_ids_;
}

bool SyncCards::register_hooks(HookRegistry& registry, uintptr_t module_base) {
    module_base_ = module_base;
    registry_.store(&registry);
    s_active_instance_ = this;
    bool ok = true;
    auto add = [&](HookId id, void* detour) {
        const bool added = registry.add(id, detour);
        ok = ok && added;
    };
    add(HookId::SelectGlass_Algorithm,
        reinterpret_cast<void*>(&SyncCards::detour_select_glass));
    add(HookId::GlassHandler_Shuffle, reinterpret_cast<void*>(&SyncCards::detour_shuffle));
    add(HookId::Glass_Select_Impl, reinterpret_cast<void*>(&SyncCards::detour_glass_select));
    add(HookId::MainGame_SetupDrinkDeck, reinterpret_cast<void*>(&SyncCards::detour_setup_deck));
    add(HookId::MainGame_AddDrinkToHand,
        reinterpret_cast<void*>(&SyncCards::detour_add_drink_to_hand));
    add(HookId::MainGame_PlayDrink, reinterpret_cast<void*>(&SyncCards::detour_play_drink));
    add(HookId::MainGame_BanDrinkByID, reinterpret_cast<void*>(&SyncCards::detour_ban_drink));
    add(HookId::MainGame_BlessDrinkByID,
        reinterpret_cast<void*>(&SyncCards::detour_bless_drink));
    add(HookId::Progress_execAddSkill,
        reinterpret_cast<void*>(&SyncCards::detour_exec_add_skill));
    add(HookId::Progress_execRemoveSkill,
        reinterpret_cast<void*>(&SyncCards::detour_exec_remove_skill));
    add(HookId::MainGame_NotifyTrickUsed,
        reinterpret_cast<void*>(&SyncCards::detour_notify_trick_used));
    add(HookId::MainGame_CancelTrick, reinterpret_cast<void*>(&SyncCards::detour_cancel_trick));
    add(HookId::MainGame_SetSkillSealed,
        reinterpret_cast<void*>(&SyncCards::detour_set_skill_sealed));
    add(HookId::MainGame_SetSkillFaceDown,
        reinterpret_cast<void*>(&SyncCards::detour_set_skill_face_down));
    return ok;
}

void* SyncCards::detour_select_glass(void* algo, void* glass_handler, void* player,
                                     void* bartender) {
    SyncCards* self = active_instance();
    if (!self) return nullptr;
    auto orig = self->original<FnSelectGlass>(HookId::SelectGlass_Algorithm);
    if (!orig) return nullptr;
    if (valid_object(glass_handler)) {
        GameContext::instance().set_glass_handler(glass_handler);
    }
    ISyncTransport* transport = self->transport_.load();
    if (transport && transport->is_connected()) {
        void* remote = self->consume_remote_glass_pick(glass_handler, bartender,
                                                       self->wait_timeout_ms_, self->pump_fn_);
        if (remote) return remote;
    }
    return orig(algo, glass_handler, player, bartender);
}

void SyncCards::detour_shuffle(void* glass_handler, bool reset_loc) {
    SyncCards* self = active_instance();
    if (!self) return;
    auto orig = self->original<FnShuffle>(HookId::GlassHandler_Shuffle);
    if (!orig) return;
    if (valid_object(glass_handler)) {
        GameContext::instance().set_glass_handler(glass_handler);
    }
    orig(glass_handler, reset_loc);
    self->on_local_shuffle(glass_handler);
}

void SyncCards::detour_glass_select(void* glass, void* selector) {
    SyncCards* self = active_instance();
    if (!self) return;
    auto orig = self->original<FnGlassSelectImpl>(HookId::Glass_Select_Impl);
    if (!orig) return;
    orig(glass, selector);
    self->on_local_glass_selected(glass, selector);
}

void SyncCards::detour_setup_deck(void* subsystem) {
    SyncCards* self = active_instance();
    if (!self) return;
    auto orig = self->original<FnSetupDeck>(HookId::MainGame_SetupDrinkDeck);
    if (!orig) return;
    if (valid_object(subsystem)) GameContext::instance().set_main_game_sub(subsystem);
    orig(subsystem);
    self->on_local_deck_setup(subsystem);
}

void SyncCards::detour_add_drink_to_hand(void* subsystem, void* drink) {
    SyncCards* self = active_instance();
    if (!self) return;
    auto orig = self->original<FnDrinkAction>(HookId::MainGame_AddDrinkToHand);
    if (!orig) return;
    if (valid_object(subsystem)) GameContext::instance().set_main_game_sub(subsystem);
    orig(subsystem, drink);
    self->on_local_drink_added_to_hand(subsystem, drink);
}

void SyncCards::detour_play_drink(void* subsystem, void* drink) {
    SyncCards* self = active_instance();
    if (!self) return;
    auto orig = self->original<FnDrinkAction>(HookId::MainGame_PlayDrink);
    if (!orig) return;
    if (valid_object(subsystem)) GameContext::instance().set_main_game_sub(subsystem);
    orig(subsystem, drink);
    const int32_t drink_id = drink_id_of(drink);
    if (drink_id != 0) self->on_local_drink_played(subsystem, drink_id);
}

void SyncCards::detour_ban_drink(void* subsystem, int32_t drink_id) {
    SyncCards* self = active_instance();
    if (!self) return;
    auto orig = self->original<FnDrinkById>(HookId::MainGame_BanDrinkByID);
    if (!orig) return;
    if (valid_object(subsystem)) GameContext::instance().set_main_game_sub(subsystem);
    orig(subsystem, drink_id);
    self->on_local_drink_ban_or_bless(subsystem, drink_id, false);
}

void SyncCards::detour_bless_drink(void* subsystem, int32_t drink_id) {
    SyncCards* self = active_instance();
    if (!self) return;
    auto orig = self->original<FnDrinkById>(HookId::MainGame_BlessDrinkByID);
    if (!orig) return;
    if (valid_object(subsystem)) GameContext::instance().set_main_game_sub(subsystem);
    orig(subsystem, drink_id);
    self->on_local_drink_ban_or_bless(subsystem, drink_id, true);
}

void SyncCards::detour_exec_add_skill(void* subsystem, void* stack, void* result) {
    SyncCards* self = active_instance();
    if (!self) return;
    auto orig = self->original<FnExecSkill>(HookId::Progress_execAddSkill);
    if (!orig) return;
    if (valid_object(subsystem)) GameContext::instance().set_progress_sub(subsystem);
    orig(subsystem, stack, result);
    self->on_local_skill_inventory_changed(GameContext::instance().main_game_sub(), subsystem);
}

void SyncCards::detour_exec_remove_skill(void* subsystem, void* stack, void* result) {
    SyncCards* self = active_instance();
    if (!self) return;
    auto orig = self->original<FnExecSkill>(HookId::Progress_execRemoveSkill);
    if (!orig) return;
    if (valid_object(subsystem)) GameContext::instance().set_progress_sub(subsystem);
    orig(subsystem, stack, result);
    self->on_local_skill_inventory_changed(GameContext::instance().main_game_sub(), subsystem);
}

bool SyncCards::detour_notify_trick_used(void* subsystem, void* skill_item) {
    SyncCards* self = active_instance();
    if (!self) return false;
    auto orig = self->original<FnNotifyTrickUsed>(HookId::MainGame_NotifyTrickUsed);
    if (!orig) return false;
    if (valid_object(subsystem)) GameContext::instance().set_main_game_sub(subsystem);
    const bool ret = orig(subsystem, skill_item);
    if (ret) self->on_local_trick_used(subsystem, skill_item, -1);
    return ret;
}

void SyncCards::detour_cancel_trick(void* subsystem, int32_t skill_id, uint32_t reason) {
    SyncCards* self = active_instance();
    if (!self) return;
    auto orig = self->original<FnCancelTrick>(HookId::MainGame_CancelTrick);
    if (!orig) return;
    if (valid_object(subsystem)) GameContext::instance().set_main_game_sub(subsystem);
    orig(subsystem, skill_id, reason);
    self->on_local_trick_canceled(subsystem, skill_id, reason);
}

void SyncCards::detour_set_skill_sealed(void* subsystem, void* skill_item, bool sealed) {
    SyncCards* self = active_instance();
    if (!self) return;
    auto orig = self->original<FnSetSkillFlag>(HookId::MainGame_SetSkillSealed);
    if (!orig) return;
    if (valid_object(subsystem)) GameContext::instance().set_main_game_sub(subsystem);
    orig(subsystem, skill_item, sealed);
    const int32_t skill_id = skill_id_of(skill_item);
    if (skill_id != 0) {
        self->on_local_card_flags_changed(subsystem, skill_id, sealed,
                                          self->is_skill_face_down(skill_id));
    }
}

void SyncCards::detour_set_skill_face_down(void* subsystem, void* skill_item, bool face_down) {
    SyncCards* self = active_instance();
    if (!self) return;
    auto orig = self->original<FnSetSkillFlag>(HookId::MainGame_SetSkillFaceDown);
    if (!orig) return;
    if (valid_object(subsystem)) GameContext::instance().set_main_game_sub(subsystem);
    orig(subsystem, skill_item, face_down);
    const int32_t skill_id = skill_id_of(skill_item);
    if (skill_id != 0) {
        self->on_local_card_flags_changed(subsystem, skill_id,
                                          self->is_skill_sealed(skill_id), face_down);
    }
}

} // namespace pgmp
